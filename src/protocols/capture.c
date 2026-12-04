/*
 * A screenshot a program can ask for over the socket: ext-image-copy-capture-v1,
 * the successor of `wlr-screencopy`, plus the two protocols that say *what* to
 * photograph — one source per output, and one source per window.
 *
 * `wlr-screencopy` can only name an output, so a window capture has always been
 * a full one and a second program to crop it, told which window by hand. This
 * protocol names the window: `ext-foreign-toplevel-list-v1` hands out a handle
 * and an identifier for every mapped toplevel, `ext-foreign-toplevel-image-
 * capture-source-v1` turns one of those handles into a source, and
 * ext-image-copy-capture photographs that source. `grim -T <identifier>` is the
 * client that does all three; the identifier is wlroots' token, not ours.
 *
 * The source of a window is a scene node — the window's group, ring and content
 * together, no shadow. That is a render of the scene *at* the window's box, not
 * a crop of the screen: a window half off the edge comes out whole, and an
 * output that is not even drawing it comes out too. It also means whatever is
 * drawn on top of the window is in the picture, because the scene is rendered
 * once and the capture reads what that render put there.
 *
 * What this does not do is decide *whether* a program may photograph a window;
 * the protocol has no permission prompt, and a compositor that wants one has to
 * add it where the source is created (sway asks through a policy, this one has
 * no policy to ask).
 */
#include "../wm.h"

#include <wlr/types/wlr_ext_foreign_toplevel_list_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>

#include "protocols.h"

/* The list's handle is destroyed with the window, or by wlroots when the
 * manager goes away at exit: either way the client stops pointing at it. */
static void handle_capture_handle_destroy(struct wl_listener *listener,
		void *data) {
	struct client *client = wl_container_of(listener, client,
		capture_handle_destroy);

	wl_list_remove(&client->capture_handle_destroy.link);
	client->capture_handle = NULL;
}

void capture_toplevel_add(struct client *client) {
	struct wm *wm = client->wm;

	if (wm->capture.list == NULL || client->capture_handle != NULL) {
		return;
	}
	struct wlr_ext_foreign_toplevel_handle_v1_state state = {
		.title = client_title(client),
		.app_id = client_app_id(client),
	};
	struct wlr_ext_foreign_toplevel_handle_v1 *handle =
		wlr_ext_foreign_toplevel_handle_v1_create(wm->capture.list, &state);
	if (handle == NULL) {
		return;
	}
	handle->data = client;
	client->capture_handle = handle;
	client->capture_handle_destroy.notify = handle_capture_handle_destroy;
	wl_signal_add(&handle->events.destroy, &client->capture_handle_destroy);
}

void capture_toplevel_update(struct client *client) {
	if (client->capture_handle == NULL) {
		return;
	}
	struct wlr_ext_foreign_toplevel_handle_v1_state state = {
		.title = client_title(client),
		.app_id = client_app_id(client),
	};
	wlr_ext_foreign_toplevel_handle_v1_update_state(client->capture_handle,
		&state);
}

void capture_toplevel_remove(struct client *client) {
	if (client->capture_handle == NULL) {
		return;
	}
	// `closed` to whoever holds it, which is what a screenshot program waiting
	// on a window it was told about by identifier needs to see
	wlr_ext_foreign_toplevel_handle_v1_destroy(client->capture_handle);
	client->capture_handle = NULL;
}

/* A program asked for a source for a window it knows by identifier: the source
 * renders that window's node. The request is answered in place, so a program
 * that gets here and finds no window gets an inert source and an error of its
 * own, never a compositor that says nothing. */
static void handle_capture_request(struct wl_listener *listener, void *data) {
	struct capture *capture = wl_container_of(listener, capture,
		capture_request);
	struct wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request_event *request =
		data;
	struct client *client = request->toplevel_handle->data;
	struct wlr_ext_image_capture_source_v1 *source = NULL;

	if (client != NULL) {
		// The session's own resolution for a window's picture: 0 is the
		// window's size, which is what a screenshot wants, and a smaller
		// number is a recorder paying less per window
		double scale = capture->wm->config.capture_scale;
		source = wlr_ext_image_capture_source_v1_create_with_scene_node(
			&client->group->node,
			wl_display_get_event_loop(capture->wm->display),
			capture->wm->allocator, capture->wm->renderer,
			scale > 0.0 ? scale : 1.0);
	}
	if (source != NULL) {
		// Takes the source: from here it is destroyed with the resource, or
		// with the node it renders
		wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request_accept(
			request, source);
		return;
	}
	wlr_log(WLR_ERROR, "wet: cannot create a capture source for a window");
	// An inert source, which is what the protocol asks for when the compositor
	// has nothing to photograph: the program gets its object and its own error
	wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request_accept(
		request, NULL);
}

/* A program asked for a source for an output: the source is the output's own
 * buffer, which is the picture the compositor drew — the effects included, since
 * the scene renders into it — and the pointer on top when the program asks for
 * it. This is the answer wlroots gave by itself before
 * `ext_image_capture_source_v1`'s `capture_request`, and the one any compositor
 * gets by accepting the raw output source: a scene-graph source would be the
 * other answer, and it is a thing to choose when there is a reason to */
static void handle_output_capture_request(struct wl_listener *listener,
		void *data) {
	struct capture *capture = wl_container_of(listener, capture,
		output_capture_request);
	struct wlr_ext_output_image_capture_source_manager_v1_request_event *request =
		data;
	struct wlr_ext_image_capture_source_v1 *source =
		wlr_ext_image_capture_source_v1_create_with_raw_output(request->output);
	wlr_ext_output_image_capture_source_manager_v1_request_accept(request,
		source);
}

bool capture_init(struct wm *wm) {
	wm->capture.wm = wm;

	if (wlr_ext_image_copy_capture_manager_v1_create(wm->display, 1) == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create ext-image-copy-capture");
		return false;
	}
	// The two sources: an output, for a screenshot of a screen, and a window,
	// for a screenshot of a window. Neither is much without the other; the
	// manager they feed is the one above
	wm->capture.outputs = wlr_ext_output_image_capture_source_manager_v1_create(
		wm->display, 1);
	if (wm->capture.outputs == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the output capture source");
		return false;
	}
	// The request has to be answered in place, and with the source the
	// compositor chose: nothing is created for the client until this says so
	wm->capture.output_capture_request.notify = handle_output_capture_request;
	wl_signal_add(&wm->capture.outputs->events.capture_request,
		&wm->capture.output_capture_request);
	wm->capture.toplevels =
		wlr_ext_foreign_toplevel_image_capture_source_manager_v1_create(
			wm->display, 1);
	if (wm->capture.toplevels == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the toplevel capture source");
		return false;
	}
	wm->capture.capture_request.notify = handle_capture_request;
	wl_signal_add(&wm->capture.toplevels->events.capture_request,
		&wm->capture.capture_request);

	wm->capture.list = wlr_ext_foreign_toplevel_list_v1_create(wm->display, 1);
	if (wm->capture.list == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create ext-foreign-toplevel-list");
		return false;
	}
	return true;
}
