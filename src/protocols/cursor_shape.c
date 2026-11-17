/*
 * cursor-shape-v1: a client asks for the pointer to look like something.
 *
 * Without the global every toolkit draws its own cursors, which is what foot
 * says in its log ("compositor does not implement server-side cursors, falling
 * back to client-side cursors") — a fallback that works and that a person reads
 * as a cursor jumping between two sizes as the pointer crosses windows. With it,
 * the shape is a name (text, hand, resize edges) and the compositor's theme
 * draws it, so every window's cursor is the same one.
 *
 * The event carries the seat client that asked, and only the one the pointer is
 * over may change the cursor: a client that is not under the pointer is not
 * whose cursor this is, and letting it through would leave the shape of a window
 * the pointer has already left. headless sessions have no cursor at all (the
 * fixture draws nothing), so there is nothing to set there.
 */
#include "../wm.h"

#include <wlr/types/wlr_cursor_shape_v1.h>

#include "protocols.h"

static void handle_request_set_shape(struct wl_listener *listener, void *data) {
	struct cursor_shape *cursor_shape = wl_container_of(listener, cursor_shape,
		request_set_shape);
	struct wlr_cursor_shape_manager_v1_request_set_shape_event *event = data;
	struct wm *wm = cursor_shape->wm;

	if (wm->cursor == NULL || wm->cursor_mgr == NULL) {
		return;
	}
	if (event->seat_client != wm->seat->pointer_state.focused_client) {
		wlr_log(WLR_DEBUG, "umbrella: cursor shape from a client with no "
			"pointer focus");
		return;
	}
	const char *name = wlr_cursor_shape_v1_name(event->shape);
	if (name == NULL) {
		return;
	}
	wlr_log(WLR_DEBUG, "umbrella: cursor shape %s", name);
	wlr_cursor_set_xcursor(wm->cursor, wm->cursor_mgr, name);
}

bool cursor_shape_init(struct wm *wm) {
	wm->cursor_shape.manager = wlr_cursor_shape_manager_v1_create(wm->display,
		1);
	if (wm->cursor_shape.manager == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create cursor-shape");
		return false;
	}
	wm->cursor_shape.wm = wm;
	wm->cursor_shape.request_set_shape.notify = handle_request_set_shape;
	wl_signal_add(&wm->cursor_shape.manager->events.request_set_shape,
		&wm->cursor_shape.request_set_shape);
	return true;
}
