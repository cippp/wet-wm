/*
 * The notification list: see history.h for what it is and why it is in memory.
 *
 * It is the calendar's sibling — a tree of the WM's own above the bar, no
 * surface, no seat, no focus — with one row per message. The rows have no action:
 * a press inside the popup does nothing and a press outside puts it away, which
 * is the calendar's rule and the reason this needs no buttons of its own.
 */
#include "history.h"

#include <stdio.h>
#include <string.h>

#include <wlr/types/wlr_scene.h>
#include <wlr/util/box.h>
#include <wlr/util/log.h>

#include "calendar.h"
#include "infobar.h"
#include "text.h"
#include "wm.h"

/* The plate's margin around the rows, the air under a row's line, the gap
 * between the badge and the popup, and how near the screen's edge it may come */
#define HISTORY_PAD 10
#define HISTORY_ROW_GAP 6
#define HISTORY_GAP 6
#define HISTORY_MARGIN 16
/* A row is a message on one line, and this is the widest the popup gets: a
 * notification is read, not studied, and a plate across the screen is wallpaper
 * with text on it */
#define HISTORY_WIDTH 460

static void history_destroy(struct wm *wm) {
	if (wm->history.tree != NULL) {
		wlr_scene_node_destroy(&wm->history.tree->node);
		wm->history.tree = NULL;
	}
	wm->history.open = false;
}

void history_close(struct wm *wm) {
	history_destroy(wm);
}

/* The line height of a row, gap included: 0 in a build with no font, and the
 * popup then draws nothing */
static int history_row_height(const struct wm *wm) {
	int line = text_height(text_font(wm->config.font));
	return line > 0 ? line + HISTORY_ROW_GAP : 0;
}

/* The `i`-th message in the order the list shows them: 0 is the newest, which is
 * the last one written into the ring */
static const struct history_entry *history_newest(const struct wm *wm, int i) {
	int index = (wm->history.first + wm->history.count - 1 - i
		+ 2 * NOTIFY_HISTORY) % NOTIFY_HISTORY;
	return &wm->history.entry[index];
}

static int history_line(char *out, size_t size,
		const struct history_entry *entry) {
	const char *app = entry->app[0] != '\0' ? entry->app : "notification";
	if (entry->text[0] == '\0') {
		return snprintf(out, size, "%s", app);
	}
	return snprintf(out, size, "%s: %s", app, entry->text);
}

/* The popup from the boxes it was opened with. Nothing when there is nothing to
 * list — a press that finds an empty list draws no plate at all — or when the
 * screen is too small for one row */
static void history_build(struct wm *wm) {
	history_destroy(wm);
	if (wm->history.count == 0) {
		return;
	}
	int row = history_row_height(wm);
	if (row <= 0) {
		wlr_log(WLR_ERROR, "wet: no font, so the notification list draws "
			"nothing");
		return;
	}
	const struct wlr_box *screen = &wm->history.screen;
	const struct wlr_box *anchor = &wm->history.anchor;
	int width = screen->width - 2 * HISTORY_MARGIN;
	if (width > HISTORY_WIDTH) {
		width = HISTORY_WIDTH;
	}
	if (width <= 0) {
		return;
	}
	// As many rows as the screen holds, the newest first: a list that runs off
	// the screen is a list whose oldest rows nobody can read
	int rows = (screen->height - 2 * HISTORY_MARGIN - 2 * HISTORY_PAD) / row;
	if (rows > wm->history.count) {
		rows = wm->history.count;
	}
	if (rows < 1) {
		wlr_log(WLR_ERROR, "wet: no room on %dx%d for the notification list",
			screen->width, screen->height);
		return;
	}

	struct wlr_box box;
	box.width = width;
	box.height = rows * row + 2 * HISTORY_PAD;
	box.x = anchor->x + (anchor->width - box.width) / 2;
	if (box.x < screen->x) {
		box.x = screen->x;
	}
	if (box.x + box.width > screen->x + screen->width) {
		box.x = screen->x + screen->width - box.width;
	}
	if (wm->config.infobar_position == BAR_POSITION_BOTTOM) {
		box.y = anchor->y - box.height - HISTORY_GAP;
	} else {
		box.y = anchor->y + anchor->height + HISTORY_GAP;
	}
	if (box.y < screen->y) {
		box.y = screen->y;
	}
	if (box.y + box.height > screen->y + screen->height) {
		box.y = screen->y + screen->height - box.height;
	}

	struct wlr_scene_tree *tree = wlr_scene_tree_create(&wm->scene->tree);
	if (tree == NULL) {
		return;
	}
	float colour[4];
	color_rgba(wm->config.infobar_color, colour);
	struct wlr_scene_rect *plate = wlr_scene_rect_create(tree, box.width,
		box.height, colour);
	if (plate == NULL) {
		wlr_scene_node_destroy(&tree->node);
		return;
	}
	wlr_scene_node_set_position(&plate->node, box.x, box.y);
	// The plate's corners are the windows' and the two bars', one `radius`
	if (!fx_corner_radii_is_empty(&wm->corner_radii)) {
		wlr_scene_rect_set_corner_radii(plate, wm->corner_radii);
	}
	for (int i = 0; i < rows; i++) {
		const struct history_entry *entry = history_newest(wm, i);
		char line[NOTIFY_HISTORY_APP + NOTIFY_HISTORY_TEXT + 4];
		history_line(line, sizeof(line), entry);
		// A critical message keeps its colour, so a row says how urgent it was
		// without a second mark
		uint32_t ink = entry->urgency >= 2
			? wm->config.notify_critical_color
			: wm->config.notify_text_color;
		struct wlr_buffer *buffer = text_draw(text_font(wm->config.font),
			line, ink, 0x00000000, 0, width - 2 * HISTORY_PAD);
		struct wlr_scene_buffer *node = buffer != NULL
			? wlr_scene_buffer_create(tree, buffer) : NULL;
		if (buffer != NULL) {
			wlr_buffer_drop(buffer);
		}
		if (node == NULL) {
			wlr_scene_node_destroy(&tree->node);
			return;
		}
		wlr_scene_node_set_position(&node->node, box.x + HISTORY_PAD,
			box.y + HISTORY_PAD + i * row);
	}
	wm->history.tree = tree;
	wm->history.box = box;
	wm->history.open = true;
	wlr_scene_node_raise_to_top(&tree->node);
	wlr_log(WLR_DEBUG, "wet: notification list, %d of %d", rows,
		wm->history.count);
}

void history_record(struct wm *wm) {
	if (!wm->notify.record) {
		return;
	}
	wm->notify.record = false;
	if (wm->notify.message[0] == '\0') {
		return;
	}
	struct history_entry *entry;
	if (wm->history.count < NOTIFY_HISTORY) {
		entry = &wm->history.entry[wm->history.count++];
	} else {
		entry = &wm->history.entry[wm->history.first];
		wm->history.first = (wm->history.first + 1) % NOTIFY_HISTORY;
	}
	snprintf(entry->app, sizeof(entry->app), "%s", wm->notify.app);
	snprintf(entry->text, sizeof(entry->text), "%s", wm->notify.message);
	entry->urgency = wm->notify.urgency;
	// The badge says "since you last looked": a message that arrives while the
	// list is open is being read, and the open list gets its row instead
	if (wm->history.open) {
		history_build(wm);
	} else {
		wm->history.unseen = true;
		if (entry->urgency >= 2) {
			wm->history.unseen_critical = true;
		}
	}
	infobar_history(wm);
}

void history_toggle(struct wm *wm, struct output *output,
		const struct wlr_box *anchor) {
	if (wm->history.open) {
		history_close(wm);
		return;
	}
	// Seen: the badge goes dim on the way in, whether or not there is a row to
	// draw. The calendar and the list are the same popup position and the same
	// press, so one at a time
	wm->history.unseen = false;
	wm->history.unseen_critical = false;
	wm->history.anchor = *anchor;
	wm->history.screen = output->box;
	calendar_close(wm);
	history_build(wm);
	infobar_history(wm);
}

bool history_click(struct wm *wm, double x, double y) {
	if (!wm->history.open) {
		return false;
	}
	if (!wlr_box_contains_point(&wm->history.box, x, y)) {
		history_close(wm);
	}
	return true;
}
