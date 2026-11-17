/*
 * xdg-activation-v1: one window asks for another to be brought forward.
 *
 * The protocol is a token, not a request to the compositor: the client that has
 * the input focus (or the user's click on a launcher) creates a token, and
 * whoever ends up with that token can ask for a window to be activated with it.
 * wlroots checks the token against the ones it handed out — an invented string
 * is rejected before this listener runs — and leaves the policy here.
 *
 * There is one policy that is worth nothing to argue with: the window asks, and
 * it gets the focus. It is what a client means by it (foot calls it for
 * `bell.urgent`, a browser for a notification it wants seen) and what a person
 * does with the window afterwards. A window on another workspace is not
 * activated: bringing it on screen is a decision the WM's keys make, and this
 * compositor has no "bring it here" that would not move the workspace under
 * whoever is typing. Nothing else is raised either: the focus is the order.
 */
#include "../wm.h"

#include <wlr/types/wlr_xdg_activation_v1.h>

#include "protocols.h"

/* The window a surface belongs to, or NULL for a surface that is not a
 * toplevel's (a layer surface has no window to activate). */
static struct client *client_for_surface(struct wm *wm,
		struct wlr_surface *surface) {
	struct wlr_xdg_toplevel *toplevel =
		wlr_xdg_toplevel_try_from_wlr_surface(surface);
	if (toplevel == NULL) {
		return NULL;
	}
	return client_for_toplevel(wm, toplevel);
}

static void handle_request_activate(struct wl_listener *listener, void *data) {
	struct activation *activation = wl_container_of(listener, activation,
		request_activate);
	struct wlr_xdg_activation_v1_request_activate_event *event = data;
	struct wm *wm = activation->wm;

	struct client *client = client_for_surface(wm, event->surface);
	if (client == NULL) {
		wlr_log(WLR_DEBUG, "umbrella: activation for a surface with no window");
		return;
	}
	if (!client_visible(wm, client)) {
		// On another workspace: the window keeps the focus it had there
		wlr_log(WLR_DEBUG, "umbrella: client %d activated on another workspace",
			client->id);
		return;
	}
	wlr_log(WLR_DEBUG, "umbrella: client %d activated", client->id);
	wm_set_focus(wm, client->id);
}

bool activation_init(struct wm *wm) {
	wm->activation.manager = wlr_xdg_activation_v1_create(wm->display);
	if (wm->activation.manager == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create xdg-activation");
		return false;
	}
	wm->activation.wm = wm;
	wm->activation.request_activate.notify = handle_request_activate;
	wl_signal_add(&wm->activation.manager->events.request_activate,
		&wm->activation.request_activate);
	return true;
}
