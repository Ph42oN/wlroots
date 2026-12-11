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

static void capture_feedback(struct wlr_scene_tree *tree) {
	struct wlr_scene_node *node;
	wl_list_for_each(node, &tree->children, link) {
		if (node->type == WLR_SCENE_NODE_TREE) {
			struct wlr_scene_tree *child_tree = wlr_scene_tree_from_node(node);
			capture_feedback(child_tree);
		} else if (node->type == WLR_SCENE_NODE_BUFFER) {
			struct wlr_scene_surface *surface =
				wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node));
			if (surface) {
				scene_surface_freeze_feedback(surface);
			}
		}
	}
}

static bool subtree_has_freeze(struct wlr_scene_tree *tree) {
	if (tree->snapshot || tree->freeze_owner) {
		return true;
	}
	struct wlr_scene_node *child;
	wl_list_for_each(child, &tree->children, link) {
		if (child->type == WLR_SCENE_NODE_TREE) {
			struct wlr_scene_tree *child_tree = wlr_scene_tree_from_node(child);
			if (subtree_has_freeze(child_tree)) {
				return true;
			}
		}
	}
	return false;
}

bool wlr_scene_tree_do_freeze(struct wlr_scene_tree *tree) {
	if (!tree || !tree->node.parent) {
		return false;
	}
	if (tree->snapshot) {
		return true;
	}
	struct wlr_scene_tree *ancestor = tree->node.parent;
	while (ancestor) {
		if (ancestor->node.frozen) {
			return false;
		}
		ancestor = ancestor->node.parent;
	}
	if (subtree_has_freeze(tree)) {
		return false;
	}
	struct wlr_scene_tree *snapshot = scene_tree_create_frozen(tree);
	if (!snapshot) {
		return false;
	}
	tree->snapshot = snapshot;
	snapshot->freeze_owner = tree;
	capture_feedback(snapshot);
	wlr_scene_node_set_enabled(&snapshot->node, tree->node.enabled);
	scene_node_set_frozen(&tree->node, true);
	return true;
}

void wlr_scene_tree_end_freeze(struct wlr_scene_tree *tree) {
	if (!tree || !tree->snapshot) {
		return;
	}
	struct wlr_scene_tree *snapshot = tree->snapshot;
	tree->snapshot = NULL;
	snapshot->freeze_owner = NULL;
	scene_node_set_frozen(&tree->node, false);
	wlr_scene_node_destroy(&snapshot->node);
}

void scene_tree_finish_freeze(struct wlr_scene_tree *tree) {
	if (tree->freeze_owner) {
		struct wlr_scene_tree *owner = tree->freeze_owner;
		tree->freeze_owner = NULL;
		owner->snapshot = NULL;
		scene_node_set_frozen(&owner->node, false);
	}
	if (tree->snapshot) {
		struct wlr_scene_tree *snapshot = tree->snapshot;
		tree->snapshot = NULL;
		snapshot->freeze_owner = NULL;
		wlr_scene_node_destroy(&snapshot->node);
	}
}
