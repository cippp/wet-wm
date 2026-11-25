/* `monocle`: dwl's monocle(), moved here from wm.c unchanged. */

#include "layout/layout.h"

void layout_monocle(struct wm *wm, struct output *output) {
	struct wlr_box box = layout_box(wm, output);
	if (box.width <= 0 || box.height <= 0) {
		return;
	}
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		// What is on screen, in the layout and placed: a window waiting for
		// the title that its rules ask about is a float until it gives one
		if (!client_visible(wm, client) || client->floating
				|| client->rules_wait
				|| client->state != WINDOW_NORMAL
				|| output_of_client(wm, client) != output) {
			continue;
		}
		client_place_tile(wm, client, box);
	}
}
