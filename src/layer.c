/*
 * Layer surfaces (panels, notifications, wallpapers): where the protocol says
 * they go, the exclusive zone they reserve, and the space they leave for the
 * windows.
 */
#include "wm.h"
#include "infobar.h"
#include "protocols/protocols.h"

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
				// ...and its menu, which is placed in the surface's own
				// coordinates: a panel moved by another one takes it along
				popups_unconstrain_layer(layer_surface);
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
		// ...and the infobar's own room, when the file asks for it: a plate that
		// stands on the screen takes its thickness off the edge it is on, so a
		// tiled window stops beside it instead of under it. The plate itself
		// still reaches the screen's edge — what moves is where the tiling stops.
		// A bar with a strip reserves nothing (see `infobar_reserved()`): it comes
		// and goes, and a tiling that moved on every pointer motion is not an
		// option
		int reserved = infobar_reserved(wm);
		if (reserved > 0) {
			if (wm->config.infobar_position == BAR_POSITION_BOTTOM) {
				usable_area.height -= reserved;
			} else {
				usable_area.y += reserved;
				usable_area.height -= reserved;
			}
			if (usable_area.height < 0) {
				usable_area.height = 0;
			}
		}
		if (!wlr_box_equal(&out->usable, &usable_area)) {
			out->usable = usable_area;
			// A panel asked for space, or gave it back: the windows make room
			arrange(wm);
		}
		break;
	}

	// The topmost surface that asked for the keyboard to itself takes it, as at
	// the end of dwl's arrangelayers(): a launcher is not a window, and while it
	// is up its keys are not the window's. The list is in creation order and the
	// last of two in the same tree is the one drawn on top, so the last match is
	// the topmost — and a surface that locked the session is not asked here, this
	// compositor has no session lock.
	struct layer_surface *interactive = NULL;
	struct layer_surface *ls;
	wl_list_for_each(ls, &wm->layer_surfaces, link) {
		if (!ls->mapped || ls->layer_surface->output != output
				|| ls->layer_surface->current.layer
					< ZWLR_LAYER_SHELL_V1_LAYER_TOP
				|| ls->layer_surface->current.keyboard_interactive
					!= ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE) {
			continue;
		}
		interactive = ls;
	}
	if (interactive != NULL) {
		layer_set_focus(wm, interactive);
	}
}

/* The keyboard goes to a layer surface: the window that had it keeps the focus
 * it had — its border stays the focused one, as in dwl's focusclient(NULL, l,
 * 0) — and gets the keyboard back when the surface goes. */
void layer_set_focus(struct wm *wm, struct layer_surface *layer_surface) {
	if (layer_surface == NULL || wm->focus_layer == layer_surface) {
		return;
	}
	wm->focus_layer = layer_surface;
	seat_focus_surface(wm, layer_surface->layer_surface->surface);
	// A field is told which surface the keyboard went to, as in wm_set_focus()
	text_input_set_focus(wm, wm->seat->keyboard_state.focused_surface);
}

/* ...and the keyboard comes back to a window when the surface that had it goes:
 * the one that had the focus, or the head of the focus order if there is none on
 * screen (`wm->focused` is 0 then). */
void layer_release_focus(struct wm *wm) {
	if (wm->focus_layer == NULL) {
		return;
	}
	wm->focus_layer = NULL;
	wm_set_focus(wm, wm->focused != 0 ? wm->focused : workspace_top(wm));
}

/* The surface of a layer surface under a point, for the pointer: a window is
 * asked first (`client_at()`), so this answers only for what the windows are not
 * — a panel, a notification, a launcher like fuzzel. The scene decides which one
 * is on top (a top panel is above a window, a background one below) and, walking
 * up from the node it found, whether the point is inside a surface's buffer. */
/* The surface a layer surface's tree starts at: the surface itself, or a popup
 * of it — a panel's menu is a surface like any other, and the pointer has to
 * reach it the way it reaches the bar. A popup keeps its parent in `popup`, not
 * in the surface's own parent (that is a subsurface's), so the chain is walked
 * by hand. */
static struct wlr_surface *layer_root_surface(struct wlr_surface *surface) {
	struct wlr_xdg_popup *popup = wlr_xdg_popup_try_from_wlr_surface(surface);
	while (popup != NULL && popup->parent != NULL) {
		surface = popup->parent;
		popup = wlr_xdg_popup_try_from_wlr_surface(surface);
	}
	return wlr_surface_get_root_surface(surface);
}

struct wlr_surface *layer_surface_at(struct wm *wm, double lx, double ly,
		double *sx, double *sy, struct layer_surface **out) {
	double x = lx, y = ly;
	struct wlr_scene_node *node = wlr_scene_node_at(&wm->scene->tree.node,
		lx, ly, &x, &y);
	while (node != NULL) {
		if (node->type == WLR_SCENE_NODE_BUFFER) {
			struct wlr_scene_surface *scene_surface =
				wlr_scene_surface_try_from_buffer(
					wlr_scene_buffer_from_node(node));
			if (scene_surface != NULL) {
				struct wlr_surface *root = layer_root_surface(
					scene_surface->surface);
				struct layer_surface *layer_surface;
				wl_list_for_each(layer_surface, &wm->layer_surfaces, link) {
					if (layer_surface->layer_surface->surface
							!= root) {
						continue;
					}
					*out = layer_surface;
					*sx = x;
					*sy = y;
					return scene_surface->surface;
				}
			}
		}
		if (node->parent == NULL) {
			break;
		}
		// The point comes back to the parent's coordinates, so a buffer nested
		// in a tree reports the position inside its own surface
		x += node->x;
		y += node->y;
		node = &node->parent->node;
	}
	return NULL;
}

void handle_layer_surface_map(struct wl_listener *listener, void *data) {
	struct layer_surface *layer_surface =
		wl_container_of(listener, layer_surface, map);

	layer_surface->mapped = true;
	wlr_log(WLR_DEBUG, "wet: layer surface %d mapped (%dx%d)",
		layer_surface->id,
		layer_surface->layer_surface->surface->current.width,
		layer_surface->layer_surface->surface->current.height);

	// The blur is sized from the surface, and the buffer that just arrived is
	// what gave it a size: the commit that carried it changed no state, so the
	// commit handler above did not arrange the surface. The arrange is also what
	// gives the keyboard to a surface that asked for it to itself: the commit
	// that carried the buffer did not see it mapped yet, and the map is here
	layer_surface_apply_effects(layer_surface);
	arrange_layers(layer_surface->wm, layer_surface->layer_surface->output);

	if (layer_surface->wm->map_wait == layer_surface->id) {
		layer_surface->wm->map_wait = 0;
		control_reply_ok(layer_surface->wm->control, "wait_mapped");
		control_reply_send(layer_surface->wm->control);
	}
}/* `wait_committed <id>` armed for this surface: its next commit is the frame the
 * scenario asked for. Answered here rather than at the end of the handler,
 * because a repaint is a commit that changes nothing else — the early return
 * below is the common case for one, and the answer is due all the same */
static void layer_answer_commit(struct wm *wm, struct layer_surface *ls) {
	if (wm->commit_wait != ls->id
			|| ls->commit_count <= wm->commit_wait_count) {
		return;
	}
	wm->commit_wait = 0;
	control_reply_ok(wm->control, wm->commit_wait_reply[0] != '\0'
		? wm->commit_wait_reply : "wait_committed");
	control_reply_send(wm->control);
}

void handle_layer_surface_commit(struct wl_listener *listener,
		void *data) {
	struct layer_surface *layer_surface =
		wl_container_of(listener, layer_surface, commit);

	struct wm *wm = layer_surface->wm;
	struct wlr_layer_surface_v1 *ls = layer_surface->layer_surface;

	layer_surface->commit_count++;
	layer_answer_commit(wm, layer_surface);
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
	// The surface can have another size on every commit, and the shadow is a
	// ring around that size
	layer_surface_update_shadow(layer_surface);
	arrange_layers(wm, ls->output);
	layer_tree_raise(wm, ls->current.layer);

	// A surface that no longer wants the keyboard gives it back — the arrange
	// above already gave it to whatever else asked for it. That is dwl's check
	// after its own arrange, and it is what a launcher does when it closes
	if (wm->focus_layer == layer_surface
			&& (!layer_surface->mapped
				|| ls->current.keyboard_interactive
					!= ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE)) {
		layer_release_focus(wm);
	}
}

void handle_layer_surface_unmap(struct wl_listener *listener, void *data) {
	struct layer_surface *layer_surface =
		wl_container_of(listener, layer_surface, unmap);

	layer_surface->mapped = false;
	// A launcher that goes away takes the keyboard with it: the window it was
	// opened over gets it back, instead of a menu that is no longer there
	if (layer_surface->wm->focus_layer == layer_surface) {
		layer_release_focus(layer_surface->wm);
	}
}

void handle_layer_surface_destroy(struct wl_listener *listener,
		void *data) {
	struct layer_surface *layer_surface =
		wl_container_of(listener, layer_surface, destroy);
	struct wm *wm = layer_surface->wm;

	if (wm->focus_layer == layer_surface) {
		layer_release_focus(wm);
	}
	wl_list_remove(&layer_surface->commit.link);
	wl_list_remove(&layer_surface->map.link);
	wl_list_remove(&layer_surface->unmap.link);
	wl_list_remove(&layer_surface->new_popup.link);
	wl_list_remove(&layer_surface->destroy.link);
	wl_list_remove(&layer_surface->link);
	if (wm->map_wait == layer_surface->id) {
		wm->map_wait = 0;
	}
	if (wm->pointer_layer == layer_surface->id) {
		wm->pointer_layer = 0;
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
	if (ls->surface->resource != NULL) {
		wl_client_get_credentials(wl_resource_get_client(ls->surface->resource),
			&layer_surface->pid, NULL, NULL);
	}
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
	layer_surface->unmap.notify = handle_layer_surface_unmap;
	wl_signal_add(&ls->surface->events.unmap, &layer_surface->unmap);
	// A panel can have a menu: the popup is handed to this surface, and it is
	// placed and drawn like a window's
	layer_surface->new_popup.notify = handle_layer_new_popup;
	wl_signal_add(&ls->events.new_popup, &layer_surface->new_popup);
	layer_surface->destroy.notify = handle_layer_surface_destroy;
	wl_signal_add(&ls->events.destroy, &layer_surface->destroy);
	wl_list_insert(&wm->layer_surfaces, &layer_surface->link);
	notify_preferred_scale(wm, ls->surface);

	// The blur comes first: it ends up below the surface's own content
	layer_surface_apply_effects(layer_surface);
	layer_tree_raise(wm, ls->pending.layer);

	wlr_surface_send_enter(ls->surface, ls->output);

	// A layer surface is not a window: a spawn_client waiting for one would wait
	// forever (dwl's test_layer_created answers for it). The process is what the
	// channel can signal afterwards, the way it signals a window's
	if (!wm->spawn_pending) {
		return;
	}
	pid_t pid = layer_surface->pid;
	if (pid <= 0 || getpgid(pid) != wm->spawn_pgid) {
		return;
	}

	wm->spawn_pending = false;
	control_reply(wm->control, "OK spawn_client %d\n", layer_surface->id);
	control_reply_send(wm->control);
}
