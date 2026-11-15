#include <assert.h>
#include <stdlib.h>
#include <wlr/types/wlr_alpha_modifier_v1.h>
#include <wlr/types/wlr_color_management_v1.h>
#include <wlr/types/wlr_color_representation_v1.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_linux_drm_syncobj_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/util/transform.h>
#include "render/drm_syncobj_merger.h"
#include "types/wlr_presentation_time.h"
#include "types/wlr_scene.h"
#include "wlr/util/log.h"

#include <wlr/config.h>

#if WLR_HAS_XWAYLAND
#include <wlr/xwayland/xwayland.h>
#endif

static const struct wlr_addon_interface source_addon_impl;

static bool scene_surface_output_visible(struct wlr_scene_surface *surface,
		struct wlr_output *output, bool *managed) {
	struct wlr_scene *scene = scene_node_get_root(&surface->buffer->node);
	struct wlr_scene_output *scene_output;
	wl_list_for_each(scene_output, &scene->outputs, link) {
		if (scene_output->output == output) {
			*managed = true;
			return surface->buffer->active_outputs & (1ull << scene_output->index);
		}
	}
	return false;
}

static bool surface_output_visible(struct wlr_surface *surface,
		struct wlr_output *output, bool *managed) {
	struct wlr_addon *source_addon = wlr_addon_find(&surface->addons, NULL,
		&source_addon_impl);
	struct scene_surface_addon *source = wl_container_of(source_addon, source, addon);
	struct wlr_scene_surface *scene_surface;
	wl_list_for_each(scene_surface, &source->surfaces, link) {
		if (scene_surface_output_visible(scene_surface, output, managed)) {
			return true;
		}
	}
	return false;
}

// Update the outputs that the surface is visible on and send enter/leave
// events as necessary. Returns true if the surface is visible on any output.
static bool surface_update_outputs(struct wlr_surface *surface,
		struct wlr_scene *removed_scene) {
	// To avoid sending redundant leave/enter events when a surface is hidden and then shown
	// without moving to a different output the following policy is implemented:
	//
	// 1. When a surface transitions from being visible on >0 outputs to being visible on 0 outputs
	//    don't send any leave events.
	//
	// 2. When a surface transitions from being visible on 0 outputs to being visible on >0 outputs
	//    send leave events for all entered outputs on which the surface is no longer visible as
	//    well as enter events for any outputs not already entered.
	bool visible = false;
	struct wlr_addon *source_addon = wlr_addon_find(&surface->addons, NULL,
		&source_addon_impl);
	struct scene_surface_addon *source = wl_container_of(source_addon, source, addon);
	struct wlr_scene_surface *scene_surface;
	wl_list_for_each(scene_surface, &source->surfaces, link) {
		struct wlr_scene *scene = scene_node_get_root(&scene_surface->buffer->node);
		struct wlr_scene_output *scene_output;
		wl_list_for_each(scene_output, &scene->outputs, link) {
			if (scene_surface->buffer->active_outputs & (1ull << scene_output->index)) {
				visible = true;
				// This function internally checks if an enter event was already sent for the output
				// to avoid sending redundant events.
				wlr_surface_send_enter(surface, scene_output->output);
			}
		}
	}
	struct wlr_surface_output *entered, *tmp;
	wl_list_for_each_safe(entered, tmp, &surface->current_outputs, link) {
		bool managed = false;
		bool active = surface_output_visible(surface, entered->output, &managed);
		// The removed node may have been this scene's last surface node.
		if (removed_scene) {
			struct wlr_scene_output *removed_scene_output;
			wl_list_for_each(removed_scene_output, &removed_scene->outputs, link) {
				managed |= entered->output == removed_scene_output->output;
			}
		}
		if (!managed) {
			continue;
		}
		entered->suspended = !visible;
		if (visible && !active) {
			wlr_surface_send_leave(surface, entered->output);
		}
	}
	return visible;
}

static double get_surface_preferred_buffer_scale(struct wlr_surface *surface) {
	double scale = 1;
	struct wlr_surface_output *surface_output;
	wl_list_for_each(surface_output, &surface->current_outputs, link) {
		if (surface_output->output->scale > scale) {
			scale = surface_output->output->scale;
		}
	}
	return scale;
}

// Output used for frame pacing (surface frame callbacks, presentation
// time feedback, etc), may be NULL
static struct wlr_output *get_surface_frame_pacing_output(struct wlr_surface *surface) {
	struct wlr_output *frame_pacing_output = NULL;
	struct wlr_surface_output *surface_output;
	wl_list_for_each(surface_output, &surface->current_outputs, link) {
		if (!surface_output->suspended && (frame_pacing_output == NULL ||
				surface_output->output->refresh > frame_pacing_output->refresh)) {
			frame_pacing_output = surface_output->output;
		}
	}
	return frame_pacing_output;
}

static int get_tf_preference(enum wlr_color_transfer_function tf) {
	switch (tf) {
	case WLR_COLOR_TRANSFER_FUNCTION_GAMMA22:
		return 0;
	case WLR_COLOR_TRANSFER_FUNCTION_ST2084_PQ:
		return 1;
	case WLR_COLOR_TRANSFER_FUNCTION_BT1886:
	case WLR_COLOR_TRANSFER_FUNCTION_SRGB:
	case WLR_COLOR_TRANSFER_FUNCTION_EXT_LINEAR:
		return -1;
	}
	abort(); // unreachable
}

static int get_primaries_preference(enum wlr_color_named_primaries primaries) {
	switch (primaries) {
	case WLR_COLOR_NAMED_PRIMARIES_SRGB:
		return 0;
	case WLR_COLOR_NAMED_PRIMARIES_BT2020:
		return 1;
	}
	abort(); // unreachable
}

static void get_surface_preferred_image_description(struct wlr_surface *surface,
		struct wlr_image_description_v1_data *out) {
	struct wlr_output_image_description preferred = {
		.transfer_function = WLR_COLOR_TRANSFER_FUNCTION_GAMMA22,
		.primaries = WLR_COLOR_NAMED_PRIMARIES_SRGB,
	};

	struct wlr_surface_output *surface_output;
	wl_list_for_each(surface_output, &surface->current_outputs, link) {
		const struct wlr_output_image_description *img_desc =
			surface_output->output->image_description;
		if (img_desc == NULL) {
			continue;
		}
		if (get_tf_preference(preferred.transfer_function) < get_tf_preference(img_desc->transfer_function)) {
			preferred.transfer_function = img_desc->transfer_function;
		}
		if (get_primaries_preference(preferred.primaries) < get_primaries_preference(img_desc->primaries)) {
			preferred.primaries = img_desc->primaries;
		}
	}

	*out = (struct wlr_image_description_v1_data){
		.tf_named = wlr_color_manager_v1_transfer_function_from_wlr(preferred.transfer_function),
		.primaries_named = wlr_color_manager_v1_primaries_from_wlr(preferred.primaries),
	};
}

static void handle_scene_buffer_outputs_update(
		struct wl_listener *listener, void *data) {
	struct wlr_scene_surface *surface =
		wl_container_of(listener, surface, outputs_update);
	struct wlr_scene *scene = scene_node_get_root(&surface->buffer->node);
	if (!surface->surface) {
		return;
	}

	bool visible = surface_update_outputs(surface->surface, NULL);
	// If the surface is no longer visible on any output, keep the last sent
	// preferred configuration to avoid unnecessary redraws
	if (!visible) {
		return;
	}

	double scale = get_surface_preferred_buffer_scale(surface->surface);
	wlr_fractional_scale_v1_notify_scale(surface->surface, scale);
	wlr_surface_set_preferred_buffer_scale(surface->surface, ceil(scale));

	if (scene->color_manager_v1 != NULL) {
		struct wlr_image_description_v1_data img_desc = {0};
		get_surface_preferred_image_description(surface->surface, &img_desc);
		wlr_color_manager_v1_set_surface_preferred_image_description(scene->color_manager_v1,
			surface->surface, &img_desc);
	}
}

static void handle_scene_buffer_output_sample(
		struct wl_listener *listener, void *data) {
	struct wlr_scene_surface *surface =
		wl_container_of(listener, surface, output_sample);
	const struct wlr_scene_output_sample_event *event = data;
	struct wlr_output *output = event->output->output;

	struct wlr_linux_drm_syncobj_surface_v1_state *syncobj_surface_state =
		surface->surface ? wlr_linux_drm_syncobj_v1_get_surface_state(surface->surface) : NULL;
	struct wlr_drm_syncobj_merger *release_merger = surface->frozen ?
		surface->frozen_release : (syncobj_surface_state ?
		syncobj_surface_state->release_merger : NULL);
	if (release_merger) {
		bool ok = true;
		if (event->release_timeline) {
			ok = wlr_drm_syncobj_merger_add(release_merger, event->release_timeline,
				event->release_point, output->event_loop);
		} else if (surface->frozen_buffer) {
			ok = wlr_drm_syncobj_merger_add_dmabuf(release_merger,
				surface->frozen_buffer, output->event_loop);
		}
		if (!ok) {
			wlr_log(WLR_ERROR, "Failed to record a frozen buffer release point");
			return;
		}
	}

	if (!surface->surface) {
		presentation_feedback_set_output(surface->frozen_feedback, output,
			event->direct_scanout);
		surface->frozen_feedback = NULL;
		return;
	}

	if (get_surface_frame_pacing_output(surface->surface) != output) {
		return;
	}

	uint32_t seq = surface->frozen ? surface->frozen_seq : surface->surface->current.seq;
	// Another scene node may hold feedback for the sampled commit, so look for it first.
	struct wlr_presentation_feedback *feedback = NULL;
	struct wlr_addon *source_addon =
		wlr_addon_find(&surface->surface->addons, NULL, &source_addon_impl);
	struct scene_surface_addon *source = wl_container_of(source_addon, source, addon);
	struct wlr_scene_surface *other;
	wl_list_for_each(other, &source->surfaces, link) {
		if (other->frozen_seq == seq && other->frozen_feedback) {
			feedback = other->frozen_feedback;
			other->frozen_feedback = NULL;
			break;
		}
	}
	if (!feedback && !surface->frozen) {
		feedback = wlr_presentation_surface_sampled(surface->surface);
	}
	presentation_feedback_set_output(feedback, output, event->direct_scanout);
}

static void handle_scene_buffer_frame_done(
		struct wl_listener *listener, void *data) {
	struct wlr_scene_surface *surface =
		wl_container_of(listener, surface, frame_done);
	struct wlr_scene_frame_done_event *event = data;
	if (!surface->surface) {
		return;
	}
	if (get_surface_frame_pacing_output(surface->surface) != event->output->output) {
		return;
	}

	wlr_surface_send_frame_done(surface->surface, &event->when);
}

void wlr_scene_surface_send_frame_done(struct wlr_scene_surface *scene_surface,
		const struct timespec *when) {
	if (!scene_surface->surface) {
		return;
	}
	if (!pixman_region32_empty(&scene_surface->buffer->node.visible)) {
		wlr_surface_send_frame_done(scene_surface->surface, when);
	}
}

static void scene_surface_handle_surface_destroy(
		struct wl_listener *listener, void *data) {
	struct wlr_scene_surface *surface =
		wl_container_of(listener, surface, surface_destroy);

	surface->surface_destroyed = true;
	if (surface->frozen) {
		wl_list_remove(&surface->link);
		wl_list_init(&surface->link);
		wl_list_remove(&surface->surface_destroy.link);
		wl_list_init(&surface->surface_destroy.link);
		surface->surface = NULL;
		return;
	}
	wlr_scene_node_destroy(&surface->buffer->node);
}

// This is used for wlr_scene where it unconditionally locks buffers preventing
// reuse of the existing texture for shm clients. With the usage pattern of
// wlr_scene surface handling, we can mark its locked buffer as safe
// for mutation.
static void client_buffer_mark_next_can_damage(struct wlr_client_buffer *buffer) {
	buffer->n_ignore_locks++;
}

static void scene_buffer_unmark_client_buffer(struct wlr_scene_buffer *scene_buffer) {
	if (!scene_buffer->buffer) {
		return;
	}

	struct wlr_client_buffer *buffer = wlr_client_buffer_get(scene_buffer->buffer);
	if (!buffer) {
		return;
	}

	// If the buffer was a single-pixel buffer where we cached its color
	// then it won't have been marked as damage-allowed.
	if (buffer->n_ignore_locks > 0) {
		buffer->n_ignore_locks--;
	}
}

static int min(int a, int b) {
	return a < b ? a : b;
}

static void surface_reconfigure(struct wlr_scene_surface *scene_surface) {
	struct wlr_scene_buffer *scene_buffer = scene_surface->buffer;
	struct wlr_surface *surface = scene_surface->surface;
	struct wlr_surface_state *state = &surface->current;

	struct wlr_fbox src_box;
	wlr_surface_get_buffer_source_box(surface, &src_box);

	pixman_region32_t opaque;
	pixman_region32_init(&opaque);
	pixman_region32_copy(&opaque, &surface->opaque_region);

	int width = state->width;
	int height = state->height;

	if (!wlr_box_empty(&scene_surface->clip)) {
		struct wlr_box *clip = &scene_surface->clip;

		int buffer_width = state->buffer_width;
		int buffer_height = state->buffer_height;
		width = min(clip->width, width - clip->x);
		height = min(clip->height, height - clip->y);

		wlr_fbox_transform(&src_box, &src_box, state->transform,
			buffer_width, buffer_height);
		wlr_output_transform_coords(state->transform, &buffer_width, &buffer_height);

		src_box.x += (double)(clip->x * src_box.width) / state->width;
		src_box.y += (double)(clip->y * src_box.height) / state->height;
		src_box.width *= (double)width / state->width;
		src_box.height *= (double)height / state->height;

		wlr_fbox_transform(&src_box, &src_box, wlr_output_transform_invert(state->transform),
			buffer_width, buffer_height);

		pixman_region32_translate(&opaque, -clip->x, -clip->y);
		pixman_region32_intersect_rect(&opaque, &opaque, 0, 0, width, height);
	}

	if (width <= 0 || height <= 0) {
		wlr_scene_buffer_set_buffer(scene_buffer, NULL);
		pixman_region32_fini(&opaque);
		return;
	}

	float opacity = 1.0;
	const struct wlr_alpha_modifier_surface_v1_state *alpha_modifier_state =
		wlr_alpha_modifier_v1_get_surface_state(surface);
	if (alpha_modifier_state != NULL) {
		opacity = (float)alpha_modifier_state->multiplier;
	}

	enum wlr_color_transfer_function tf = WLR_COLOR_TRANSFER_FUNCTION_GAMMA22;
	enum wlr_color_named_primaries primaries = WLR_COLOR_NAMED_PRIMARIES_SRGB;
	const struct wlr_image_description_v1_data *img_desc =
		wlr_surface_get_image_description_v1_data(surface);
	if (img_desc != NULL) {
		tf = wlr_color_manager_v1_transfer_function_to_wlr(img_desc->tf_named);
		primaries = wlr_color_manager_v1_primaries_to_wlr(img_desc->primaries_named);
	}

	enum wlr_color_encoding color_encoding = WLR_COLOR_ENCODING_NONE;
	enum wlr_color_range color_range = WLR_COLOR_RANGE_NONE;
	const struct wlr_color_representation_v1_surface_state *color_repr =
		wlr_color_representation_v1_get_surface_state(surface);
	if (color_repr != NULL) {
		if (color_repr->coefficients != 0) {
			color_encoding = wlr_color_representation_v1_color_encoding_to_wlr(color_repr->coefficients);
		}
		if (color_repr->range != 0) {
			color_range = wlr_color_representation_v1_color_range_to_wlr(color_repr->range);
		}
	}

	wlr_scene_buffer_set_opaque_region(scene_buffer, &opaque);
	wlr_scene_buffer_set_source_box(scene_buffer, &src_box);
	wlr_scene_buffer_set_dest_size(scene_buffer, width, height);
	wlr_scene_buffer_set_transform(scene_buffer, state->transform);
	wlr_scene_buffer_set_opacity(scene_buffer, opacity);
	wlr_scene_buffer_set_transfer_function(scene_buffer, tf);
	wlr_scene_buffer_set_primaries(scene_buffer, primaries);
	wlr_scene_buffer_set_color_encoding(scene_buffer, color_encoding);
	wlr_scene_buffer_set_color_range(scene_buffer, color_range);

	scene_buffer_unmark_client_buffer(scene_buffer);

	if (surface->buffer) {
		// If we've cached the buffer's single-pixel buffer color
		// then any in-place updates to the texture wouldn't be
		// reflected in rendering. So only allow in-place texture
		// updates if it's not a single pixel buffer.
		bool is_single_pixel_buffer = false;
		if (&surface->buffer->base == scene_buffer->buffer) {
			// surface->buffer->source may already be NULL if the client destroyed
			// the source buffer. Use cached state from the last buffer set.
			is_single_pixel_buffer = scene_buffer->is_single_pixel_buffer;
		} else if (surface->buffer->source != NULL) {
			struct wlr_single_pixel_buffer_v1 *spb =
				wlr_single_pixel_buffer_v1_try_from_buffer(surface->buffer->source);
			is_single_pixel_buffer = spb != NULL;
		}
		if (!is_single_pixel_buffer) {
			client_buffer_mark_next_can_damage(surface->buffer);
		}

		struct wlr_linux_drm_syncobj_surface_v1_state *syncobj_surface_state =
			wlr_linux_drm_syncobj_v1_get_surface_state(surface);

		struct wlr_scene_buffer_set_buffer_options options = {
			.damage = &surface->buffer_damage,
		};
		if (syncobj_surface_state != NULL) {
			options.wait_timeline = syncobj_surface_state->acquire_timeline;
			options.wait_point = syncobj_surface_state->acquire_point;
		}
		wlr_scene_buffer_set_buffer_with_options(scene_buffer,
			&surface->buffer->base, &options);
	} else {
		wlr_scene_buffer_set_buffer(scene_buffer, NULL);
	}

	pixman_region32_fini(&opaque);
}

static void handle_scene_surface_surface_commit(
		struct wl_listener *listener, void *data) {
	struct wlr_scene_surface *surface =
		wl_container_of(listener, surface, surface_commit);

	if (surface->frozen_feedback && surface->frozen_seq != surface->surface->current.seq) {
		wlr_presentation_feedback_destroy(surface->frozen_feedback);
		surface->frozen_feedback = NULL;
	}

	surface_reconfigure(surface);

	// If the surface has requested a frame done event, honour that. The
	// frame_callback_list will be populated in this case. We should only
	// schedule a frame however if any scene node displaying the surface
	// is visible, even if this node is disabled.
	struct wlr_output *output = get_surface_frame_pacing_output(surface->surface);
	if (!wl_list_empty(&surface->surface->current.frame_callback_list) && output) {
		wlr_output_schedule_frame(output);
	}
}

static bool scene_buffer_point_accepts_input(struct wlr_scene_buffer *scene_buffer,
		double *sx, double *sy) {
	struct wlr_scene_surface *scene_surface =
		wlr_scene_surface_try_from_buffer(scene_buffer);
	if (!scene_surface) {
		return false;
	}

	*sx += scene_surface->clip.x;
	*sy += scene_surface->clip.y;

	if (scene_surface->frozen) {
		return *sx >= 0 && *sy >= 0 && pixman_region32_contains_point(
			&scene_surface->frozen_input, floor(*sx), floor(*sy), NULL);
	}

	struct wlr_surface *surface = scene_surface->surface;
#if WLR_HAS_XWAYLAND
	struct wlr_xwayland_surface *xsurface =
		wlr_xwayland_surface_try_from_wlr_surface(surface);
	if (xsurface != NULL) {
		return wlr_xwayland_surface_point_accepts_input(
			xsurface, *sx, *sy);
	}
#endif

	return wlr_surface_point_accepts_input(surface, *sx, *sy);
}

static void surface_addon_destroy(struct wlr_addon *addon) {
	struct wlr_scene_surface *surface = wl_container_of(addon, surface, addon);

	if (!surface->frozen) {
		scene_buffer_unmark_client_buffer(surface->buffer);
	}

	wl_list_remove(&surface->link);
	if (!surface->surface_destroyed) {
		surface_update_outputs(surface->surface, scene_node_get_root(&surface->buffer->node));
	}
	if (surface->frozen_feedback && !surface->surface_destroyed) {
		struct wlr_addon *source_addon =
			wlr_addon_find(&surface->surface->addons, NULL, &source_addon_impl);
		struct scene_surface_addon *source =
			wl_container_of(source_addon, source, addon);
		struct wlr_scene_surface *other;
		wl_list_for_each(other, &source->surfaces, link) {
			uint32_t seq = other->frozen ? other->frozen_seq : other->surface->current.seq;
			if (seq != surface->frozen_seq) {
				continue;
			}
			if (other->frozen_feedback) {
				wl_list_insert_list(&other->frozen_feedback->resources,
					&surface->frozen_feedback->resources);
				wl_list_init(&surface->frozen_feedback->resources);
			} else {
				other->frozen_feedback = surface->frozen_feedback;
				other->frozen_seq = surface->frozen_seq;
				surface->frozen_feedback = NULL;
			}
			break;
		}
	}
	wlr_presentation_feedback_destroy(surface->frozen_feedback);
	wlr_drm_syncobj_merger_unref(surface->frozen_release);
	wlr_buffer_unlock(surface->frozen_buffer);
	pixman_region32_fini(&surface->frozen_input);
	wlr_addon_finish(&surface->addon);

	wl_list_remove(&surface->outputs_update.link);
	wl_list_remove(&surface->output_sample.link);
	wl_list_remove(&surface->frame_done.link);
	wl_list_remove(&surface->surface_destroy.link);
	wl_list_remove(&surface->surface_commit.link);

	free(surface);
}

static const struct wlr_addon_interface surface_addon_impl = {
	.name = "wlr_scene_surface",
	.destroy = surface_addon_destroy,
};

static void source_addon_destroy(struct wlr_addon *addon) {
	struct scene_surface_addon *source = wl_container_of(addon, source, addon);
	while (!wl_list_empty(&source->surfaces)) {
		struct wlr_scene_surface *surface =
			wl_container_of(source->surfaces.next, surface, link);
		scene_surface_handle_surface_destroy(&surface->surface_destroy, NULL);
	}
	wlr_addon_finish(&source->addon);
	free(source);
}

static const struct wlr_addon_interface source_addon_impl = {
	.name = "wlr_scene_surface_source",
	.destroy = source_addon_destroy,
};

struct wlr_scene_surface *wlr_scene_surface_try_from_buffer(
		struct wlr_scene_buffer *scene_buffer) {
	struct wlr_addon *addon = wlr_addon_find(&scene_buffer->node.addons,
		scene_buffer, &surface_addon_impl);
	if (!addon) {
		return NULL;
	}

	struct wlr_scene_surface *surface = wl_container_of(addon, surface, addon);
	return surface->surface ? surface : NULL;
}

struct wlr_scene_surface *wlr_scene_surface_create(struct wlr_scene_tree *parent,
		struct wlr_surface *wlr_surface) {
	struct wlr_scene_surface *surface = calloc(1, sizeof(*surface));
	if (surface == NULL) {
		return NULL;
	}

	struct scene_surface_addon *source;
	struct wlr_addon *source_addon = wlr_addon_find(&wlr_surface->addons, NULL,
		&source_addon_impl);
	if (source_addon) {
		source = wl_container_of(source_addon, source, addon);
	} else {
		source = calloc(1, sizeof(*source));
		if (!source) {
			free(surface);
			return NULL;
		}
		wl_list_init(&source->surfaces);
		wlr_addon_init(&source->addon, &wlr_surface->addons, NULL,
				&source_addon_impl);
	}

	struct wlr_scene_buffer *scene_buffer = wlr_scene_buffer_create(parent, NULL);
	if (!scene_buffer) {
		free(surface);
		return NULL;
	}

	surface->buffer = scene_buffer;
	surface->surface = wlr_surface;
	pixman_region32_init(&surface->frozen_input);
	scene_buffer->point_accepts_input = scene_buffer_point_accepts_input;

	surface->outputs_update.notify = handle_scene_buffer_outputs_update;
	wl_signal_add(&scene_buffer->events.outputs_update, &surface->outputs_update);

	surface->output_sample.notify = handle_scene_buffer_output_sample;
	wl_signal_add(&scene_buffer->events.output_sample, &surface->output_sample);

	surface->frame_done.notify = handle_scene_buffer_frame_done;
	wl_signal_add(&scene_buffer->events.frame_done, &surface->frame_done);

	surface->surface_destroy.notify = scene_surface_handle_surface_destroy;
	wl_signal_add(&wlr_surface->events.destroy, &surface->surface_destroy);

	surface->surface_commit.notify = handle_scene_surface_surface_commit;
	wl_signal_add(&wlr_surface->events.commit, &surface->surface_commit);

	wlr_addon_init(&surface->addon, &scene_buffer->node.addons,
		scene_buffer, &surface_addon_impl);
	wl_list_insert(&source->surfaces, &surface->link);

	surface_reconfigure(surface);

	return surface;
}

void scene_surface_set_clip(struct wlr_scene_surface *surface, struct wlr_box *clip) {
	if (wlr_box_equal(clip, &surface->clip)) {
		return;
	}

	if (clip) {
		surface->clip = *clip;
	} else {
		surface->clip = (struct wlr_box){0};
	}

	surface_reconfigure(surface);
}

struct wlr_scene_surface *scene_surface_create_frozen(struct wlr_scene_tree *parent,
		struct wlr_scene_surface *source) {
	assert(!source->frozen && source->surface);
	struct wlr_scene_surface *copy = wlr_scene_surface_create(parent, source->surface);
	if (!copy) {
		return NULL;
	}
	wl_list_remove(&copy->surface_commit.link);
	wl_list_init(&copy->surface_commit.link);
	// Prevent in-place texture updates to the saved buffer.
	scene_buffer_unmark_client_buffer(copy->buffer);
	copy->frozen = true;
	copy->frozen_seq = source->surface->current.seq;
	copy->clip = source->clip;

#if WLR_HAS_XWAYLAND
	struct wlr_xwayland_surface *xsurface =
		wlr_xwayland_surface_try_from_wlr_surface(source->surface);
	if (xsurface != NULL) {
		wlr_xwayland_surface_get_input_region(xsurface, &copy->frozen_input);
	} else
#endif
	{
		pixman_region32_copy(&copy->frozen_input,
			&source->surface->input_region);
	}
	if (!scene_buffer_copy(copy->buffer, source->buffer)) {
		wlr_scene_node_destroy(&copy->buffer->node);
		return NULL;
	}
	struct wlr_buffer *buffer = source->buffer->buffer;
	struct wlr_client_buffer *client_buffer = buffer ?
		wlr_client_buffer_get(buffer) : NULL;
	if (client_buffer && client_buffer->source) {
		buffer = client_buffer->source;
	}
	if (buffer) {
		copy->frozen_buffer = wlr_buffer_lock(buffer);
	}
	struct wlr_linux_drm_syncobj_surface_v1_state *syncobj_surface_state =
		source->surface ? wlr_linux_drm_syncobj_v1_get_surface_state(source->surface) : NULL;
	struct wlr_drm_syncobj_merger *release_merger = source->frozen ?
		source->frozen_release : (syncobj_surface_state ?
		syncobj_surface_state->release_merger : NULL);
	if (release_merger) {
		copy->frozen_release = wlr_drm_syncobj_merger_ref(release_merger);
		struct wlr_linux_drm_syncobj_surface_v1_state captured = {
			.release_merger = release_merger,
		};
		if (buffer && !wlr_linux_drm_syncobj_v1_state_signal_release_with_buffer(
			&captured, buffer)) {
			wlr_scene_node_destroy(&copy->buffer->node);
			return NULL;
		}
	}
	return copy;
}

void scene_surface_freeze_feedback(struct wlr_scene_surface *surface) {
	assert(surface->frozen);
	if (!surface->surface) {
		return;
	}
	if (surface->frozen_seq == surface->surface->current.seq) {
		surface->frozen_feedback = wlr_presentation_surface_sampled(surface->surface);
	}
	if (!surface->frozen_feedback) {
		struct wlr_addon *source_addon =
			wlr_addon_find(&surface->surface->addons, NULL, &source_addon_impl);
		struct scene_surface_addon *source =
			wl_container_of(source_addon, source, addon);
		struct wlr_scene_surface *other;
		wl_list_for_each(other, &source->surfaces, link) {
			if (other->frozen_seq == surface->frozen_seq && other->frozen_feedback) {
				surface->frozen_feedback = other->frozen_feedback;
				other->frozen_feedback = NULL;
				break;
			}
		}
	}
}
