#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <wlr/backend/headless.h>
#include <wlr/types/wlr_ext_transient_output_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/util/log.h>
#include "ext-transient-output-v1-protocol.h"

#define MANAGER_VERSION 1

static const struct ext_transient_output_manager_v1_interface manager_impl;
static const struct ext_transient_output_v1_interface transient_output_impl;

static struct wlr_ext_transient_output_manager_v1 *manager_from_resource(
		struct wl_resource *resource) {
	assert(wl_resource_instance_of(resource,
		&ext_transient_output_manager_v1_interface, &manager_impl));
	return wl_resource_get_user_data(resource);
}

// Returns NULL if the resource is inert
static struct wlr_ext_transient_output_v1 *transient_output_from_resource(
		struct wl_resource *resource) {
	assert(wl_resource_instance_of(resource,
		&ext_transient_output_v1_interface, &transient_output_impl));
	return wl_resource_get_user_data(resource);
}

static void transient_output_handle_commit(struct wl_client *client,
		struct wl_resource *resource) {
	struct wlr_ext_transient_output_v1 *output = transient_output_from_resource(resource);
	if (!output) {
		return;
	}

	output->current.fields = output->pending.fields;
	if (output->pending.fields & WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_APP_ID) {
		free(output->current.app_id);
		output->current.app_id = output->pending.app_id;
		output->pending.app_id = NULL;
	}
	if (output->pending.fields & WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_SINK_TAG) {
		free(output->current.sink_tag);
		output->current.sink_tag = output->pending.sink_tag;
		output->pending.sink_tag = NULL;
	}
	if (output->pending.fields & WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_DESCRIPTION) {
		free(output->current.description);
		output->current.description = output->pending.description;
		output->pending.description = NULL;
	}
	if (output->pending.fields & WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_BUFFER_SIZE) {
		output->current.buffer_size = output->pending.buffer_size;
	}
	if (output->pending.fields & WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_SCALE) {
		output->current.scale = output->pending.scale;
	}

	output->pending.fields = 0;
	output->initialized = true;

	wl_signal_emit_mutable(&output->events.commit, NULL);
}

static void transient_output_handle_set_app_id(struct wl_client *client,
		struct wl_resource *resource, const char *app_id) {
	struct wlr_ext_transient_output_v1 *output = transient_output_from_resource(resource);
	if (!output) {
		return;
	}

	char *app_id_dup = strdup(app_id);
	if (app_id_dup == NULL) {
		wl_resource_post_no_memory(resource);
		return;
	}

	output->pending.fields |= WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_APP_ID;
	free(output->pending.app_id);
	output->pending.app_id = app_id_dup;
}

static void transient_output_handle_set_sink_tag(struct wl_client *client,
		struct wl_resource *resource, const char *sink_tag) {
	struct wlr_ext_transient_output_v1 *output = transient_output_from_resource(resource);
	if (!output) {
		return;
	}

	char *sink_tag_dup = strdup(sink_tag);
	if (sink_tag_dup == NULL) {
		wl_resource_post_no_memory(resource);
		return;
	}

	output->pending.fields |= WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_SINK_TAG;
	free(output->pending.sink_tag);
	output->pending.sink_tag = sink_tag_dup;
}

static void transient_output_handle_set_description(struct wl_client *client,
		struct wl_resource *resource, const char *description) {
	struct wlr_ext_transient_output_v1 *output = transient_output_from_resource(resource);
	if (!output) {
		return;
	}

	char *description_dup = strdup(description);
	if (description_dup == NULL) {
		wl_resource_post_no_memory(resource);
		return;
	}

	output->pending.fields |= WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_DESCRIPTION;
	free(output->pending.description);
	output->pending.description = description_dup;
}

static void transient_output_handle_set_buffer_size(struct wl_client *client,
		struct wl_resource *resource, int32_t width, int32_t height) {
	struct wlr_ext_transient_output_v1 *output = transient_output_from_resource(resource);
	if (!output) {
		return;
	}

	if (width <= 0 || height <= 0) {
		wl_resource_post_error(resource, EXT_TRANSIENT_OUTPUT_V1_ERROR_INVALID_SIZE,
			"invalid size");
		return;
	}

	output->pending.fields |= WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_BUFFER_SIZE;
	output->pending.buffer_size.width = width;
	output->pending.buffer_size.height = height;
}

static void transient_output_set_scale120(struct wl_client *client,
		struct wl_resource *resource, uint32_t scale120) {
	struct wlr_ext_transient_output_v1 *output = transient_output_from_resource(resource);
	if (!output) {
		return;
	}

	if (scale120 == 0) {
		wl_resource_post_error(resource, EXT_TRANSIENT_OUTPUT_V1_ERROR_INVALID_SCALE,
			"invalid scale");
		return;
	}

	output->pending.fields |= WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_SCALE;
	output->pending.scale = (double)scale120 / 120;
}

static void transient_output_handle_destroy(struct wl_client *client,
		struct wl_resource *resource) {
	wl_resource_destroy(resource);
}

static const struct ext_transient_output_v1_interface transient_output_impl = {
	.destroy = transient_output_handle_destroy,
	.commit = transient_output_handle_commit,
	.set_app_id = transient_output_handle_set_app_id,
	.set_sink_tag = transient_output_handle_set_sink_tag,
	.set_description = transient_output_handle_set_description,
	.set_buffer_size = transient_output_handle_set_buffer_size,
	.set_scale120 = transient_output_set_scale120,
};

static void transient_output_state_finish(struct wlr_ext_transient_output_v1_state *state) {
	free(state->app_id);
	free(state->sink_tag);
	free(state->description);
}

static void transient_output_destroy(struct wlr_ext_transient_output_v1 *output) {
	wl_signal_emit_mutable(&output->events.destroy, NULL);

	assert(wl_list_empty(&output->events.destroy.listener_list));
	assert(wl_list_empty(&output->events.commit.listener_list));

	wl_resource_set_user_data(output->resource, NULL); // make inert
	wl_list_remove(&output->output_destroy.link);
	transient_output_state_finish(&output->pending);
	transient_output_state_finish(&output->current);
	free(output);
}

static void transient_output_handle_resource_destroy(struct wl_resource *resource) {
	struct wlr_ext_transient_output_v1 *output = transient_output_from_resource(resource);
	if (!output) {
		return;
	}
	if (output->output) {
		wlr_output_destroy(output->output);
	} else {
		transient_output_destroy(output);
	}
}

static void manager_handle_create(struct wl_client *client,
		struct wl_resource *manager_resource, uint32_t new_id) {
	struct wlr_ext_transient_output_manager_v1 *manager =
		manager_from_resource(manager_resource);

	struct wlr_ext_transient_output_v1 *output = calloc(1, sizeof(*output));
	if (!output) {
		wl_client_post_no_memory(client);
		return;
	}

	int version = wl_resource_get_version(manager_resource);
	output->resource = wl_resource_create(client,
		&ext_transient_output_v1_interface, version, new_id);
	if (!output->resource) {
		free(output);
		wl_client_post_no_memory(client);
		return;
	}
	wl_resource_set_implementation(output->resource, &transient_output_impl,
		output, transient_output_handle_resource_destroy);

	wl_signal_init(&output->events.destroy);
	wl_signal_init(&output->events.commit);

	wl_list_init(&output->output_destroy.link);
	wl_signal_emit_mutable(&manager->events.new_output, output);
}

static void manager_handle_destroy(struct wl_client *client, struct wl_resource *manager_resource) {
	wl_resource_destroy(manager_resource);
}

static const struct ext_transient_output_manager_v1_interface manager_impl = {
	.destroy = manager_handle_destroy,
	.create = manager_handle_create,
};

static void manager_bind(struct wl_client *client, void *data,
		uint32_t version, uint32_t id) {
	struct wlr_ext_transient_output_manager_v1 *manager = data;

	struct wl_resource *resource = wl_resource_create(client,
		&ext_transient_output_manager_v1_interface, version, id);
	if (!resource) {
		wl_client_post_no_memory(client);
		return;
	}

	wl_resource_set_implementation(resource, &manager_impl, manager, NULL);
}

static void handle_display_destroy(struct wl_listener *listener, void *data) {
	struct wlr_ext_transient_output_manager_v1 *manager =
		wl_container_of(listener, manager, display_destroy);
	wl_signal_emit_mutable(&manager->events.destroy, NULL);

	assert(wl_list_empty(&manager->events.destroy.listener_list));
	assert(wl_list_empty(&manager->events.new_output.listener_list));

	wl_list_remove(&manager->display_destroy.link);
	wl_global_destroy(manager->global);
	free(manager);
}

struct wlr_ext_transient_output_manager_v1 *wlr_ext_transient_output_manager_v1_create(
		struct wl_display *display, uint32_t version) {
	assert(version <= MANAGER_VERSION);

	struct wlr_ext_transient_output_manager_v1 *manager = calloc(1, sizeof(*manager));
	if (!manager) {
		return NULL;
	}

	manager->global = wl_global_create(display,
		&ext_transient_output_manager_v1_interface, version, manager, manager_bind);
	if (!manager->global) {
		free(manager);
		return NULL;
	}

	manager->display_destroy.notify = handle_display_destroy;
	wl_display_add_destroy_listener(display, &manager->display_destroy);

	wl_signal_init(&manager->events.destroy);
	wl_signal_init(&manager->events.new_output);

	return manager;
}

struct manager_headless {
	struct wlr_backend *backend;

	struct wl_listener destroy;
	struct wl_listener new_output;
};

static void manager_headless_handle_destroy(struct wl_listener *listener, void *data) {
	struct manager_headless *headless = wl_container_of(listener, headless, destroy);
	wl_list_remove(&headless->destroy.link);
	wl_list_remove(&headless->new_output.link);
	free(headless);
}

static void manager_headless_handle_new_output(struct wl_listener *listener, void *data) {
	struct manager_headless *headless = wl_container_of(listener, headless, new_output);
	struct wlr_ext_transient_output_v1 *output = data;
	wlr_ext_transient_output_v1_setup_headless(output, headless->backend);
}

struct wlr_ext_transient_output_manager_v1 *
wlr_ext_transient_output_manager_v1_create_with_headless_backend(
		struct wl_display *display, uint32_t version, struct wlr_backend *backend) {
	assert(wlr_backend_is_headless(backend));

	struct manager_headless *headless = calloc(1, sizeof(*headless));
	if (!headless) {
		return NULL;
	}

	struct wlr_ext_transient_output_manager_v1 *manager =
		wlr_ext_transient_output_manager_v1_create(display, version);
	if (!manager) {
		free(headless);
		return NULL;
	}

	headless->backend = backend;

	headless->destroy.notify = manager_headless_handle_destroy;
	wl_signal_add(&manager->events.destroy, &headless->destroy);

	headless->new_output.notify = manager_headless_handle_new_output;
	wl_signal_add(&manager->events.new_output, &headless->new_output);

	return manager;
}

static void transient_output_handle_output_destroy(struct wl_listener *listener,
		void *data) {
	struct wlr_ext_transient_output_v1 *output = wl_container_of(listener, output, output_destroy);
	transient_output_destroy(output);
}

void wlr_ext_transient_output_v1_accept(struct wlr_ext_transient_output_v1 *output,
		struct wlr_output *wlr_output) {
	assert(output->initialized);
	assert(output->output == NULL);
	assert(wlr_output->global != NULL);

	output->output = wlr_output;

	output->output_destroy.notify = transient_output_handle_output_destroy;
	wl_signal_add(&wlr_output->events.destroy, &output->output_destroy);

	struct wl_client *client = wl_resource_get_client(output->resource);
	uint32_t global_name = wl_global_get_name(wlr_output->global, client);
	ext_transient_output_v1_send_created(output->resource, global_name);
}

void wlr_ext_transient_output_v1_deny(struct wlr_ext_transient_output_v1 *output) {
	assert(output->output == NULL);

	ext_transient_output_v1_send_denied(output->resource);
	transient_output_destroy(output);
}

void wlr_ext_transient_output_v1_state_apply(
		const struct wlr_ext_transient_output_v1_state *transient_output_state,
		struct wlr_output_state *output_state) {
	if (transient_output_state->fields & WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_BUFFER_SIZE) {
		int32_t width = transient_output_state->buffer_size.width;
		int32_t height = transient_output_state->buffer_size.height;
		wlr_output_state_set_custom_mode(output_state, width, height, 0);
	}
	if (transient_output_state->fields & WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_SCALE) {
		wlr_output_state_set_scale(output_state, transient_output_state->scale);
	}
}

void wlr_ext_transient_output_v1_ack_commit(struct wlr_ext_transient_output_v1 *output) {
	ext_transient_output_v1_send_ack_commit(output->resource);
}

void wlr_ext_transient_output_v1_nack_commit(struct wlr_ext_transient_output_v1 *output) {
	ext_transient_output_v1_send_nack_commit(output->resource);
}

struct transient_output_headless {
	struct wlr_backend *backend;
	struct wlr_ext_transient_output_v1 *output;

	struct wl_listener commit;
	struct wl_listener destroy;
};

static void transient_output_headless_handle_destroy(struct wl_listener *listener,
		void *data) {
	struct transient_output_headless *headless = wl_container_of(listener, headless, destroy);
	wl_list_remove(&headless->destroy.link);
	wl_list_remove(&headless->commit.link);
	free(headless);
}

static int transient_output_headless_format_description(
		const struct wlr_ext_transient_output_v1_state *state,
		char *buf, size_t size) {
	return snprintf(buf, size, "Virtual output%s%s%s%s",
		state->app_id ? " for " : "",
		state->app_id ? state->app_id : "",
		state->description ? ": " : "",
		state->description ? state->description : "");
}

static void transient_output_headless_update_description(
		struct transient_output_headless *headless,
		struct wlr_output *wlr_output) {
	const struct wlr_ext_transient_output_v1_state *state = &headless->output->current;

	int n = transient_output_headless_format_description(state, NULL, 0);
	assert(n > 0);
	char *desc = malloc(n);
	if (desc == NULL) {
		wl_resource_post_no_memory(headless->output->resource);
		return;
	}
	transient_output_headless_format_description(state, desc, n);

	wlr_output_set_description(wlr_output, desc);
	free(desc);
}

static bool transient_output_headless_apply(
		struct transient_output_headless *headless,
		struct wlr_output *wlr_output) {
	const struct wlr_ext_transient_output_v1_state *transient_output_state = &headless->output->current;

	struct wlr_output_state output_state;
	wlr_output_state_init(&output_state);
	wlr_ext_transient_output_v1_state_apply(transient_output_state, &output_state);
	bool ok = wlr_output_commit_state(wlr_output, &output_state);
	wlr_output_state_finish(&output_state);
	if (!ok) {
		wlr_log(WLR_DEBUG, "Failed to apply transient output commit");
		return false;
	}

	if (transient_output_state->fields & (WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_APP_ID |
			WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_DESCRIPTION)) {
		transient_output_headless_update_description(headless, wlr_output);
	}

	return true;
}

static void transient_output_headless_handle_commit(struct wl_listener *listener,
		void *data) {
	struct transient_output_headless *headless = wl_container_of(listener, headless, commit);

	struct wlr_output *wlr_output = headless->output->output;
	if (wlr_output == NULL) {
		int32_t width = headless->output->current.buffer_size.width;
		int32_t height = headless->output->current.buffer_size.height;
		if (width == 0 && height == 0) {
			width = 1280;
			height = 720;
		}

		wlr_output = wlr_headless_add_output(headless->backend, width, height);
		if (!wlr_output) {
			wl_resource_post_no_memory(headless->output->resource);
			return;
		}
	}

	if (!transient_output_headless_apply(headless, wlr_output)) {
		wlr_ext_transient_output_v1_nack_commit(headless->output);
		return;
	}

	if (headless->output->output == NULL) {
		wlr_ext_transient_output_v1_accept(headless->output, wlr_output);
	}

	wlr_ext_transient_output_v1_ack_commit(headless->output);
}

bool wlr_ext_transient_output_v1_setup_headless(struct wlr_ext_transient_output_v1 *output,
		struct wlr_backend *backend) {
	assert(wlr_backend_is_headless(backend));

	struct transient_output_headless *headless = calloc(1, sizeof(*headless));
	if (!headless) {
		return false;
	}

	headless->output = output;
	headless->backend = backend;

	headless->destroy.notify = transient_output_headless_handle_destroy;
	wl_signal_add(&output->events.destroy, &headless->destroy);

	headless->commit.notify = transient_output_headless_handle_commit;
	wl_signal_add(&output->events.commit, &headless->commit);

	return true;
}
