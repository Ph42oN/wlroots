#ifndef UTIL_EVENT_LOOP_H
#define UTIL_EVENT_LOOP_H

#include <stdint.h>
#include <wayland-server-core.h>

/**
 * Get the current dispatch sequence number for the event loop.
 *
 * The sequence number advances on each round of event source checks. Returns
 * zero on failure.
 */
uint64_t event_loop_get_dispatch_seq(struct wl_event_loop *loop);

#endif
