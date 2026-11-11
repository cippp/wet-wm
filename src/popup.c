/*
 * Popups: a menu is a surface of its own above the window it belongs to, and
 * it is counted and watched while it lives so a scenario can wait for it.
 */
#include "wm.h"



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

	// Constrained to the first output: a popup asked for off-screen would stay
	// there otherwise, and a scenario compares pixels inside the frame
	if (!wl_list_empty(&wm->outputs)) {
		struct output *output = wl_container_of(wm->outputs.next, output, link);
		struct wlr_box box = { 0, 0, output->wlr_output->width,
			output->wlr_output->height };
		wlr_xdg_popup_unconstrain_from_box(watch->popup, &box);
	} else {
		wlr_xdg_surface_schedule_configure(watch->popup->base);
	}
}



struct popup_watch *watch_popup(struct wm *wm,
		struct wlr_scene_tree *parent, struct wlr_xdg_popup *popup) {
	struct popup_watch *watch = calloc(1, sizeof(*watch));
	if (watch == NULL) {
		return NULL;
	}
	watch->wm = wm;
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

	watch_popup(client->wm, client->scene_tree, data);
}



void handle_popup_new_child(struct wl_listener *listener, void *data) {
	struct popup_watch *watch = wl_container_of(listener, watch, new_popup);

	watch_popup(watch->wm, watch->tree, data);
}
