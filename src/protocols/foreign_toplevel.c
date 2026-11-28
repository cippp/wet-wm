/*
 * foreign-toplevel-management-v1: a program that is not the compositor lists the
 * windows.
 *
 * `lswt` prints them, `wlogout` and the taskbars draw them, and every one of them
 * says the same thing when the global is missing: "the Wayland server supports
 * none of the protocol extensions required for getting toplevel information". It
 * is the list a bar has to have — a window's name, the screen it is on, and
 * whether it is the one in use — and the compositor already knows all of it; what
 * was missing was the global.
 *
 * One handle per mapped window, created at the map and destroyed with the client:
 * a toplevel that never draws is not a window anybody can switch to. The handle
 * follows the client from then on — the title and the app_id as they change, the
 * focus, fullscreen and maximized, and the output it is on — and the requests
 * that come back are the ones this compositor can answer:
 *
 * - `activate`: show the window and focus it, the same thing a click on it does;
 * - `close`: the close a click on the decoration's X asks for;
 * - `fullscreen` and `maximize`: the two states the keys set, through the same
 *   function, because a bar's button and Super+f have to mean one thing;
 * - `minimize` has no answer, since a window here is on a workspace or not and
 *   nothing is ever hidden in place — the protocol allows a compositor to ignore
 *   it, and `lswt` never asks.
 */
#include "../wm.h"

#include <wlr/types/wlr_foreign_toplevel_management_v1.h>

#include "protocols.h"

/* The handle a bar drew and the person clicked: brought forward. A window on
 * another workspace is shown there first — focusing a hidden window is the one
 * thing a workspace cannot do — and this compositor's `workspace` command is what
 * a key would run. */
static void handle_request_activate(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client,
		foreign_activate);
	struct wm *wm = client->wm;

	// The click brought this window forward: whatever was on screen goes, and
	// the workspace the window is on comes up with it
	if (client->workspace != wm->workspace) {
		workspace_switch(wm, client->workspace);
	}
	wm_set_focus(wm, client->id);
}

static void handle_request_close(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, foreign_close);

	client_send_close(client);
}

static void handle_request_fullscreen(struct wl_listener *listener,
		void *data) {
	struct client *client = wl_container_of(listener, client,
		foreign_fullscreen);
	struct wlr_foreign_toplevel_handle_v1_fullscreen_event *event = data;

	client_set_state(client->wm, client,
		event->fullscreen ? WINDOW_FULLSCREEN : WINDOW_NORMAL);
}

static void handle_request_maximize(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client,
		foreign_maximize);

	client_set_state(client->wm, client,
		client->state == WINDOW_MAXIMIZED ? WINDOW_NORMAL : WINDOW_MAXIMIZED);
}

/* The output the window is on, told to the bars with the enter/leave pair the
 * protocol gives: a taskbar shows the windows of the screen it is on, and a
 * window dragged to the other screen has to move with it. The pair is only sent
 * when the answer changed — `arrange()` calls this on every box it hands out. */
void foreign_toplevel_sync_output(struct client *client) {
	if (client->foreign == NULL) {
		return;
	}
	struct output *output = output_of_client(client->wm, client);
	struct wlr_output *wlr_output = output != NULL ? output->wlr_output : NULL;
	if (wlr_output == client->foreign_output) {
		return;
	}
	if (client->foreign_output != NULL) {
		wlr_foreign_toplevel_handle_v1_output_leave(client->foreign,
			client->foreign_output);
	}
	if (wlr_output != NULL) {
		wlr_foreign_toplevel_handle_v1_output_enter(client->foreign,
			wlr_output);
	}
	client->foreign_output = wlr_output;
}

/* Everything about the window the list can see, in one place: called at the map
 * and whenever one of the four changes. Fullscreen and maximized are exclusive
 * here, so the two bits of the state are set from the one enum. */
void foreign_toplevel_update(struct client *client) {
	struct wlr_foreign_toplevel_handle_v1 *handle = client->foreign;

	if (handle == NULL) {
		return;
	}
	// Through the helpers: an X11 window has a class instead of an app_id, and
	// a title that may not be there yet
	wlr_foreign_toplevel_handle_v1_set_title(handle, client_title(client));
	wlr_foreign_toplevel_handle_v1_set_app_id(handle, client_app_id(client));
	wlr_foreign_toplevel_handle_v1_set_activated(handle,
		client->id == client->wm->focused);
	wlr_foreign_toplevel_handle_v1_set_fullscreen(handle,
		client->state == WINDOW_FULLSCREEN);
	wlr_foreign_toplevel_handle_v1_set_maximized(handle,
		client->state == WINDOW_MAXIMIZED);
	// A window off the screen is what a task list shows in another shade
	wlr_foreign_toplevel_handle_v1_set_minimized(handle, client->minimized);
	foreign_toplevel_sync_output(client);
	capture_toplevel_update(client);
}

/* A mapped window, which is what a list is of. A window that unmaps and maps
 * again — a browser's video going fullscreen does it — goes away and comes back
 * as a new entry, which is what the protocol's `closed` event is for. */
void foreign_toplevel_add(struct client *client) {
	struct wm *wm = client->wm;
	struct wlr_foreign_toplevel_handle_v1 *handle;

	if (client->foreign != NULL || wm->foreign.manager == NULL) {
		return;
	}
	handle = wlr_foreign_toplevel_handle_v1_create(wm->foreign.manager);
	if (handle == NULL) {
		return;
	}
	handle->data = client;
	client->foreign = handle;
	client->foreign_activate.notify = handle_request_activate;
	wl_signal_add(&handle->events.request_activate,
		&client->foreign_activate);
	client->foreign_close.notify = handle_request_close;
	wl_signal_add(&handle->events.request_close, &client->foreign_close);
	client->foreign_fullscreen.notify = handle_request_fullscreen;
	wl_signal_add(&handle->events.request_fullscreen,
		&client->foreign_fullscreen);
	client->foreign_maximize.notify = handle_request_maximize;
	wl_signal_add(&handle->events.request_maximize,
		&client->foreign_maximize);
	capture_toplevel_add(client);
	foreign_toplevel_update(client);
}

void foreign_toplevel_remove(struct client *client) {
	if (client->foreign == NULL) {
		return;
	}
	wl_list_remove(&client->foreign_activate.link);
	wl_list_remove(&client->foreign_close.link);
	wl_list_remove(&client->foreign_fullscreen.link);
	wl_list_remove(&client->foreign_maximize.link);
	// Sends `closed` to the clients holding it, which is what a bar removes a
	// button on
	wlr_foreign_toplevel_handle_v1_destroy(client->foreign);
	client->foreign = NULL;
	capture_toplevel_remove(client);
	client->foreign_output = NULL;
}

bool foreign_toplevel_init(struct wm *wm) {
	wm->foreign.manager =
		wlr_foreign_toplevel_manager_v1_create(wm->display);
	if (wm->foreign.manager == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create foreign-toplevel-management");
		return false;
	}
	wm->foreign.wm = wm;
	return true;
}
