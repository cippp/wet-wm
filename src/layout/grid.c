/* `grid`: equal cells, filled left to right and top to bottom.
 *
 * The shape is the square root of the count, rounded up: two windows are two
 * cells side by side, four are a square, five are three columns with the last
 * row only as full as it is. The cells are shared the way a stack's rows are
 * (`layout_share()`), so the last column and the last row end at the output's
 * edge instead of leaving a line of backdrop.
 */

#include "layout/layout.h"

/* The smallest square whose side is at least the count, without a float square
 * root: 1, 2, 3, 4 -> 1, 2, 2, 2, 5..9 -> 3. */
static int grid_columns(int count) {
	int columns = 1;
	while (columns * columns < count) {
		columns++;
	}
	return columns;
}

void layout_grid(struct wm *wm, struct output *output) {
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

	int columns = grid_columns(count);
	int rows = (count + columns - 1) / columns;
	// One gap between two cells, as the tiling has it, and none around one
	int gap = wm->gaps;
	int x = 0, y = 0;
	int index = 0;
	wl_list_for_each(client, &wm->clients, link) {
		if (!client_visible(wm, client) || client->floating
				|| client->rules_wait
				|| client->state != WINDOW_NORMAL
				|| output_of_client(wm, client) != output) {
			continue;
		}
		int column = index % columns;
		int row = index / columns;
		struct wlr_box cell = {
			.x = box.x + x,
			.y = box.y + y,
			.width = layout_share(box.width, gap, columns, column),
			.height = layout_share(box.height, gap, rows, row),
		};
		client_place_tile(wm, client, cell);
		index++;
		x += cell.width + gap;
		if (column == columns - 1) {
			x = 0;
			y += cell.height + gap;
		}
	}
}
