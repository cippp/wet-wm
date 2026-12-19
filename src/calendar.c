/*
 * The calendar the clock's slot opens: the month the WM is in, drawn by the cast
 * as one plate of the WM's own above the bar.
 *
 * It is a tree of the scene and not a client, the same way the notification plate
 * is: no surface, no rule, no seat — a press inside it has nothing to do and a
 * press outside puts it away. The days are the machine's local time at the
 * moment it opens, so the popup says what `date` would say and is a calendar
 * rather than another command whose output a file has to phrase.
 *
 * A cell is as wide as the font is tall plus a gap: the labels are three letters
 * and a number, so the cells are square enough for any font and the popup does
 * not depend on `icon_size`. Six week rows are always drawn, so a five-week
 * month is a shorter calendar in the same box and not one that moves the next
 * time it is opened.
 */
#include "calendar.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include <wlr/types/wlr_scene.h>
#include <wlr/util/box.h>
#include <wlr/util/log.h>

#include "history.h"
#include "text.h"
#include "wm.h"

/* The plate's margin around the grid, the air under a cell's line, and the gap
 * between the bar and the popup */
#define CALENDAR_PAD 10
#define CALENDAR_CELL_GAP 8
#define CALENDAR_GAP 6
/* The header, the weekdays and six weeks */
#define CALENDAR_ROWS 8
#define CALENDAR_COLS 7

static const char *const calendar_months[12] = {
	"January", "February", "March", "April", "May", "June", "July", "August",
	"September", "October", "November", "December",
};

/* Monday first: the week starts on Monday in a calendar drawn by a person who
 * reads ISO dates, and `tm_wday` counts from Sunday */
static const char *const calendar_weekdays[CALENDAR_COLS] = {
	"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun",
};

static int calendar_cell(const struct wm *wm) {
	int line = text_height(text_font(wm->config.font));
	// A build with no font has no line height, and nothing to centre
	return line > 0 ? line + CALENDAR_CELL_GAP : 0;
}

static int calendar_width(const struct wm *wm) {
	return CALENDAR_COLS * calendar_cell(wm) + 2 * CALENDAR_PAD;
}

static int calendar_height(const struct wm *wm) {
	return CALENDAR_ROWS * calendar_cell(wm) + 2 * CALENDAR_PAD;
}

static int calendar_days(int year, int month) {
	static const int days[12] = {
		31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31,
	};
	if (month != 1) {
		return days[month];
	}
	bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
	return leap ? 29 : 28;
}

/* Where the plate goes: centred on the slot it hangs from, above a bar at the
 * bottom and below one at the top, and against the screen's edge when the screen
 * is too small for where the slot is */
static void calendar_box(const struct wm *wm, const struct output *output,
		const struct wlr_box *anchor, struct wlr_box *box) {
	box->width = calendar_width(wm);
	box->height = calendar_height(wm);
	box->x = anchor->x + (anchor->width - box->width) / 2;
	int left = output->box.x;
	int right = output->box.x + output->box.width;
	if (box->x < left) {
		box->x = left;
	}
	if (box->x + box->width > right) {
		box->x = right - box->width;
	}
	if (wm->config.infobar_position == BAR_POSITION_BOTTOM) {
		box->y = anchor->y - box->height - CALENDAR_GAP;
	} else {
		box->y = anchor->y + anchor->height + CALENDAR_GAP;
	}
	int top = output->box.y;
	int bottom = output->box.y + output->box.height;
	if (box->y < top) {
		box->y = top;
	}
	if (box->y + box->height > bottom) {
		box->y = bottom - box->height;
	}
}

/* One line of text centred in a box: the calendar's labels are cells and its
 * header is the whole grid, and both are centred the same way. NULL when there is
 * nothing to draw — the caller then throws the popup away */
static struct wlr_scene_buffer *calendar_line(struct wm *wm,
		struct wlr_scene_tree *tree, const char *text, uint32_t color,
		int x, int width, int y, int height) {
	struct wlr_buffer *buffer = text_draw(text_font(wm->config.font), text,
		color, 0x00000000, 0, width);
	if (buffer == NULL) {
		return NULL;
	}
	struct wlr_scene_buffer *node = wlr_scene_buffer_create(tree, buffer);
	if (node == NULL) {
		wlr_buffer_drop(buffer);
		return NULL;
	}
	int text_width = (int)buffer->width;
	int text_height = (int)buffer->height;
	wlr_buffer_drop(buffer);
	wlr_scene_node_set_position(&node->node, x + (width - text_width) / 2,
		y + (height - text_height) / 2);
	return node;
}

void calendar_close(struct wm *wm) {
	if (wm->calendar.tree != NULL) {
		wlr_scene_node_destroy(&wm->calendar.tree->node);
		wm->calendar.tree = NULL;
	}
	wm->calendar.open = false;
}

static bool calendar_open(struct wm *wm, const struct output *output,
		const struct wlr_box *anchor) {
	if (calendar_cell(wm) <= 0) {
		return false;
	}
	time_t now = time(NULL);
	struct tm local;
	if (localtime_r(&now, &local) == NULL) {
		return false;
	}
	// The first of the month, to know which weekday it is: `mktime()` is what
	// fills `tm_wday` for a date no clock goes through
	struct tm first = local;
	first.tm_mday = 1;
	first.tm_hour = 12;
	first.tm_min = 0;
	first.tm_sec = 0;
	first.tm_isdst = -1;
	if (mktime(&first) == (time_t)-1) {
		return false;
	}
	int month = local.tm_mon;
	int year = local.tm_year + 1900;
	int lead = (first.tm_wday + 6) % 7;
	int days = calendar_days(year, month);

	struct wlr_box box;
	calendar_box(wm, output, anchor, &box);
	struct wlr_scene_tree *tree = wlr_scene_tree_create(&wm->scene->tree);
	if (tree == NULL) {
		return false;
	}
	float plate_color[4];
	color_rgba(wm->config.infobar_color, plate_color);
	struct wlr_scene_rect *plate = wlr_scene_rect_create(tree, box.width,
		box.height, plate_color);
	if (plate == NULL) {
		wlr_scene_node_destroy(&tree->node);
		return false;
	}
	// The plate's corners are the bar's, which are the windows'
	if (!fx_corner_radii_is_empty(&wm->corner_radii)) {
		wlr_scene_rect_set_corner_radii(plate, wm->corner_radii);
	}
	wlr_scene_node_set_position(&plate->node, box.x, box.y);

	int cell = calendar_cell(wm);
	int grid_x = box.x + CALENDAR_PAD;
	int grid_width = CALENDAR_COLS * cell;
	uint32_t ink = wm->config.notify_text_color;

	char title[64];
	snprintf(title, sizeof(title), "%s %d", calendar_months[month], year);
	if (calendar_line(wm, tree, title, ink, grid_x, grid_width, box.y
				+ CALENDAR_PAD, cell) == NULL) {
		wlr_scene_node_destroy(&tree->node);
		return false;
	}
	for (int i = 0; i < CALENDAR_COLS; i++) {
		if (calendar_line(wm, tree, calendar_weekdays[i], ink,
					grid_x + i * cell, cell, box.y + CALENDAR_PAD
					+ cell, cell) == NULL) {
			wlr_scene_node_destroy(&tree->node);
			return false;
		}
	}
	for (int day = 1; day <= days; day++) {
		int slot = lead + day - 1;
		int row = 2 + slot / CALENDAR_COLS;
		int column = slot % CALENDAR_COLS;
		char number[16];
		snprintf(number, sizeof(number), "%d", day);
		uint32_t color = day == local.tm_mday
			? wm->config.notify_critical_color : ink;
		if (calendar_line(wm, tree, number, color, grid_x + column * cell,
					cell, box.y + CALENDAR_PAD + row * cell,
					cell) == NULL) {
			wlr_scene_node_destroy(&tree->node);
			return false;
		}
	}
	wm->calendar.tree = tree;
	wm->calendar.box = box;
	wm->calendar.month = month;
	wm->calendar.year = year;
	wm->calendar.open = true;
	wlr_scene_node_raise_to_top(&tree->node);
	wlr_log(WLR_DEBUG, "wet: calendar %s %d", calendar_months[month], year);
	return true;
}

void calendar_toggle(struct wm *wm, struct output *output,
		const struct wlr_box *anchor) {
	// A press on the module while it is up is the press that puts it away:
	// one press, one answer
	if (wm->calendar.open) {
		calendar_close(wm);
		return;
	}
	// The notification list is the other popup in the same place: one at a time
	history_close(wm);
	calendar_open(wm, output, anchor);
}

bool calendar_click(struct wm *wm, double x, double y) {
	if (!wm->calendar.open) {
		return false;
	}
	if (!wlr_box_contains_point(&wm->calendar.box, x, y)) {
		calendar_close(wm);
	}
	return true;
}
