#include <assert.h>
#include <drm_fourcc.h>
#include <stdio.h>
#include <stdlib.h>
#include <wlr/backend/interface.h>
#include <wlr/interfaces/wlr_ext_image_capture_source_v1.h>
#include <wlr/interfaces/wlr_output.h>
#include <wlr/render/swapchain.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/util/log.h>

#include "types/wlr_output.h"
#include "types/wlr_scene.h"

enum scene_source_type {
	WLR_SCENE_CAPTURE_SOURCE_NODE,
	WLR_SCENE_CAPTURE_SOURCE_OUTPUT,
};

struct scene_source {
	struct wlr_ext_image_capture_source_v1 base;

	enum scene_source_type type;

	struct wlr_backend backend;
	struct wlr_output output;
	struct wlr_scene_output *scene_output;

	size_t num_started;
	bool with_cursors;

	struct wl_listener scene_output_destroy;
	struct wl_listener output_frame;
};

struct scene_node_source_frame_event {
	struct wlr_ext_image_capture_source_v1_frame_event base;
	struct wlr_buffer *buffer;
	struct timespec when;
};

static void scene_source_get_extents(const struct scene_source *source,
	struct wlr_box *extents);
static float scene_source_get_scale(const struct scene_source *source);
static void scene_source_update_cursors(const struct scene_source *source);
static struct wlr_ext_image_capture_source_v1_cursor *scene_source_get_pointer_cursor(
	const struct scene_source *source);

static size_t last_output_num = 0;

static void source_render(struct scene_source *source) {
	struct wlr_scene_output *scene_output = source->scene_output;

	struct wlr_box extents;
	scene_source_get_extents(source, &extents);
	if (extents.width == 0 || extents.height == 0) {
		return;
	}

	float scale = scene_source_get_scale(source);
	wlr_scene_output_set_position(scene_output, extents.x, extents.y);
	int buffer_width = (int)ceilf(extents.width * scale);
	int buffer_height = (int)ceilf(extents.height * scale);

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);
	wlr_output_state_set_scale(&state, scale);
	wlr_output_state_set_custom_mode(&state, buffer_width, buffer_height, 0);
	bool ok = wlr_scene_output_build_state(scene_output, &state, NULL) &&
		wlr_output_commit_state(scene_output->output, &state);
	wlr_output_state_finish(&state);

	if (!ok) {
		// TODO: send failure
		return;
	}
}

static void source_start(struct wlr_ext_image_capture_source_v1 *base, bool with_cursors) {
	struct scene_source *source = wl_container_of(base, source, base);

	source->num_started++;
	if (source->num_started > 1) {
		return;
	}

	source->with_cursors = with_cursors;
	scene_source_update_cursors(source);

	source_render(source);

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(source->scene_output, &now);
}

static void source_stop(struct wlr_ext_image_capture_source_v1 *base) {
	struct scene_source *source = wl_container_of(base, source, base);

	source->num_started--;
	if (source->num_started > 0) {
		return;
	}

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, false);
	wlr_output_commit_state(&source->output, &state);
	wlr_output_state_finish(&state);
}

static void source_request_frame(struct wlr_ext_image_capture_source_v1 *base,
		bool schedule_frame) {
	struct scene_source *source = wl_container_of(base, source, base);
	if (source->output.frame_pending) {
		wlr_output_send_frame(&source->output);
	}
	if (schedule_frame) {
		wlr_output_update_needs_frame(&source->output);
	}
}

static void source_copy_frame(struct wlr_ext_image_capture_source_v1 *base,
		struct wlr_ext_image_copy_capture_frame_v1 *frame,
		struct wlr_ext_image_capture_source_v1_frame_event *base_event) {
	struct scene_source *source = wl_container_of(base, source, base);
	struct scene_node_source_frame_event *event = wl_container_of(base_event, event, base);

	if (wlr_ext_image_copy_capture_frame_v1_copy_buffer(frame,
			event->buffer, source->output.renderer)) {
		wlr_ext_image_copy_capture_frame_v1_ready(frame,
			source->output.transform, &event->when);
	}
}

static struct wlr_ext_image_capture_source_v1_cursor *source_get_pointer_cursor(
		struct wlr_ext_image_capture_source_v1 *base, struct wlr_seat *seat) {
	struct scene_source *source = wl_container_of(base, source, base);
	return scene_source_get_pointer_cursor(source);
}

static const struct wlr_ext_image_capture_source_v1_interface source_impl = {
	.start = source_start,
	.stop = source_stop,
	.request_frame = source_request_frame,
	.copy_frame = source_copy_frame,
	.get_pointer_cursor = source_get_pointer_cursor,
};

static const struct wlr_backend_impl backend_impl = {0};

static void source_update_buffer_constraints(struct scene_source *source,
		const struct wlr_output_state *state) {
	struct wlr_output *output = &source->output;

	if (!wlr_output_configure_primary_swapchain(output, state, &output->swapchain)) {
		return;
	}

	wlr_ext_image_capture_source_v1_set_constraints_from_swapchain(&source->base,
		output->swapchain, output->renderer);
}

static bool output_test(struct wlr_output *output, const struct wlr_output_state *state) {
	uint32_t supported =
		WLR_OUTPUT_STATE_BACKEND_OPTIONAL |
		WLR_OUTPUT_STATE_BUFFER |
		WLR_OUTPUT_STATE_ENABLED |
		WLR_OUTPUT_STATE_MODE;
	if ((state->committed & ~supported) != 0) {
		return false;
	}

	if (state->committed & WLR_OUTPUT_STATE_BUFFER) {
		int pending_width, pending_height;
		output_pending_resolution(output, state,
			&pending_width, &pending_height);
		if (state->buffer->width != pending_width ||
				state->buffer->height != pending_height) {
			return false;
		}
		struct wlr_fbox src_box;
		output_state_get_buffer_src_box(state, &src_box);
		if (src_box.x != 0.0 || src_box.y != 0.0 ||
				src_box.width != (double)state->buffer->width ||
				src_box.height != (double)state->buffer->height) {
			return false;
		}
	}

	return true;
}

static bool output_commit(struct wlr_output *output, const struct wlr_output_state *state) {
	struct scene_source *source = wl_container_of(output, source, output);

	if ((state->committed & WLR_OUTPUT_STATE_ENABLED) && !state->enabled) {
		return true;
	}

	if (state->committed & WLR_OUTPUT_STATE_MODE) {
		source_update_buffer_constraints(source, state);
	}

	if (!(state->committed & WLR_OUTPUT_STATE_BUFFER)) {
		wlr_log(WLR_DEBUG, "Failed to commit capture output: missing buffer");
		return false;
	}

	struct wlr_buffer *buffer = state->buffer;

	pixman_region32_t full_damage;
	pixman_region32_init_rect(&full_damage, 0, 0, buffer->width, buffer->height);

	const pixman_region32_t *damage;
	if (state->committed & WLR_OUTPUT_STATE_DAMAGE) {
		damage = &state->damage;
	} else {
		damage = &full_damage;
	}

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);

	struct scene_node_source_frame_event frame_event = {
		.base = { .damage = damage },
		.buffer = buffer,
		.when = now,
	};
	wl_signal_emit_mutable(&source->base.events.frame, &frame_event.base);

	pixman_region32_fini(&full_damage);

	return true;
}

static const struct wlr_output_impl output_impl = {
	.test = output_test,
	.commit = output_commit,
};

static void source_finish(struct scene_source *source) {
	wl_list_remove(&source->scene_output_destroy.link);
	wl_list_remove(&source->output_frame.link);
	wlr_ext_image_capture_source_v1_finish(&source->base);
	wlr_scene_output_destroy(source->scene_output);
	wlr_output_finish(&source->output);
	wlr_backend_finish(&source->backend);
}

static void source_handle_scene_output_destroy(struct wl_listener *listener, void *data) {
	struct scene_source *source = wl_container_of(listener, source, scene_output_destroy);
	source->scene_output = NULL;
	wl_list_remove(&source->scene_output_destroy.link);
	wl_list_init(&source->scene_output_destroy.link);
}

static void source_handle_output_frame(struct wl_listener *listener, void *data) {
	struct scene_source *source = wl_container_of(listener, source, output_frame);
	if (source->scene_output == NULL) {
		return;
	}

	if (!wlr_scene_output_needs_frame(source->scene_output)) {
		return;
	}

	// We can only emit frames with damage
	if (!pixman_region32_empty(&source->scene_output->pending_commit_damage)) {
		source_render(source);
	}

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(source->scene_output, &now);
}

static void source_init(struct scene_source *source, enum scene_source_type type,
		struct wlr_scene *scene, struct wl_event_loop *event_loop,
		struct wlr_allocator *allocator, struct wlr_renderer *renderer) {
	wlr_ext_image_capture_source_v1_init(&source->base, &source_impl);
	source->type = type;

	wlr_backend_init(&source->backend, &backend_impl);
	source->backend.buffer_caps = WLR_BUFFER_CAP_DMABUF | WLR_BUFFER_CAP_SHM;

	wlr_output_init(&source->output, &source->backend, &output_impl, event_loop, NULL);

	size_t output_num = ++last_output_num;
	char name[64];
	snprintf(name, sizeof(name), "CAPTURE-%zu", output_num);
	wlr_output_set_name(&source->output, name);

	wlr_output_init_render(&source->output, allocator, renderer);

	source->scene_output = wlr_scene_output_create(scene, &source->output);

	source->scene_output_destroy.notify = source_handle_scene_output_destroy;
	wl_signal_add(&source->scene_output->events.destroy, &source->scene_output_destroy);

	source->output_frame.notify = source_handle_output_frame;
	wl_signal_add(&source->output.events.frame, &source->output_frame);
}

struct scene_node_source {
	struct scene_source base;
	struct wlr_scene_node *node;

	struct wl_listener node_destroy;
};

static void node_source_handle_node_destroy(struct wl_listener *listener, void *data) {
	struct scene_node_source *source = wl_container_of(listener, source, node_destroy);
	wl_list_remove(&source->node_destroy.link);
	source_finish(&source->base);
	free(source);
}

struct wlr_ext_image_capture_source_v1 *wlr_ext_image_capture_source_v1_create_with_scene_node(
		struct wlr_scene_node *node, struct wl_event_loop *event_loop,
		struct wlr_allocator *allocator, struct wlr_renderer *renderer) {
	struct scene_node_source *source = calloc(1, sizeof(*source));
	if (source == NULL) {
		return NULL;
	}

	struct wlr_scene *scene = scene_node_get_root(node);

	source_init(&source->base, WLR_SCENE_CAPTURE_SOURCE_NODE, scene, event_loop,
		allocator, renderer);

	source->node = node;

	source->node_destroy.notify = node_source_handle_node_destroy;
	wl_signal_add(&node->events.destroy, &source->node_destroy);

	return &source->base.base;
}

struct tracked_cursor {
	struct wl_list link; // scene_output_source.cursors
	struct wlr_output_cursor *source;
	struct wlr_output_cursor *puppet;

	struct wl_listener source_texture_update;
	struct wl_listener source_destroy;
};

static void tracked_cursor_handle_update(struct wl_listener *listener, void *data) {
	struct tracked_cursor *tracked = wl_container_of(listener, tracked, source_texture_update);

	struct wlr_output_cursor *source = tracked->source;
	// both outputs have the same scale
	float scale = source->output->scale;
	int width = (int)ceil(source->width / scale);
	int height = (int)ceil(source->height / scale);
	int hotspot_x = (int)round(source->hotspot_x / scale);
	int hotspot_y = (int)round(source->hotspot_y / scale);

	output_cursor_set_texture(tracked->puppet, source->texture, false,
		&source->src_box, width, height, source->transform, hotspot_x, hotspot_y,
		source->wait_timeline, source->wait_point);
}

static void tracked_cursor_destroy(struct tracked_cursor *cursor) {
	wl_list_remove(&cursor->source_texture_update.link);
	wl_list_remove(&cursor->source_destroy.link);
	wl_list_remove(&cursor->link);
	wlr_output_cursor_destroy(cursor->puppet);
	free(cursor);
}

static void tracked_cursor_handle_destroy(struct wl_listener *listener, void *data) {
	struct tracked_cursor *tracked = wl_container_of(listener, tracked, source_destroy);
	tracked_cursor_destroy(tracked);
}

static struct tracked_cursor *tracked_cursor_create(struct wlr_output_cursor *ref,
		struct wlr_output *target) {
	struct tracked_cursor *tracked = calloc(1, sizeof(*tracked));
	if (tracked == NULL) {
		return NULL;
	}
	tracked->puppet = wlr_output_cursor_create(target);
	if (tracked->puppet == NULL) {
		free(tracked);
		return NULL;
	}
	tracked->source = ref;

	tracked->source_texture_update.notify = tracked_cursor_handle_update;
	wl_signal_add(&ref->events.texture_update, &tracked->source_texture_update);
	tracked->source_destroy.notify = tracked_cursor_handle_destroy;
	wl_signal_add(&ref->events.destroy, &tracked->source_destroy);

	// set initial texture
	tracked_cursor_handle_update(&tracked->source_texture_update, NULL);

	return tracked;
}


struct scene_output_source {
	struct scene_source base;
	struct wlr_addon addon;

	struct wlr_scene_output *ref_output;
	struct wl_list cursors; // tracked_cursor.link

	// wlr_output has no notion of seats or pointers. Feed a single cursor source
	// with whatever sets the first cursor.
	struct {
		struct wlr_ext_image_capture_source_v1_cursor base;
		struct session_cursor *tracked;
		bool needs_frame;
	} cursor_source;

	struct wl_listener ref_output_commit;
	struct wl_listener ref_output_destroy;
};

struct session_cursor {
	struct scene_output_source *parent;
	struct wlr_output_cursor *source;

	struct wl_listener source_texture_update;
	struct wl_listener source_destroy;
};

static void session_cursor_update(struct session_cursor *cursor) {
	struct scene_output_source *parent = cursor->parent;
	struct wlr_ext_image_capture_source_v1_cursor *source = &parent->cursor_source.base;
	source->entered = cursor->source->enabled && cursor->source->visible;
	if (source->entered) {
		source->x = round(cursor->source->x);
		source->y = round(cursor->source->y);
		source->hotspot.x = cursor->source->hotspot_x;
		source->hotspot.y = cursor->source->hotspot_y;
	}
	wl_signal_emit_mutable(&source->events.update, NULL);
}

static void session_cursor_handle_update(struct wl_listener *listener, void *data) {
	struct session_cursor *cursor = wl_container_of(listener, cursor, source_texture_update);
	struct scene_output_source *parent = cursor->parent;
	struct wlr_output_cursor *source = cursor->source;

	session_cursor_update(cursor);

	if (source->texture == NULL || !parent->cursor_source.base.entered) {
		return;
	}

	struct wlr_ext_image_capture_source_v1 *img_source =
		&parent->cursor_source.base.base;
	if (source->width != img_source->width || source->height != img_source->height) {
		img_source->width = source->width;
		img_source->height = source->height;
		wl_signal_emit_mutable(&img_source->events.constraints_update, NULL);
	}

	pixman_region32_t full_damage;
	pixman_region32_init_rect(&full_damage, 0, 0, source->width, source->height);
	struct wlr_ext_image_capture_source_v1_frame_event frame_event = {
		.damage = &full_damage,
	};
	wl_signal_emit_mutable(&img_source->events.frame, &frame_event);
	parent->cursor_source.needs_frame = false;
}

static void session_cursor_destroy(struct session_cursor *cursor) {
	if (cursor != NULL) {
		cursor->parent->cursor_source.base.entered = false;
		wl_signal_emit_mutable(&cursor->parent->cursor_source.base.events.update, NULL);

		cursor->parent->cursor_source.tracked = NULL;
		wl_list_remove(&cursor->source_texture_update.link);
		wl_list_remove(&cursor->source_destroy.link);
		free(cursor);
	}
}

static void session_cursor_handle_destroy(struct wl_listener *listener, void *data) {
	struct session_cursor *tracked = wl_container_of(listener, tracked, source_destroy);
	session_cursor_destroy(tracked);
}

static struct session_cursor *session_cursor_create(struct wlr_output_cursor *ref,
		struct scene_output_source *parent) {
	struct session_cursor *cursor = calloc(1, sizeof(*cursor));
	if (cursor == NULL) {
		return NULL;
	}

	cursor->parent = parent;
	cursor->source = ref;

	cursor->source_texture_update.notify = session_cursor_handle_update;
	wl_signal_add(&ref->events.texture_update, &cursor->source_texture_update);
	cursor->source_destroy.notify = session_cursor_handle_destroy;
	wl_signal_add(&ref->events.destroy, &cursor->source_destroy);

	return cursor;
}

static struct tracked_cursor *find_tracked_cursor(struct scene_output_source *source,
		struct wlr_output_cursor *source_cursor) {
	struct tracked_cursor *tracked;
	wl_list_for_each(tracked, &source->cursors, link) {
		if (tracked->source == source_cursor) {
			return tracked;
		}
	}
	return NULL;
}

static void scene_output_source_update_painted_cursors(struct scene_output_source *source) {
	struct wlr_output *real_output = source->ref_output->output;
	struct wlr_output_cursor *source_cursor;
	wl_list_for_each(source_cursor, &real_output->cursors, link) {
		struct tracked_cursor *tracked = find_tracked_cursor(source, source_cursor);
		if (tracked == NULL) {
			tracked = tracked_cursor_create(source_cursor, &source->base.output);
			if (tracked == NULL) {
				return;
			}
			wl_list_insert(&source->cursors, &tracked->link);
		}

		// both outputs have the same scale
		if (tracked->puppet->x != tracked->source->x
				|| tracked->puppet->y != tracked->source->y) {
			float scale = real_output->scale;
			double x = tracked->source->x / scale;
			double y = tracked->source->y / scale;
			wlr_output_cursor_move(tracked->puppet, x, y);
		}
	}
}

static struct wlr_output_cursor* get_first_cursor(struct wlr_output *output) {
	struct wlr_output_cursor *first_cursor;
	wl_list_for_each(first_cursor, &output->cursors, link) {
		return first_cursor;
	}
	return NULL;
}

static void scene_output_source_update_session_cursor(struct scene_output_source *source) {
	if (source->cursor_source.tracked == NULL) {
		struct wlr_output *real_output = source->ref_output->output;
		struct wlr_output_cursor *first_cursor = get_first_cursor(real_output);
		if (first_cursor == NULL) {
			return;
		}
		source->cursor_source.tracked = session_cursor_create(first_cursor, source);
		if (source->cursor_source.tracked == NULL) {
			return;
		}
	}

	struct session_cursor *tracked = source->cursor_source.tracked;
	session_cursor_update(tracked);
	if (source->cursor_source.needs_frame) {
		session_cursor_handle_update(&tracked->source_texture_update, NULL);
	}
}

static void scene_output_source_update_cursors(struct scene_output_source *source) {
	if (source->base.num_started == 0) {
		struct tracked_cursor *tracked, *tmp;
		wl_list_for_each_safe(tracked, tmp, &source->cursors, link) {
			tracked_cursor_destroy(tracked);
		}
		session_cursor_destroy(source->cursor_source.tracked);
		return;
	}

	if (source->base.with_cursors) {
		scene_output_source_update_painted_cursors(source);
	}

	scene_output_source_update_session_cursor(source);
}

static void output_source_handle_ref_output_commit(struct wl_listener *listener, void *data) {
	struct scene_output_source *source = wl_container_of(listener, source, ref_output_commit);

	scene_output_source_update_cursors(source);
}

static void output_source_destroy(struct scene_output_source *source) {
	wl_list_remove(&source->ref_output_commit.link);
	wl_list_remove(&source->ref_output_destroy.link);
	struct tracked_cursor *tracked, *tmp;
	wl_list_for_each_safe(tracked, tmp, &source->cursors, link) {
		tracked_cursor_destroy(tracked);
	}
	wlr_ext_image_capture_source_v1_cursor_finish(&source->cursor_source.base);
	session_cursor_destroy(source->cursor_source.tracked);
	wlr_addon_finish(&source->addon);
	source_finish(&source->base);
	free(source);
}

static void output_source_handle_ref_output_destroy(struct wl_listener *listener, void *data) {
	struct scene_output_source *source = wl_container_of(listener, source, ref_output_destroy);
	output_source_destroy(source);
}

static void output_source_addon_destroy(struct wlr_addon *addon) {
	struct scene_output_source *source = wl_container_of(addon, source, addon);
	output_source_destroy(source);
}

static const struct wlr_addon_interface output_source_addon_impl = {
	.name = "wlr_ext_output_image_capture_source_v1_scene_output",
	.destroy = output_source_addon_destroy,
};

static void cursor_source_request_frame(struct wlr_ext_image_capture_source_v1 *base,
		bool schedule_frame) {
	struct scene_output_source *source = wl_container_of(base, source, cursor_source.base);
	if (schedule_frame) {
		wlr_output_update_needs_frame(source->ref_output->output);
		source->cursor_source.needs_frame = true;
	}
}

static void cursor_source_copy_frame(struct wlr_ext_image_capture_source_v1 *base,
		struct wlr_ext_image_copy_capture_frame_v1 *frame,
		struct wlr_ext_image_capture_source_v1_frame_event *base_event) {
	struct scene_output_source *source = wl_container_of(base, source, cursor_source.base);

	struct wlr_output_cursor *src_cursor = source->cursor_source.tracked->source;
	if (src_cursor == NULL || src_cursor->texture == NULL) {
		wlr_ext_image_copy_capture_frame_v1_fail(frame, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED);
		return;
	}

	if (!wlr_ext_image_copy_capture_frame_v1_copy_texture(frame, src_cursor->texture)) {
		return;
	}

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);

	wlr_ext_image_copy_capture_frame_v1_ready(frame, WL_OUTPUT_TRANSFORM_NORMAL, &now);
}

static const struct wlr_ext_image_capture_source_v1_interface cursor_source_impl = {
	.request_frame = cursor_source_request_frame,
	.copy_frame = cursor_source_copy_frame,
};

struct wlr_ext_image_capture_source_v1 *wlr_ext_image_capture_source_v1_create_with_scene_output(
		struct wlr_scene_output *reference_output) {
	struct scene_output_source *source;
	struct wlr_output *real_output = reference_output->output;
	struct wlr_addon *addon = wlr_addon_find(&real_output->addons, NULL,
		&output_source_addon_impl);
	if (addon != NULL) {
		source = wl_container_of(addon, source, addon);
		assert(source->ref_output == reference_output);
		return &source->base.base;
	}

	source = calloc(1, sizeof(*source));
	if (source == NULL) {
		return NULL;
	}

	source_init(&source->base, WLR_SCENE_CAPTURE_SOURCE_OUTPUT, reference_output->scene,
		real_output->event_loop, real_output->allocator, real_output->renderer);
	wlr_addon_init(&source->addon, &real_output->addons, NULL, &output_source_addon_impl);

	source->ref_output = reference_output;
	wl_list_init(&source->cursors);
	wlr_ext_image_capture_source_v1_cursor_init(&source->cursor_source.base,
		&cursor_source_impl);

	// Retrieve renderer formats. Size will be updated later
	struct wlr_drm_format format = {0};
	if (!output_pick_format(&source->base.output, NULL, &format, DRM_FORMAT_ARGB8888)) {
		goto err_cursor_formats;
	}
	struct wlr_swapchain *dummy = wlr_swapchain_create(real_output->allocator,
		24, 24, &format);
	if (!dummy) {
		goto err_cursor_formats;
	}
	wlr_ext_image_capture_source_v1_set_constraints_from_swapchain(
		&source->cursor_source.base.base, dummy, source->base.output.renderer);
	wlr_swapchain_destroy(dummy);

	source->ref_output_commit.notify = output_source_handle_ref_output_commit;
	wl_signal_add(&real_output->events.commit, &source->ref_output_commit);
	source->ref_output_destroy.notify = output_source_handle_ref_output_destroy;
	wl_signal_add(&reference_output->events.destroy, &source->ref_output_destroy);

	return &source->base.base;

err_cursor_formats:
	wlr_ext_image_capture_source_v1_cursor_finish(&source->cursor_source.base);
	wl_list_remove(&source->addon.link);
	source_finish(&source->base);
	free(source);
	return NULL;
}

static void scene_source_get_extents(const struct scene_source *source,
		struct wlr_box *extents) {
	switch (source->type) {
	case WLR_SCENE_CAPTURE_SOURCE_NODE:;
		struct scene_node_source *node_source = wl_container_of(source, node_source, base);
		scene_node_get_extents(node_source->node, extents);
		break;
	case WLR_SCENE_CAPTURE_SOURCE_OUTPUT:;
		struct scene_output_source *output_source = wl_container_of(source, output_source, base);
		extents->x = output_source->ref_output->x;
		extents->y = output_source->ref_output->y;
		wlr_output_effective_resolution(output_source->ref_output->output,
			&extents->width, &extents->height);
		break;
	}
}

static float scene_source_get_scale(const struct scene_source *source) {
	float result = 1.0f;
	switch (source->type) {
	case WLR_SCENE_CAPTURE_SOURCE_NODE:
		break;
	case WLR_SCENE_CAPTURE_SOURCE_OUTPUT:;
		struct scene_output_source *output_source = wl_container_of(source, output_source, base);
		result = output_source->ref_output->output->scale;
		break;
	}
	return result;
}

static void scene_source_update_cursors(const struct scene_source *source) {
	switch (source->type) {
	case WLR_SCENE_CAPTURE_SOURCE_NODE:
		// no cursor on node sources yet
		break;
	case WLR_SCENE_CAPTURE_SOURCE_OUTPUT:;
		struct scene_output_source *output_source = wl_container_of(source, output_source, base);
		scene_output_source_update_cursors(output_source);
		break;
	}
}

static struct wlr_ext_image_capture_source_v1_cursor *scene_source_get_pointer_cursor(
		const struct scene_source *base) {
	struct wlr_ext_image_capture_source_v1_cursor *result = NULL;
	struct scene_source *source = wl_container_of(base, source, base);
	switch (source->type) {
	case WLR_SCENE_CAPTURE_SOURCE_NODE:
		// no cursor on node sources yet
		break;
	case WLR_SCENE_CAPTURE_SOURCE_OUTPUT:;
		struct scene_output_source *output_source = wl_container_of(source, output_source, base);
		result = &output_source->cursor_source.base;
		break;
	}
	return result;
}
