/*
 * xdg-system-bell-v1: a client rings the compositor's bell.
 *
 * The protocol has one request and no policy: a window says the bell rang (a
 * terminal on BEL, a program that finished in the background), and what the
 * compositor does with it is its own answer — a sound, a flash, a mark in a
 * bar. This compositor has no sound to play and no bar to flash, so the answer
 * is a line in the log and nothing on the screen; what a person wants from a
 * bell — "that window, the one over there" — is xdg-activation's job, and foot
 * uses it for exactly that (`bell.urgent` rings and asks for the focus).
 *
 * The global is here because a terminal asks for it before it draws and warns
 * when it is missing, once, at the top of the window it just opened.
 */
#include "../wm.h"

#include <wlr/types/wlr_xdg_system_bell_v1.h>

#include "protocols.h"

static void handle_ring(struct wl_listener *listener, void *data) {
	struct system_bell *system_bell = wl_container_of(listener, system_bell,
		ring);
	struct wlr_xdg_system_bell_v1_ring_event *event = data;

	// The window, when the bell came from one: the protocol allows a bell with
	// no surface at all, and then there is nothing to name
	struct wlr_xdg_toplevel *toplevel = event->surface != NULL
		? wlr_xdg_toplevel_try_from_wlr_surface(event->surface) : NULL;
	struct client *client = toplevel != NULL
		? client_for_toplevel(system_bell->wm, toplevel) : NULL;

	wlr_log(WLR_DEBUG, "umbrella: bell rung by client %d",
		client != NULL ? client->id : 0);
}

bool system_bell_init(struct wm *wm) {
	wm->system_bell.manager = wlr_xdg_system_bell_v1_create(wm->display, 1);
	if (wm->system_bell.manager == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create xdg-system-bell");
		return false;
	}
	wm->system_bell.wm = wm;
	wm->system_bell.ring.notify = handle_ring;
	wl_signal_add(&wm->system_bell.manager->events.ring, &wm->system_bell.ring);
	return true;
}
