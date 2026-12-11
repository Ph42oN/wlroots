#ifndef TYPES_WLR_EXT_IMAGE_COPY_CAPTURE_V1_H
#define TYPES_WLR_EXT_IMAGE_COPY_CAPTURE_V1_H

#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/util/box.h>

struct ext_image_copy_capture_frame_v1_overlay {
	struct wlr_buffer *buffer;
	struct wlr_box src_box;
	int dst_x, dst_y;
};

struct ext_image_copy_capture_frame_v1_overlay_cache {
	pixman_image_t *image;
};
void ext_image_copy_capture_frame_v1_clear_overlay_cache(
	struct ext_image_copy_capture_frame_v1_overlay_cache *overlay_cache);
/**
 * If overlay is NULL, the overlay is ignored.
 *
 * overlay_cache is for optimization purposes, and caches the overlay's
 * pixels for shm client buffers. A cleared or zero-initialized cache will be
 * filled the first time it's passed, and reused on subsequent calls. The caller
 * is responsible for calling
 * ext_image_copy_capture_frame_v1_clear_overlay_cache() whenever the
 * overlay buffer or its contents change.
 *
 * If overlay_cache is NULL, the overlay is read back on every copy to shm
 * client buffers, which with dmabuf renderers is an extra synchronous readback.
 */
bool ext_image_copy_capture_frame_v1_copy_buffer_with_overlay(struct wlr_ext_image_copy_capture_frame_v1 *frame,
	struct wlr_buffer *src, struct wlr_renderer *renderer,
	const struct ext_image_copy_capture_frame_v1_overlay *overlay,
	struct ext_image_copy_capture_frame_v1_overlay_cache *overlay_cache);

#endif
