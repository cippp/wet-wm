/*
 * text-input-v3: the seat tells a client's input fields where the keyboard is.
 *
 * A text input is the client's half of an input method: the field announces
 * itself, says what it is (a hint and a purpose), where the cursor is and what
 * text is around it, and the compositor hands that to an input method, which
 * answers with a preedit string and a committed one. The two halves are two
 * protocols — a client speaks text-input-v3, an input method speaks
 * input-method-v2 — and this compositor has neither an input method to run nor
 * a way to compose: there is no daemon to talk to, so nothing composes and
 * typing is the keyboard's own business.
 *
 * What is here is the part that has an answer. The manager exists, so a client
 * binds it instead of warning that IME is disabled (foot says so in its log),
 * and the focused surface is told to the text inputs that own it: enter for the
 * window with the focus, leave for everything else. Without that a client keeps
 * an input enabled for a window the keyboard left, and a future input method
 * would have two fields to type into. `enabled` is not sent for any of them: it
 * is the compositor's word that an input method is serving the field, and there
 * is none.
 */
#include "../wm.h"

#include <wlr/types/wlr_text_input_v3.h>

#include "protocols.h"

/* The client a surface belongs to, for the text input ownership check below. */
static struct wl_client *surface_client(struct wlr_surface *surface) {
	if (surface == NULL || surface->resource == NULL) {
		return NULL;
	}
	return wl_resource_get_client(surface->resource);
}

/* Which surface the seat's text inputs are on: the window with the focus, or
 * none at all. Called from wm_set_focus(), the one place the focus moves. */
void text_input_set_focus(struct wm *wm, struct wlr_surface *surface) {
	if (wm->text_input.manager == NULL) {
		return;
	}
	struct wl_client *owner = surface_client(surface);
	struct wlr_text_input_v3 *input;
	wl_list_for_each(input, &wm->text_input.manager->text_inputs, link) {
		if (input->seat != wm->seat) {
			// Another seat's field: not this keyboard's to go to
			continue;
		}
		// Only the client that owns the surface is told about it: a text
		// input belongs to one client, and a surface of another client's is
		// not a field it has
		bool owns = surface != NULL && owner != NULL
			&& wl_resource_get_client(input->resource) == owner;
		if (owns && input->focused_surface == surface) {
			continue;
		}
		if (owns) {
			// A client can have several surfaces (two windows of one
			// program), and its field has to leave the one it was on
			// before it enters the next: send_enter() asserts it has
			// none.
			if (input->focused_surface != NULL) {
				wlr_text_input_v3_send_leave(input);
			}
			wlr_text_input_v3_send_enter(input, surface);
		} else if (input->focused_surface != NULL) {
			wlr_text_input_v3_send_leave(input);
		}
	}
}

bool text_input_init(struct wm *wm) {
	wm->text_input.manager = wlr_text_input_manager_v3_create(wm->display);
	if (wm->text_input.manager == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create text-input-v3");
		return false;
	}
	return true;
}
