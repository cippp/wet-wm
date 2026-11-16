/*
 * Popups: a menu is a surface of its own above the window it belongs to, and
 * it is counted and watched while it lives so a scenario can wait for it.
 */
#include "wm.h"

/* One popup, placed inside `toplevel_box` (the screen, in the root surface's
 * coordinates). The box the positioner asks for is computed first and then
 * constrained, every time: wlroots' `wlr_xdg_popup_unconstrain_from_box()`
 * constrains the box the popup already has, so a menu flipped up at one window
 * position stays up when the window moves somewhere the menu would fit below it.
 * Recomputing from the positioner's rules is what makes the answer a function of
 * where the window is now, which is what moving a window with a menu open needs. */
static void popup_constrain(struct wlr_xdg_popup *popup,
		struct wlr_box toplevel_box) {
	int x = 0, y = 0;
	wlr_xdg_popup_get_toplevel_coords(popup, 0, 0, &x, &y);
	struct wlr_box constraint = {
		.x = toplevel_box.x - x,
		.y = toplevel_box.y - y,
		.width = toplevel_box.width,
		.height = toplevel_box.height,
	};
	struct wlr_box geometry;
	wlr_xdg_positioner_rules_get_geometry(&popup->scheduled.rules, &geometry);
	wlr_xdg_positioner_rules_unconstrain_box(&popup->scheduled.rules,
		&constraint, &geometry);
	popup->scheduled.geometry = geometry;
	wlr_xdg_surface_schedule_configure(popup->base);
}

void check_popup_wait(struct wm *wm) {
	if (wm->popup_wait < 0 || wm->popup_count != wm->popup_wait) {
		return;
	}

	wm->popup_wait = -1;
	control_reply_ok(wm->control, "wait_popups");
	control_reply_send(wm->control);
}

void handle_popup_destroy(struct wl_listener *listener, void *data) {
	struct popup_watch *watch = wl_container_of(listener, watch, destroy);
	struct wm *wm = watch->wm;

	wm->popup_count--;
	wl_list_remove(&watch->commit.link);
	wl_list_remove(&watch->new_popup.link);
	wl_list_remove(&watch->destroy.link);
	wl_list_remove(&watch->link);
	free(watch);
	check_popup_wait(wm);
}

void handle_popup_initial_commit(struct wl_listener *listener,
		void *data) {
	struct popup_watch *watch = wl_container_of(listener, watch, commit);
	struct wm *wm = watch->wm;

	popup_update_blur(watch);

	if (watch->configured || !watch->popup->base->initialized) {
		return;
	}
	watch->configured = true;

	// Constrained to the output the parent is on, in the parent's coordinates: a
	// popup asked for off-screen would stay there otherwise, and a scenario
	// compares pixels inside the frame
	if (watch->layer_surface != NULL) {
		popups_unconstrain_layer(watch->layer_surface);
	} else if (watch->client != NULL
			&& output_of_client(wm, watch->client) != NULL) {
		popups_unconstrain(watch->client);
	} else if (first_output(wm) != NULL) {
		// Not a window (a submenu whose parent is gone, say): the whole first
		// output is the best box there is
		struct output *output = first_output(wm);
		struct wlr_box box = { 0, 0, output->wlr_output->width,
			output->wlr_output->height };
		popup_constrain(watch->popup, box);
	} else {
		wlr_xdg_surface_schedule_configure(watch->popup->base);
	}
}

/* Every popup below a surface: the window's own menus, and a submenu below its
 * menu, which is a list of its own — a submenu is a popup of a popup, so walking
 * the toplevel's list alone would leave it out of both the placement and the
 * configure that makes it draw. A layer surface keeps the same list, which is
 * what a panel's menu is in. */
static void popups_constrain_list(struct wl_list *popups,
		struct wlr_box toplevel_box) {
	struct wlr_xdg_popup *popup;
	wl_list_for_each(popup, popups, link) {
		popup_constrain(popup, toplevel_box);
		popups_constrain_list(&popup->base->popups, toplevel_box);
	}
}

static void popups_constrain(struct wlr_xdg_surface *surface,
		struct wlr_box toplevel_box) {
	popups_constrain_list(&surface->popups, toplevel_box);
}

/* The output's box, in the window's own coordinates: where the window's top-left
 * corner is decides which part of the screen a menu has to stay inside, and a
 * popup whose window sits near the bottom has to be flipped up. wlroots wants the
 * box in the root surface's space, which starts where the window's box starts. */
void popups_unconstrain(struct client *client) {
	struct wm *wm = client->wm;
	struct output *output = output_of_client(wm, client);
	if (output == NULL || client->toplevel == NULL) {
		return;
	}
	struct wlr_box box;
	wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &box);
	int x = 0, y = 0;
	wlr_scene_node_coords(&client->group->node, &x, &y);
	box.x -= x;
	box.y -= y;
	popups_constrain(client->toplevel->base, box);
}

/* The same for a panel: the screen's box in the layer surface's coordinates.
 * A layer surface is moved by an arrange — another panel above it asked for
 * space — and everything is computed from where it is now, so its menu follows
 * it instead of staying where the bar used to be. */
void popups_unconstrain_layer(struct layer_surface *layer_surface) {
	struct wm *wm = layer_surface->wm;
	struct wlr_output *wlr_output = layer_surface->layer_surface->output;
	if (wlr_output == NULL) {
		return;
	}
	struct wlr_box box;
	wlr_output_layout_get_box(wm->output_layout, wlr_output, &box);
	int x = 0, y = 0;
	wlr_scene_node_coords(&layer_surface->scene_layer->tree->node, &x, &y);
	box.x -= x;
	box.y -= y;
	popups_constrain_list(&layer_surface->layer_surface->popups, box);
}

struct popup_watch *watch_popup(struct wm *wm, struct client *client,
		struct layer_surface *layer_surface, struct wlr_scene_tree *parent,
		struct wlr_xdg_popup *popup) {
	struct popup_watch *watch = calloc(1, sizeof(*watch));
	if (watch == NULL) {
		return NULL;
	}
	watch->wm = wm;
	watch->client = client;
	watch->layer_surface = layer_surface;
	watch->popup = popup;
	// Under the parent's tree, so moving a window moves its menus with it; the
	// node destroys itself with the surface
	watch->tree = wlr_scene_xdg_surface_create(parent, popup->base);
	if (watch->tree == NULL) {
		free(watch);
		return NULL;
	}

	popup_apply_effects(watch);

	watch->commit.notify = handle_popup_initial_commit;
	wl_signal_add(&popup->base->surface->events.commit, &watch->commit);
	watch->new_popup.notify = handle_popup_new_child;
	wl_signal_add(&popup->base->events.new_popup, &watch->new_popup);
	watch->destroy.notify = handle_popup_destroy;
	wl_signal_add(&popup->events.destroy, &watch->destroy);
	wl_list_insert(&wm->popup_watches, &watch->link);
	wm->popup_count++;
	check_popup_wait(wm);
	return watch;
}

void handle_new_popup(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, new_popup);

	watch_popup(client->wm, client, NULL, client->scene_tree, data);
}

/* A panel's menu: the popup is a surface of the same client, handed to the layer
 * surface by `zwlr_layer_surface_v1.get_popup`, and it is drawn in the panel's
 * tree — above the bar, at the position the positioner asked for relative to it. */
void handle_layer_new_popup(struct wl_listener *listener, void *data) {
	struct layer_surface *layer_surface =
		wl_container_of(listener, layer_surface, new_popup);

	watch_popup(layer_surface->wm, NULL, layer_surface,
		layer_surface->scene_layer->tree, data);
}

void handle_popup_new_child(struct wl_listener *listener, void *data) {
	struct popup_watch *watch = wl_container_of(listener, watch, new_popup);

	watch_popup(watch->wm, watch->client, watch->layer_surface, watch->tree,
		data);
}
