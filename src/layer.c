/*
 * Layer surfaces (panels, notifications, wallpapers): where the protocol says
 * they go, the exclusive zone they reserve, and the space they leave for the
 * windows.
 */
#include "wm.h"

struct layer_surface *find_layer_surface(struct wm *wm, int id) {
	struct layer_surface *layer_surface;
	wl_list_for_each(layer_surface, &wm->layer_surfaces, link) {
		if (layer_surface->id == id) {
			return layer_surface;
		}
	}
	return NULL;
}

/* The scene draws in insertion order, and the layer trees are created before
 * the windows: a surface in the top or the overlay layer has to be over them,
 * so its tree is raised when it is used. The overlay is raised last, which is
 * what its name promises. */
void layer_tree_raise(struct wm *wm, uint32_t layer) {
	if (layer < ZWLR_LAYER_SHELL_V1_LAYER_TOP) {
		return;
	}
	wlr_scene_node_raise_to_top(&wm->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_TOP]->node);
	wlr_scene_node_raise_to_top(
		&wm->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY]->node);
}

/* Where a layer surface goes: wlroots positions the scene tree from the
 * surface's size, its anchor and its margin inside the output, and takes an
 * exclusive zone out of what the next surfaces may use. The order is dwl's
 * (arrangelayers()): layer by layer from the background up, the surfaces that
 * reserve space first, the others sharing what is left. */
void arrange_layers(struct wm *wm, struct wlr_output *output) {
	struct wlr_box full_area;
	wlr_output_layout_get_box(wm->output_layout, output, &full_area);
	struct wlr_box usable_area = full_area;

	for (int layer = 0; layer <= ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY; layer++) {
		for (int exclusive = 1; exclusive >= 0; exclusive--) {
			struct layer_surface *layer_surface;
			wl_list_for_each(layer_surface, &wm->layer_surfaces, link) {
				struct wlr_layer_surface_v1 *ls =
					layer_surface->layer_surface;
				if (ls->output != output || !ls->initialized
						|| (int)ls->current.layer != layer
						|| exclusive != (ls->current.exclusive_zone > 0)) {
					continue;
				}
				wlr_scene_layer_surface_v1_configure(
					layer_surface->scene_layer, &full_area, &usable_area);
				layer_surface_update_blur(layer_surface);
			}
		}
	}

	// What the windows get is what the panels left: a bar that takes the top 40
	// px is space the tiling must not put a window under
	struct output *out;
	wl_list_for_each(out, &wm->outputs, link) {
		if (out->wlr_output != output) {
			continue;
		}
		if (!wlr_box_equal(&out->usable, &usable_area)) {
			out->usable = usable_area;
			// A panel asked for space, or gave it back: the windows make room
			arrange(wm);
		}
		break;
	}
}

void handle_layer_surface_map(struct wl_listener *listener, void *data) {
	struct layer_surface *layer_surface =
		wl_container_of(listener, layer_surface, map);

	layer_surface->mapped = true;
	wlr_log(WLR_DEBUG, "fx-test: layer surface %d mapped (%dx%d)",
		layer_surface->id,
		layer_surface->layer_surface->surface->current.width,
		layer_surface->layer_surface->surface->current.height);

	// The blur is sized from the surface, and the buffer that just arrived is
	// what gave it a size: the commit that carried it changed no state, so the
	// commit handler above did not arrange the surface
	layer_surface_apply_effects(layer_surface);

	if (layer_surface->wm->map_wait == layer_surface->id) {
		layer_surface->wm->map_wait = 0;
		control_reply_ok(layer_surface->wm->control, "wait_mapped");
		control_reply_send(layer_surface->wm->control);
	}
}

void handle_layer_surface_commit(struct wl_listener *listener,
		void *data) {
	struct layer_surface *layer_surface =
		wl_container_of(listener, layer_surface, commit);
	struct wm *wm = layer_surface->wm;
	struct wlr_layer_surface_v1 *ls = layer_surface->layer_surface;

	if (ls->initial_commit) {
		// The state the client asked for is the pending one until this commit
		// is applied, so the arrange sees it (tinywl does the same)
		struct wlr_layer_surface_v1_state old_state = ls->current;
		ls->current = ls->pending;
		arrange_layers(wm, ls->output);
		ls->current = old_state;
		return;
	}

	// A configure on every commit would answer itself: the client commits the
	// state it was configured for, and the next arrange would configure it
	// again. dwl skips the commits that change nothing for the same reason.
	if (ls->current.committed == 0
			&& layer_surface->mapped == ls->surface->mapped) {
		return;
	}
	layer_surface->mapped = ls->surface->mapped;

	// The client can ask for another layer, and the tree has to be where that
	// layer is drawn
	struct wlr_scene_tree *tree = wm->layer_trees[ls->current.layer];
	if (layer_surface->scene_layer->tree->node.parent != tree) {
		wlr_scene_node_reparent(&layer_surface->scene_layer->tree->node, tree);
	}

	layer_surface_apply_effects(layer_surface);
	layer_surface_update_blur(layer_surface);
	arrange_layers(wm, ls->output);
	layer_tree_raise(wm, ls->current.layer);
}

void handle_layer_surface_destroy(struct wl_listener *listener,
		void *data) {
	struct layer_surface *layer_surface =
		wl_container_of(listener, layer_surface, destroy);
	struct wm *wm = layer_surface->wm;

	wl_list_remove(&layer_surface->commit.link);
	wl_list_remove(&layer_surface->map.link);
	wl_list_remove(&layer_surface->destroy.link);
	wl_list_remove(&layer_surface->link);
	if (wm->map_wait == layer_surface->id) {
		wm->map_wait = 0;
	}
	free(layer_surface);
}

void handle_new_layer_surface(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, new_layer_surface);
	struct wlr_layer_surface_v1 *ls = data;

	if (ls->output == NULL) {
		// A bar with nowhere to go goes on a screen that is drawing, not on one
		// that is switched off
		struct output *output = first_output(wm);
		if (output == NULL) {
			wlr_layer_surface_v1_destroy(ls);
			return;
		}
		ls->output = output->wlr_output;
	}

	struct layer_surface *layer_surface = calloc(1, sizeof(*layer_surface));
	if (layer_surface == NULL) {
		return;
	}
	layer_surface->wm = wm;
	layer_surface->id = ++wm->next_client_id;
	layer_surface->layer_surface = ls;
	layer_surface->scene_layer = wlr_scene_layer_surface_v1_create(
		wm->layer_trees[ls->pending.layer], ls);
	if (layer_surface->scene_layer == NULL) {
		free(layer_surface);
		return;
	}

	layer_surface->commit.notify = handle_layer_surface_commit;
	wl_signal_add(&ls->surface->events.commit, &layer_surface->commit);
	layer_surface->map.notify = handle_layer_surface_map;
	wl_signal_add(&ls->surface->events.map, &layer_surface->map);
	layer_surface->destroy.notify = handle_layer_surface_destroy;
	wl_signal_add(&ls->events.destroy, &layer_surface->destroy);
	wl_list_insert(&wm->layer_surfaces, &layer_surface->link);
	notify_preferred_scale(wm, ls->surface);

	// The blur comes first: it ends up below the surface's own content
	layer_surface_apply_effects(layer_surface);
	layer_tree_raise(wm, ls->pending.layer);

	wlr_surface_send_enter(ls->surface, ls->output);

	// A layer surface is not a client: a spawn_client waiting for a window
	// would wait forever (dwl's test_layer_created answers for it)
	if (!wm->spawn_pending) {
		return;
	}
	pid_t pid = 0;
	if (ls->surface->resource != NULL) {
		wl_client_get_credentials(wl_resource_get_client(ls->surface->resource),
			&pid, NULL, NULL);
	}
	if (pid <= 0 || getpgid(pid) != wm->spawn_pgid) {
		return;
	}

	wm->spawn_pending = false;
	control_reply(wm->control, "OK spawn_client %d\n", layer_surface->id);
	control_reply_send(wm->control);
}
