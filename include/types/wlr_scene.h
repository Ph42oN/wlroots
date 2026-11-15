#ifndef TYPES_WLR_SCENE_H
#define TYPES_WLR_SCENE_H

#include <wlr/types/wlr_scene.h>

struct scene_surface_addon {
	struct wlr_addon addon;
	struct wl_list surfaces; // wlr_scene_surface.link
};

struct scene_buffer_texture {
	struct wlr_texture *texture;
	size_t refs;
};

struct wlr_scene *scene_node_get_root(struct wlr_scene_node *node);

bool scene_node_get_extents(struct wlr_scene_node *node, struct wlr_box *box);

void scene_node_get_size(struct wlr_scene_node *node, int *width, int *height);

typedef bool (*scene_node_box_iterator_func_t)(struct wlr_scene_node *node,
	int sx, int sy, void *data);

bool scene_nodes_in_box(struct wlr_scene_node *node, struct wlr_box *box,
	scene_node_box_iterator_func_t iterator, void *user_data);

void scene_surface_set_clip(struct wlr_scene_surface *surface, struct wlr_box *clip);

bool scene_buffer_copy(struct wlr_scene_buffer *dst, struct wlr_scene_buffer *src);

void scene_surface_freeze_feedback(struct wlr_scene_surface *surface);

struct wlr_scene_surface *scene_surface_create_frozen(struct wlr_scene_tree *parent,
	struct wlr_scene_surface *source);

void scene_node_set_frozen(struct wlr_scene_node *node, bool frozen);

struct wlr_scene_tree *scene_tree_create_frozen(struct wlr_scene_tree *tree);

void scene_tree_finish_freeze(struct wlr_scene_tree *tree);

#endif
