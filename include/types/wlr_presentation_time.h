#ifndef TYPES_WLR_PRESENTATION_TIME_H
#define TYPES_WLR_PRESENTATION_TIME_H

#include <stdbool.h>
struct wlr_presentation_feedback;
struct wlr_output;

void presentation_feedback_set_output(struct wlr_presentation_feedback *feedback,
	struct wlr_output *output, bool zero_copy);

#endif
