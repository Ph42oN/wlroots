#include <assert.h>
#include <drm_fourcc.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/backend/headless.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/allocator.h>
#include <wlr/render/pixman.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_xcursor_manager.h>

#define SIZE 16
#define MARKER 0x123456

static int failures = 0;

static void fail(const char *msg, uint32_t got, uint32_t expected) {
	fprintf(stderr, "FAIL: %s: %06x, expected %06x\n", msg, got, expected);
	failures++;
}

static void write_u32(FILE *f, uint32_t v) {
	uint8_t bytes[4] = { v, v >> 8, v >> 16, v >> 24 };
	fwrite(bytes, sizeof(bytes), 1, f);
}

// Writes an XCursor file with one SIZE x SIZE image of a single colour.
static void write_xcursor(const char *dir, const char *name, uint32_t rgb) {
	char path[1024];
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	FILE *f = fopen(path, "wb");
	assert(f != NULL);
	write_u32(f, 0x72756358); // magic
	write_u32(f, 16); // header length
	write_u32(f, 0x10000); // version
	write_u32(f, 1); // table of contents entries
	write_u32(f, 0xfffd0002); // image
	write_u32(f, SIZE); // nominal size
	write_u32(f, 16 + 12); // position
	write_u32(f, 36); // image header length
	write_u32(f, 0xfffd0002);
	write_u32(f, SIZE);
	write_u32(f, 1); // image version
	write_u32(f, SIZE); // width
	write_u32(f, SIZE); // height
	write_u32(f, 0); // hotspot x
	write_u32(f, 0); // hotspot y
	write_u32(f, 0); // delay
	for (int i = 0; i < SIZE * SIZE; i++) {
		write_u32(f, 0xff000000 | rgb);
	}
	fclose(f);
}

static uint32_t buffer_pixel(struct wlr_buffer *buffer) {
	void *data;
	uint32_t format;
	size_t stride;
	assert(wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ,
		&data, &format, &stride));
	uint32_t pixel = *(uint32_t *)data & 0x00ffffff;
	wlr_buffer_end_data_ptr_access(buffer);
	return pixel;
}

static uint32_t front_pixel(struct wlr_output *output) {
	assert(output->cursor_front_buffer != NULL);
	return buffer_pixel(output->cursor_front_buffer);
}

// Overwrites the shown cursor image behind the renderer's back: it stays
// visible only for as long as nothing renders into this buffer again.
static void mark_front(struct wlr_output *output) {
	struct wlr_buffer *buffer = output->cursor_front_buffer;
	void *data;
	uint32_t format;
	size_t stride;
	assert(wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_WRITE,
		&data, &format, &stride));
	*(uint32_t *)data = 0xff000000 | MARKER;
	wlr_buffer_end_data_ptr_access(buffer);
}

struct test_buffer {
	struct wlr_buffer base;
	uint32_t data[SIZE * SIZE];
};

static void test_buffer_destroy(struct wlr_buffer *wlr_buffer) {
	struct test_buffer *buffer = wl_container_of(wlr_buffer, buffer, base);
	free(buffer);
}

static bool test_buffer_begin_data_ptr_access(struct wlr_buffer *wlr_buffer,
		uint32_t flags, void **data, uint32_t *format, size_t *stride) {
	struct test_buffer *buffer = wl_container_of(wlr_buffer, buffer, base);
	*data = buffer->data;
	*format = DRM_FORMAT_ARGB8888;
	*stride = SIZE * 4;
	return true;
}

static void test_buffer_end_data_ptr_access(struct wlr_buffer *wlr_buffer) {
}

static const struct wlr_buffer_impl test_buffer_impl = {
	.destroy = test_buffer_destroy,
	.begin_data_ptr_access = test_buffer_begin_data_ptr_access,
	.end_data_ptr_access = test_buffer_end_data_ptr_access,
};

static void fill(struct test_buffer *buffer, uint32_t rgb) {
	for (int i = 0; i < SIZE * SIZE; i++) {
		buffer->data[i] = 0xff000000 | rgb;
	}
}

static void commit_output(struct wlr_output *output, float scale,
		enum wl_output_transform transform) {
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_scale(&state, scale);
	wlr_output_state_set_transform(&state, transform);
	assert(wlr_output_commit_state(output, &state));
	wlr_output_state_finish(&state);
}

static const struct {
	const char *name;
	uint32_t rgb;
} shapes[] = {
	{ "a", 0xff0000 }, { "b", 0x0000ff }, { "c", 0x00ff00 }, { "d", 0x00ffff },
	{ "e", 0xff00ff }, { "f", 0xffff00 }, { "g", 0x800000 }, { "h", 0x008000 },
	{ "i", 0x000080 }, { "j", 0x808000 }, { "k", 0x800080 }, { "l", 0x008080 },
};
#define SHAPES (sizeof(shapes) / sizeof(shapes[0]))

int main(void) {
	char dir[] = "/tmp/wlr-test-cursor-cache-XXXXXX";
	assert(mkdtemp(dir) != NULL);
	char theme[128], cursors[256];
	snprintf(theme, sizeof(theme), "%s/test", dir);
	snprintf(cursors, sizeof(cursors), "%s/cursors", theme);
	assert(mkdir(theme, 0700) == 0 && mkdir(cursors, 0700) == 0);
	for (size_t i = 0; i < SHAPES; i++) {
		write_xcursor(cursors, shapes[i].name, shapes[i].rgb);
	}
	setenv("XCURSOR_PATH", dir, 1);

	struct wl_display *display = wl_display_create();
	struct wl_event_loop *loop = wl_display_get_event_loop(display);
	struct wlr_backend *backend = wlr_headless_backend_create(loop);
	struct wlr_renderer *renderer = wlr_pixman_renderer_create();
	assert(backend && renderer);
	struct wlr_allocator *allocator = wlr_allocator_autocreate(backend, renderer);
	assert(allocator);
	struct wlr_output *output = wlr_headless_add_output(backend, 64, 64);
	assert(output && wlr_output_init_render(output, allocator, renderer));
	assert(wlr_backend_start(backend));
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);
	assert(wlr_output_commit_state(output, &state));
	wlr_output_state_finish(&state);

	struct wlr_output_layout *layout = wlr_output_layout_create(display);
	struct wlr_cursor *cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(cursor, layout);
	wlr_output_layout_add_auto(layout, output);
	wlr_cursor_warp(cursor, NULL, 10, 10);
	struct wlr_xcursor_manager *manager = wlr_xcursor_manager_create("test", SIZE);
	assert(manager && wlr_xcursor_manager_load(manager, 1));

	wlr_cursor_set_xcursor(cursor, manager, "a");
	assert(output->hardware_cursor != NULL);
	if (front_pixel(output) != 0xff0000) {
		fail("first shape", front_pixel(output), 0xff0000);
	}

	// Switching between two shapes, as a client does with cursor-shape-v1:
	// from the second round on, each shape is shown from the cache, without
	// rendering. A marker written into each shown buffer would be overwritten
	// by any render into it.
	struct wlr_buffer *first_a = output->cursor_front_buffer;
	mark_front(output);
	wlr_cursor_set_xcursor(cursor, manager, "b");
	if (front_pixel(output) != 0x0000ff) {
		fail("shape B", front_pixel(output), 0x0000ff);
	}
	struct wlr_buffer *first_b = output->cursor_front_buffer;
	mark_front(output);
	for (int round = 0; round < 3; round++) {
		wlr_cursor_set_xcursor(cursor, manager, "a");
		if (front_pixel(output) != MARKER || output->cursor_front_buffer != first_a) {
			fail("shape A again was rendered instead of taken from the cache",
				front_pixel(output), MARKER);
		}
		wlr_cursor_set_xcursor(cursor, manager, "b");
		if (front_pixel(output) != MARKER || output->cursor_front_buffer != first_b) {
			fail("shape B again was rendered instead of taken from the cache",
				front_pixel(output), MARKER);
		}
	}
	wlr_cursor_set_xcursor(cursor, manager, "a");

	// A change of the output transform renders again.
	mark_front(output);
	commit_output(output, 1, WL_OUTPUT_TRANSFORM_90);
	if (front_pixel(output) != 0xff0000) {
		fail("after a transform change", front_pixel(output), 0xff0000);
	}
	commit_output(output, 1, WL_OUTPUT_TRANSFORM_NORMAL);

	// A change of the output scale renders again.
	mark_front(output);
	commit_output(output, 2, WL_OUTPUT_TRANSFORM_NORMAL);
	if (front_pixel(output) != 0xff0000) {
		fail("after a scale change", front_pixel(output), 0xff0000);
	}
	// Back at scale 1, the image rendered at scale 1 is still cached.
	commit_output(output, 1, WL_OUTPUT_TRANSFORM_NORMAL);
	if (front_pixel(output) != MARKER) {
		fail("after the scale change back, the cached image", front_pixel(output), MARKER);
	}

	// A buffer that may change is never taken from the cache: the same buffer
	// with new contents shows them.
	struct test_buffer *mutable = calloc(1, sizeof(*mutable));
	assert(mutable != NULL);
	wlr_buffer_init(&mutable->base, &test_buffer_impl, SIZE, SIZE);
	fill(mutable, 0x00ff00);
	wlr_cursor_set_buffer(cursor, &mutable->base, 0, 0, 1);
	if (front_pixel(output) != 0x00ff00) {
		fail("own buffer", front_pixel(output), 0x00ff00);
	}
	wlr_cursor_set_xcursor(cursor, manager, "b");
	fill(mutable, 0xffff00);
	wlr_cursor_set_buffer(cursor, &mutable->base, 0, 0, 1);
	if (front_pixel(output) != 0xffff00) {
		fail("own buffer with new contents", front_pixel(output), 0xffff00);
	}

	// A buffer still held by the display (for example until a pending flip
	// completes) is never rendered into, while the cache evicts entries.
	wlr_cursor_set_xcursor(cursor, manager, "c");
	struct wlr_buffer *held = wlr_buffer_lock(output->cursor_front_buffer);
	mark_front(output);
	for (int round = 0; round < 2; round++) {
		for (size_t i = 0; i < SHAPES; i++) {
			if (i == 2) {
				continue;
			}
			wlr_cursor_set_xcursor(cursor, manager, shapes[i].name);
			uint32_t pixel = front_pixel(output);
			if (pixel != shapes[i].rgb && pixel != MARKER) {
				fail(shapes[i].name, pixel, shapes[i].rgb);
			}
		}
	}
	if (buffer_pixel(held) != MARKER) {
		fail("a buffer held by the display was rendered into", buffer_pixel(held), MARKER);
	}
	wlr_buffer_unlock(held);

	wlr_cursor_destroy(cursor);
	wlr_xcursor_manager_destroy(manager);
	wlr_buffer_drop(&mutable->base);
	wlr_output_layout_destroy(layout);
	wlr_backend_destroy(backend);
	wlr_allocator_destroy(allocator);
	wlr_renderer_destroy(renderer);
	wl_display_destroy(display);
	for (size_t i = 0; i < SHAPES; i++) {
		char path[512];
		snprintf(path, sizeof(path), "%s/%s", cursors, shapes[i].name);
		unlink(path);
	}
	rmdir(cursors);
	rmdir(theme);
	rmdir(dir);
	printf(failures == 0 ? "ok\n" : "%d failure(s)\n", failures);
	return failures == 0 ? 0 : 1;
}
