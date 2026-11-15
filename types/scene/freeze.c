#include <stdlib.h>
#include <wlr/types/wlr_scene.h>
#include "types/wlr_scene.h"

static bool copy_node(struct wlr_scene_tree *parent, struct wlr_scene_node *source) {
	if (!source->enabled || source->frozen) {
		return true;
	}
	struct wlr_scene_node *copy;
	switch (source->type) {
	case WLR_SCENE_NODE_TREE:;
		struct wlr_scene_tree *tree = wlr_scene_tree_create(parent);
		if (!tree) {
			return false;
		}
		copy = &tree->node;
		struct wlr_scene_tree *source_tree = wlr_scene_tree_from_node(source);
		struct wlr_scene_node *child;
		wl_list_for_each(child, &source_tree->children, link) {
			if (!copy_node(tree, child)) {
				return false;
			}
		}
		break;
	case WLR_SCENE_NODE_RECT:;
		struct wlr_scene_rect *rect = wlr_scene_rect_from_node(source);
		struct wlr_scene_rect *copy_rect = wlr_scene_rect_create(parent,
			rect->width, rect->height, rect->color);
		if (!copy_rect) {
			return false;
		}
		copy = &copy_rect->node;
		break;
	case WLR_SCENE_NODE_BUFFER:;
		struct wlr_scene_buffer *buffer = wlr_scene_buffer_from_node(source);
		struct wlr_scene_surface *surface = wlr_scene_surface_try_from_buffer(buffer);
		if (surface) {
			struct wlr_scene_surface *copy_surface = scene_surface_create_frozen(parent, surface);
			if (!copy_surface) {
				return false;
			}
			copy = &copy_surface->buffer->node;
		} else {
			struct wlr_scene_buffer *copy_buffer = wlr_scene_buffer_create(parent, NULL);
			if (!copy_buffer || !scene_buffer_copy(copy_buffer, buffer)) {
				return false;
			}
			copy = &copy_buffer->node;
		}
		break;
	default:
		abort(); // unreachable
	}
	wlr_scene_node_set_position(copy, source->x, source->y);
	return true;
}

struct wlr_scene_tree *scene_tree_create_frozen(struct wlr_scene_tree *tree) {
	struct wlr_scene_tree *snapshot = wlr_scene_tree_create(tree->node.parent);
	if (!snapshot) {
		return NULL;
	}
	wlr_scene_node_set_enabled(&snapshot->node, false);
	struct wlr_scene_node *child;
	wl_list_for_each(child, &tree->children, link) {
		if (!copy_node(snapshot, child)) {
			wlr_scene_node_destroy(&snapshot->node);
			return NULL;
		}
	}
	wlr_scene_node_set_position(&snapshot->node, tree->node.x, tree->node.y);
	wlr_scene_node_place_above(&snapshot->node, &tree->node);
	return snapshot;
}
