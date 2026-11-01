#ifndef TYPES_WLR_EXT_IMAGE_COPY_CAPTURE_V1_H
#define TYPES_WLR_EXT_IMAGE_COPY_CAPTURE_V1_H

#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/util/box.h>

struct ext_image_copy_capture_frame_v1_overlay {
	struct wlr_buffer *buffer;
	struct wlr_box src_box;
	int dst_x, dst_y;
};

/**
 * If overlay is NULL, the overlay is ignored.
 */
bool ext_image_copy_capture_frame_v1_copy_buffer_with_overlay(struct wlr_ext_image_copy_capture_frame_v1 *frame,
	struct wlr_buffer *src, struct wlr_renderer *renderer,
	const struct ext_image_copy_capture_frame_v1_overlay *overlay);

#endif
