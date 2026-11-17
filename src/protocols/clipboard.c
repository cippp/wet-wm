/*
 * The clipboard: what a copy puts somewhere and a paste reads back.
 *
 * Two selections, two protocols:
 *
 * - wl_data_device_manager: Ctrl+C and Ctrl+V, and the drag and drop that
 *   travels on the same objects. Every toolkit binds it before it starts, so a
 *   compositor without it is not one a program can run on; the global alone is
 *   not enough, though, and that was the state here.
 * - wp_primary_selection: the middle button's paste, which is set by selecting
 *   text rather than by copying it. foot asks for it before it draws anything
 *   and says so in its log when it is missing ("compositor does not implement
 *   the primary selection interface").
 *
 * wlroots turns a client's `set_selection` into a request on the seat and leaves
 * the answer to the compositor: the source is kept only when someone calls
 * wlr_seat_set_selection(), and nobody did. A client could copy and no paste
 * anywhere would ever see it — a clipboard that exists only in the client's
 * belief. The two listeners below are that answer, and the policy is the
 * protocol's own: the client with the keyboard selects, the seat holds it, and
 * a paste reads it from the seat. There is no question here about who may copy.
 */
#include "../wm.h"

#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_primary_selection_v1.h>

#include "protocols.h"

/* The request passed wlroots' serial check before it was emitted, so what is
 * left is to take it: the seat's selection becomes the client's source, and the
 * seat tells whoever holds the focus next. */
static void handle_request_set_selection(struct wl_listener *listener,
		void *data) {
	struct clipboard *clipboard = wl_container_of(listener, clipboard,
		request_selection);
	struct wlr_seat_request_set_selection_event *event = data;

	wlr_seat_set_selection(clipboard->seat, event->source, event->serial);
}

static void handle_request_set_primary_selection(struct wl_listener *listener,
		void *data) {
	struct clipboard *clipboard = wl_container_of(listener, clipboard,
		request_primary_selection);
	struct wlr_seat_request_set_primary_selection_event *event = data;

	wlr_seat_set_primary_selection(clipboard->seat, event->source,
		event->serial);
}

bool clipboard_init(struct wm *wm) {
	if (wlr_data_device_manager_create(wm->display) == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create wl_data_device_manager");
		return false;
	}
	if (wlr_primary_selection_v1_device_manager_create(wm->display) == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create the primary selection");
		return false;
	}
	if (wlr_data_control_manager_v1_create(wm->display) == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create wlr_data_control");
		return false;
	}

	wm->clipboard.seat = wm->seat;
	wm->clipboard.request_selection.notify = handle_request_set_selection;
	wl_signal_add(&wm->seat->events.request_set_selection,
		&wm->clipboard.request_selection);
	wm->clipboard.request_primary_selection.notify =
		handle_request_set_primary_selection;
	wl_signal_add(&wm->seat->events.request_set_primary_selection,
		&wm->clipboard.request_primary_selection);
	wm->clipboard.started = true;
	return true;
}
