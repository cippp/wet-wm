/* `deck`: the master column, and the rest as a deck of cards.
 *
 * The master area is `tile`'s — `nmaster` windows at `mfact` of the width, and
 * the ones after them are cards: every card is the whole area beside the master,
 * stepped down-right, and each one is made smaller by the step the card behind it
 * takes. So the first card is the largest and fully visible, the last is the
 * smallest and on top of nobody, and every card shows its top-left corner — which
 * is what makes a deck of five a deck of five and not a heap of one. The cards
 * keep the list's order, like every other layout here.
 *
 * The step is fixed at 32 px rather than an option: it is the smallest step that
 * still shows a border and a title bar's corner on a 1080p screen, and a new
 * config line is a promise about how the layout looks that nobody has asked for
 * yet. A stack area too small for the steps gives every card the whole area,
 * which is `monocle` of the stack.
 */

#include "layout/layout.h"

#define DECK_STEP 32

void layout_deck(struct wm *wm, struct output *output) {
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

	// The master column, exactly as `tile` gives it
	struct workspace *workspace = current_workspace(wm);
	int masters = workspace->nmaster;
	if (masters > count) {
		masters = count;
	}
	int gap = count > 1 ? wm->gaps : 0;
	int master_width = masters == 0 ? 0
		: (count > masters ? (int)(box.width * workspace->mfact) : box.width);
	int master_y = 0;

	int cards = count - masters;
	int step = DECK_STEP;
	// A card behind another one gives up the steps of all of them: the deck
	// has to fit in the area it is a deck of
	if (cards > 1) {
		int room = (box.width - master_width < box.height
			? box.width - master_width : box.height) / (cards - 1);
		if (step > room) {
			step = room > 0 ? room : 0;
		}
	}
	struct wlr_box deck = {
		.x = box.x + master_width,
		.y = box.y,
		.width = box.width - master_width,
		.height = box.height,
	};
	// The gap the master column leaves, and the gap between two cards
	if (masters > 0 && cards > 0) {
		deck.x += gap;
		deck.width -= gap;
	}
	int card_size = cards > 1 ? (cards - 1) * step : 0;

	int index = 0;
	wl_list_for_each(client, &wm->clients, link) {
		if (!client_visible(wm, client) || client->floating
				|| client->rules_wait
				|| client->state != WINDOW_NORMAL
				|| output_of_client(wm, client) != output) {
			continue;
		}
		if (index < masters) {
			struct wlr_box master = {
				.x = box.x,
				.y = box.y + master_y,
				.width = count > masters ? master_width - gap : box.width,
				.height = layout_share(box.height, gap, masters, index),
			};
			client_place_tile(wm, client, master);
			master_y += master.height + gap;
		} else {
			int card = index - masters;
			struct wlr_box slot = {
				.x = deck.x + card * step,
				.y = deck.y + card * step,
				.width = deck.width - card_size,
				.height = deck.height - card_size,
			};
			client_place_tile(wm, client, slot);
		}
		index++;
	}
}
