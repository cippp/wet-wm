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
 * whoever is typing. That request is not thrown away either: the window is
 * marked urgent, and the cell the infobar draws for it (`client_set_urgent()`)
 * is the same move offered to the person instead of made for them — the press on
 * that cell is `workspace_switch()` plus a focus, the path the keys and a
 * foreign-toplevel bar already take. Nothing else is raised either: the focus is
 * the order.
 */
#include "../wm.h"

#include <stdio.h>
#include <stdlib.h>

#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/util/log.h>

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

	// A launch that has arrived: the token was ours, and wlroots destroys it
	// once this handler returns. Nothing is left to keep. The line is INFO and
	// not DEBUG because it is the answer to "did the program I started from the
	// menu get its token": a token wlroots refused never arrives here at all,
	// and a session's log tells the two apart by this line
	bool launch = wm->activation.pending == event->token;
	if (launch) {
		wm->activation.pending = NULL;
	}
	struct client *client = client_for_surface(wm, event->surface);
	if (client == NULL) {
		wlr_log(launch ? WLR_INFO : WLR_DEBUG,
			"wet: activation for a surface with no window");
		return;
	}
	if (!client_visible(wm, client)) {
		// A rule can ask for the screen to follow the window: the same move
		// the infobar's cell offers, made for the person when a window's
		// app_id/title matches a `switchurgent` rule (click on a link in a
		// terminal, browser on another workspace)
		const char *app_id = client_app_id(client);
		const char *title = client_title(client);
		bool follow = false;
		for (int i = 0; i < wm->rules_count; i++) {
			const struct rule *rule = &wm->rules[i];
			if (rule->switch_urgent && rule_matches(rule, app_id, title)) {
				follow = true;
				break;
			}
		}
		if (follow) {
			wlr_log(WLR_INFO, "wet: client %d activated on another "
				"workspace, switching to it", client->id);
			client_set_urgent(wm, client, false);
			workspace_switch(wm, client->workspace);
			wm_set_focus(wm, client->id);
			return;
		}
		// On another workspace: the window keeps the focus it had there, and
		// the screen is not taken from whoever is typing. What it asked for
		// is a place in the infobar: a cell that brings its workspace, and
		// the press on that cell is the person saying yes
		wlr_log(launch ? WLR_INFO : WLR_DEBUG,
			"wet: client %d activated on another workspace", client->id);
		client_set_urgent(wm, client, true);
		return;
	}
	client_set_urgent(wm, client, false);
	if (launch) {
		wlr_log(WLR_INFO, "wet: the launch's token activated client %d",
			client->id);
	}
	wlr_log(WLR_DEBUG, "wet: client %d activated", client->id);
	wm_set_focus(wm, client->id);
}

/* A token's name: 16 random bytes in hex, which is what the protocol's own
 * strings look like. Unpredictable on purpose — a token a client could guess is
 * a window that can bring itself forward — and read once per launch, so the
 * machine's entropy pool is not in the way */
static bool token_name(char *out, size_t outlen) {
	unsigned char bytes[16];
	FILE *random = fopen("/dev/urandom", "rb");
	if (random == NULL) {
		return false;
	}
	size_t got = fread(bytes, 1, sizeof(bytes), random);
	fclose(random);
	if (got != sizeof(bytes)) {
		return false;
	}
	if (outlen < 2 * sizeof(bytes) + 1) {
		return false;
	}
	for (size_t i = 0; i < sizeof(bytes); i++) {
		snprintf(out + 2 * i, outlen - 2 * i, "%02x", bytes[i]);
	}
	return true;
}

bool activation_token_make(struct wm *wm, char *out, size_t outlen) {
	if (wm->activation.manager == NULL) {
		return false;
	}
	// One token held at a time: a launch that never used its token (the program
	// died, or it is not a client) is not a reason to keep a pool of them
	if (wm->activation.pending != NULL) {
		wlr_xdg_activation_token_v1_destroy(wm->activation.pending);
		wm->activation.pending = NULL;
	}
	if (!token_name(out, outlen)) {
		wlr_log(WLR_ERROR, "wet: cannot read a token for the launch");
		return false;
	}
	struct wlr_xdg_activation_token_v1 *token =
		wlr_xdg_activation_v1_add_token(wm->activation.manager, out);
	if (token == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot add the launch's token");
		return false;
	}
	wm->activation.pending = token;
	return true;
}

bool activation_init(struct wm *wm) {
	wm->activation.manager = wlr_xdg_activation_v1_create(wm->display);
	if (wm->activation.manager == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create xdg-activation");
		return false;
	}
	wm->activation.wm = wm;
	wm->activation.request_activate.notify = handle_request_activate;
	wl_signal_add(&wm->activation.manager->events.request_activate,
		&wm->activation.request_activate);
	return true;
}
