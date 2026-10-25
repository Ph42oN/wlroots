#include <assert.h>
#include <drm_fourcc.h>
#include <stdio.h>
#include <stdlib.h>
#include <wlr/backend/headless.h>
#include <wlr/render/allocator.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/util/log.h>
#include "util/matrix.h"

struct test_ctx {
	struct wl_event_loop *ev;
	struct wlr_backend *backend;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
};

static void test_ctx_init(struct test_ctx *ctx) {
	ctx->ev = wl_event_loop_create();
	assert(ctx->ev);

	wlr_log_init(WLR_ERROR, NULL);

	ctx->backend = wlr_headless_backend_create(ctx->ev);
	assert(ctx->backend);

	ctx->renderer = wlr_renderer_autocreate(ctx->backend);
	assert(ctx->renderer);

	ctx->allocator = wlr_allocator_autocreate(ctx->backend, ctx->renderer);
	assert(ctx->allocator);
}

static void test_ctx_finish(struct test_ctx *ctx) {
	wlr_allocator_destroy(ctx->allocator);
	wlr_renderer_destroy(ctx->renderer);
	wlr_backend_destroy(ctx->backend);
	wl_event_loop_destroy(ctx->ev);
}

static int difference_10bit(uint32_t texel_a, uint32_t texel_b) {
	int r_a = (texel_a >> 20) & 0x3FF;
	int g_a = (texel_a >> 10) & 0x3FF;
	int b_a = texel_a & 0x3FF;
	int r_b = (texel_b >> 20) & 0x3FF;
	int g_b = (texel_b >> 10) & 0x3FF;
	int b_b = texel_b & 0x3FF;
	return abs(r_a - r_b) + abs(g_a - g_b) + abs(b_a - b_b);
}

static size_t find_10bit_max_difference(const uint32_t *image_a,
		const uint32_t *image_b, size_t size)
{
	int max = 0;
	size_t index_max = 0;
	for (size_t i = 0; i < size; i++) {
		int diff = difference_10bit(image_a[i], image_b[i]);
		if (diff > max) {
			max = diff;
			index_max = i;
		}
	}
	return index_max;
}

static void print_10bit_pixel(uint32_t pixel) {
	int a = pixel >> 30;
	int r = (pixel >> 20) & 0x3FF;
	int g = (pixel >> 10) & 0x3FF;
	int b = pixel & 0x3FF;
	fprintf(stderr, "A:%d R:%d G:%d B:%d\n", a, r, g, b);
}

/**
 * Measure distortion at 10 bit in color-managed mode
 */
static void test_10bit_roundtrip(struct test_ctx *ctx) {
	/* prepare buffers */
	const struct wlr_drm_format_set *formats =
		wlr_renderer_get_texture_formats(ctx->renderer,
			ctx->allocator->buffer_caps);
	struct wlr_buffer *buffer = wlr_allocator_create_buffer(ctx->allocator,
		1024, 1, wlr_drm_format_set_get(formats, DRM_FORMAT_ARGB2101010));
	assert(buffer);

	uint32_t *reference_data = calloc(1024, sizeof(reference_data[0]));
	assert(reference_data);
	for (size_t i = 0; i < 1024; i++) {
		uint32_t a = 3;
		uint32_t r = i;
		uint32_t g = 512;
		uint32_t b = 0;
		reference_data[i] = a << 30 | r << 20 | g << 10 | b;
	}

	struct wlr_texture *texture = wlr_texture_from_pixels(ctx->renderer,
		DRM_FORMAT_ARGB2101010, 1024, 1024, 1, reference_data);
	assert(texture);

	/* Simulate HDR color transforms */
	assert(ctx->renderer->features.input_color_transform
		&& ctx->renderer->features.output_color_transform);
	// PQ -> sRGB
	float luminance_multiplier = 10000.0 / 203.0;
	struct wlr_color_primaries primaries_srgb;
	wlr_color_primaries_from_named(&primaries_srgb, WLR_COLOR_NAMED_PRIMARIES_SRGB);
	struct wlr_color_primaries primaries_bt2020;
	wlr_color_primaries_from_named(&primaries_bt2020, WLR_COLOR_NAMED_PRIMARIES_BT2020);
	float matrix[9];
	wlr_color_primaries_transform_absolute_colorimetric(&primaries_srgb,
		&primaries_bt2020, matrix);
	for (int i = 0; i < 9; ++i) {
		matrix[i] /= luminance_multiplier;
	}
	struct wlr_color_transform *transforms[] = {
		wlr_color_transform_init_matrix(matrix),
		wlr_color_transform_init_linear_to_inverse_eotf(
			WLR_COLOR_TRANSFER_FUNCTION_ST2084_PQ)
	};
	const size_t transforms_len = sizeof(transforms) / sizeof(transforms[0]);
	struct wlr_color_transform *color_transform =
		wlr_color_transform_init_pipeline(transforms, transforms_len);
	assert(color_transform);
	wlr_color_transform_unref(transforms[0]);
	wlr_color_transform_unref(transforms[1]);

	/* texture copy */
	struct wlr_render_pass *pass = wlr_renderer_begin_buffer_pass(
			ctx->renderer, buffer, &(struct wlr_buffer_pass_options){
		.color_transform = color_transform,
	});
	assert(pass);

	struct wlr_box box = (struct wlr_box){
		.x = 0, .y = 0,
		.width = 1024,
		.height = 1,
	};
	wlr_render_pass_add_rect(pass, &(struct wlr_render_rect_options){
		.box = box,
		.color = { .r = 0, .g = 0, .b = 0, .a = 0 },
	});
	wlr_render_pass_add_texture(pass, &(struct wlr_render_texture_options){
		.texture = texture,
		.transfer_function = WLR_COLOR_TRANSFER_FUNCTION_ST2084_PQ,
		.primaries = &primaries_bt2020,
		.luminance_multiplier = &luminance_multiplier,
		.dst_box = box,
	});

	bool ok = wlr_render_pass_submit(pass);
	assert(ok);

	/* compare to reference */
	struct wlr_texture *result =  wlr_texture_from_buffer(ctx->renderer, buffer);
	assert(result);
	uint32_t *result_data = calloc(1024, sizeof(result_data[0]));
	assert(result_data);
	ok = wlr_texture_read_pixels(result, &(struct wlr_texture_read_pixels_options){
		.stride = 1024,
		.data = result_data,
		.format = DRM_FORMAT_ARGB2101010,
	});
	assert(ok);

	int i_max_diff = find_10bit_max_difference(reference_data, result_data, 1024);
	int max_diff = difference_10bit(reference_data[i_max_diff],result_data[i_max_diff]);
	if (max_diff > 0)
	{
		print_10bit_pixel(reference_data[i_max_diff]);
		print_10bit_pixel(result_data[i_max_diff]);
	}
	assert(max_diff == 0);

	free(result_data);
	wlr_texture_destroy(result);
	wlr_color_transform_unref(color_transform);
	wlr_texture_destroy(texture);
	free(reference_data);
	wlr_buffer_drop(buffer);
}

int main(int argc, char *argv[]) {
#ifdef NDEBUG
	fprintf(stderr, "NDEBUG must be disabled for tests\n");
	return 1;
#endif
	struct test_ctx ctx = {0};
	test_ctx_init(&ctx);

	test_10bit_roundtrip(&ctx);

	test_ctx_finish(&ctx);
	return 0;
}
