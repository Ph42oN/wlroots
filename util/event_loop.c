#include <stdlib.h>
#include "util/event_loop.h"

struct event_loop_dispatch {
	uint64_t seq;
	struct wl_event_source *source;
	struct wl_listener destroy;
};

static int handle_check(void *data) {
	struct event_loop_dispatch *dispatch = data;
	if (dispatch->seq == UINT64_MAX) {
		dispatch->seq = 1;
	} else {
		dispatch->seq++;
	}
	return 0;
}

static void handle_destroy(struct wl_listener *listener, void *data) {
	struct event_loop_dispatch *dispatch =
		wl_container_of(listener, dispatch, destroy);
	wl_list_remove(&dispatch->destroy.link);
	wl_event_source_remove(dispatch->source);
	free(dispatch);
}

uint64_t event_loop_get_dispatch_seq(struct wl_event_loop *loop) {
	struct wl_listener *listener =
		wl_event_loop_get_destroy_listener(loop, handle_destroy);
	if (listener != NULL) {
		struct event_loop_dispatch *dispatch =
			wl_container_of(listener, dispatch, destroy);
		return dispatch->seq;
	}

	struct event_loop_dispatch *dispatch = calloc(1, sizeof(*dispatch));
	if (dispatch == NULL) {
		return 0;
	}

	dispatch->source = wl_event_loop_add_timer(loop, handle_check, dispatch);
	if (dispatch->source == NULL) {
		free(dispatch);
		return 0;
	}

	wl_event_source_check(dispatch->source);
	dispatch->seq = 1;
	dispatch->destroy.notify = handle_destroy;
	wl_event_loop_add_destroy_listener(loop, &dispatch->destroy);
	return dispatch->seq;
}
