/*
 * This an unstable interface of wlroots. No guarantees are made regarding the
 * future consistency of this API.
 */
#ifndef WLR_USE_UNSTABLE
#error "Add -DWLR_USE_UNSTABLE to enable unstable wlroots features"
#endif

#ifndef WLR_TYPES_WLR_TRANSIENT_OUTPUT_V1_H
#define WLR_TYPES_WLR_TRANSIENT_OUTPUT_V1_H

#include <wayland-server-core.h>

struct wlr_backend;
struct wlr_output;

enum wlr_ext_transient_output_v1_state_field {
	WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_APP_ID = 1 << 0,
	WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_SINK_TAG = 1 << 1,
	WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_DESCRIPTION = 1 << 2,
	WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_BUFFER_SIZE = 1 << 3,
	WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_SCALE = 1 << 4,
};

struct wlr_ext_transient_output_v1_state {
	uint32_t fields; // bitmask of enum wlr_ext_transient_output_v1_state_field
	char *app_id; // for WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_APP_ID
	char *sink_tag; // for WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_SINK_TAG
	char *description; // for WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_DESCRIPTION
	struct {
		int32_t width, height;
	} buffer_size; // for WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_BUFFER_SIZE
	double scale; // for WLR_EXT_TRANSIENT_OUTPUT_V1_STATE_SCALE120
};

/**
 * A transient output controlled by a client.
 *
 * The transient output is initially unconfigured. The compositor should wait
 * for an initial commit, then call either wlr_ext_transient_output_v1_accept()
 * or wlr_ext_transient_output_v1_deny().
 */
struct wlr_ext_transient_output_v1 {
	struct wl_resource *resource;
	struct wlr_output *output; // may be NULL
	struct wlr_ext_transient_output_v1_state pending, current;
	bool initialized;

	struct {
		struct wl_signal destroy;
		struct wl_signal commit;
	} events;

	struct {
		struct wl_listener output_destroy;
	} WLR_PRIVATE;
};

/**
 * Manager for transient outputs.
 *
 * Compositors should listen for the new_output event. They can either handle
 * events on transient outputs manually, or invoke a helper such as
 * wlr_ext_transient_output_v1_setup_headless().
 */
struct wlr_ext_transient_output_manager_v1 {
	struct wl_global *global;

	struct {
		struct wl_signal destroy;
		struct wl_signal new_output; // struct wlr_ext_transient_output_v1
	} events;

	struct {
		struct wl_listener display_destroy;
	} WLR_PRIVATE;
};

/**
 * Create a new transient output manager.
 */
struct wlr_ext_transient_output_manager_v1 *wlr_ext_transient_output_manager_v1_create(
	struct wl_display *display, uint32_t version);

/**
 * Create a new transient output manager which automatically accepts new output
 * requests via a headless backend. The compositor doesn't need to listen to
 * the new_output event.
 *
 * The compositor must advertise new outputs as Wayland globals.
 */
struct wlr_ext_transient_output_manager_v1 *
wlr_ext_transient_output_manager_v1_create_with_headless_backend(
	struct wl_display *display, uint32_t version, struct wlr_backend *backend);

/**
 * Accept a request to create a transient output.
 *
 * The compositor must create an output before-hand, then pass it to this
 * function. The output must be advertised as a Wayland global.
 *
 * The client must have sent an initial commit before this function is called.
 */
void wlr_ext_transient_output_v1_accept(struct wlr_ext_transient_output_v1 *output,
	struct wlr_output *wlr_output);

/**
 * Deny a request to create a transient output.
 *
 * wlr_ext_transient_output_v1_accept() must not have been called.
 *
 * This function destroys the output.
 */
void wlr_ext_transient_output_v1_deny(struct wlr_ext_transient_output_v1 *output);

/**
 * Apply the transient output state on the supplied struct wlr_output_state.
 *
 * Compositors can then pass the resulting struct wlr_output_state to
 * wlr_output_commit_state() or wlr_output_test_state().
 */
void wlr_ext_transient_output_v1_state_apply(
	const struct wlr_ext_transient_output_v1_state *transient_output_state,
	struct wlr_output_state *output_state);

/**
 * Notify that a commit has been accepted.
 *
 * This function must be called after the commit has been fully processed.
 */
void wlr_ext_transient_output_v1_ack_commit(struct wlr_ext_transient_output_v1 *output);

/**
 * Notify that a commit has been rejected.
 *
 * The transient output must be left untouched.
 */
void wlr_ext_transient_output_v1_nack_commit(struct wlr_ext_transient_output_v1 *output);

/**
 * Set up a transient output with a headless backend.
 *
 * This function can be called in a new_output event handler. The helper will
 * take care of listening to commits and creating the new output.
 *
 * The compositor must advertise new outputs as Wayland globals.
 */
bool wlr_ext_transient_output_v1_setup_headless(struct wlr_ext_transient_output_v1 *output,
	struct wlr_backend *backend);

#endif
