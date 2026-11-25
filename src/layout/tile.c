/* `tile`: dwl's master column and stack, moved here from wm.c unchanged. */

#include "layout/layout.h"

void layout_tile(struct wm *wm, struct output *output) {
	struct wlr_box box = layout_box(wm, output);
	if (box.width <= 0 || box.height <= 0) {
		return;
	}

	struct client *client;
	int count = 0;
	wl_list_for_each(client, &wm->clients, link) {
		if (client_visible(wm, client) && !client->floating
				&& !client->rules_wait
				&& client->state == WINDOW_NORMAL
				&& output_of_client(wm, client) == output) {
			count++;
		}
	}
	if (count == 0) {
		return;
	}

	// The list is newest first, so the window that just arrived is the master,
	// and the gap between two tiles is dwl's `gaps` (none when there is nothing
	// to put a gap against). dwl's `nmaster` and `mfact`: the column holds that
	// many windows, and its width is `mfact` of the output's — only when there
	// is a stack to give the rest to, which is dwl's rule as well
	struct workspace *workspace = current_workspace(wm);
	int masters = workspace->nmaster;
	if (masters > count) {
		masters = count;
	}
	int gap = count > 1 ? wm->gaps : 0;
	int master_width = masters == 0 ? 0
		: (count > masters ? (int)(box.width * workspace->mfact) : box.width);
	int master_y = 0;
	int stacked_y = 0;
	int index = 0;
	wl_list_for_each(client, &wm->clients, link) {
		// What is on screen: a window on another workspace is in no column,
		// and giving it a tile would shift every index after it
		if (!client_visible(wm, client) || client->floating
				|| client->rules_wait
				|| client->state != WINDOW_NORMAL
				|| output_of_client(wm, client) != output) {
			continue;
		}
		struct wlr_box tile = {
			.x = box.x, .y = box.y,
			.width = box.width, .height = box.height,
		};
		if (index < masters) {
			tile.height = layout_share(box.height, gap, masters, index);
			tile.y = box.y + master_y;
			// Only the column that has a stack beside it leaves the gap
			tile.width = count > masters ? master_width - gap : box.width;
			master_y += tile.height + gap;
		} else {
			int rows = count - masters;
			int row = index - masters;
			tile.x = box.x + master_width;
			tile.width = box.width - master_width;
			tile.height = layout_share(box.height, gap, rows, row);
			tile.y = box.y + stacked_y;
			stacked_y += tile.height + gap;
		}
		client_place_tile(wm, client, tile);
		index++;
	}
}
