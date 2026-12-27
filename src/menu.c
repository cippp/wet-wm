/*
 * The launcher's menu: a plate with a field and the names of the desktop's
 * entries, filtered as they are typed — the launcher bar's idea, with a keyboard
 * instead of a strip of icons.
 *
 * A plate of the WM's own and not a client, the calendar's sibling: no surface,
 * no rule, no seat. It is above everything while it is open, it takes every key
 * (that is the whole of what opening a menu means), and a press outside it puts
 * it away. The pointer is not the pointer of a surface either: a motion over the
 * plate is read against the rows the plate draws, and the row under it is the row
 * with the band — the same one the arrow keys make, and the one a press runs. What it draws is `lib/menu`'s order over `lib/desktop`'s entries and
 * `text`'s lines, so the parts that can be wrong on their own have their own
 * tests.
 *
 * The entries are read once, when the plate opens: a `.desktop` file is a few
 * hundred bytes and a desktop has a few hundred of them, and a list that was read
 * again on every keystroke would be a list that stutters. The order is the score's
 * — see `lib/menu/menu.h` — with the names `menu_prefer` lists given a nudge at a
 * tie and first place while the field is empty.
 */
#include "menu.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <wayland-server-core.h>

#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/box.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>

#include "calendar.h"
#include "desktop.h"
#include "protocols/protocols.h"
#include "history.h"
#include "icon.h"
#include "menu_score.h"
#include "picture.h"
#include "text.h"
#include "wm.h"

/* The plate's margin, the air under a row's line, and the gap between the field
 * and the list */
#define MENU_PAD 8
#define MENU_ROW_GAP 6
#define MENU_GAP 6
/* The air between a row's picture and the name after it */
#define MENU_ICON_GAP 6
/* The cursor's blink, in ms: lit for the first half, dark for the second, and
 * reset to lit by every key — a terminal's cursor, because the field is one */
#define MENU_BLINK_ON 600
#define MENU_BLINK_OFF 400

static int menu_line(const struct wm *wm) {
	return text_height(text_font(wm->config.font));
}

/* A row's line: the text's line, or the picture when the file asks for one
 * taller than the text (`menu_icon`). Everything a row is measured with goes
 * through here, so a picture is never taller than the line it is drawn on — which
 * is what a path `Icon=` at 96 px used to be, over the row above and the row
 * below */
static int menu_row_line(const struct wm *wm) {
	int line = menu_line(wm);
	if (wm->config.menu_icon > line) {
		return wm->config.menu_icon;
	}
	return line;
}

/* A row is one line, always: every row is the same height, because the scroll and
 * the press read that height for every row, and the entry's kind (`GenericName`,
 * `Web Browser`) is written after its name on that same line. It used to be a
 * second line, and half the desktop's entries have no kind to put there: the rows
 * that had one were two lines and the rows around them carried an empty line, so
 * the list read as two lists that happened to be interleaved */
static int menu_row_height(const struct wm *wm) {
	int line = menu_row_line(wm);
	if (line <= 0) {
		return 0;
	}
	return line + MENU_ROW_GAP;
}

/* The ink of a row's second line: the plate showing through the ink, so the line
 * is read after the name and not beside it. Mixed here rather than drawn with an
 * alpha, because a scene buffer's colour is the whole line's. The result is
 * opaque: an alpha of 0 left in the high byte is not a dimmer line, it is a
 * foreground the Vulkan pass does not draw at all and the GLES2 one adds
 * unblended on top of the plate */
static uint32_t menu_dim_ink(const struct wm *wm) {
	uint32_t ink = wm->config.notify_text_color;
	uint32_t plate = wm->config.bar_color;
	uint32_t out = 0xff000000;
	for (int shift = 0; shift <= 16; shift += 8) {
		uint32_t a = ink >> shift & 0xff;
		uint32_t b = plate >> shift & 0xff;
		out |= (uint32_t)((a * 0.6 + b * 0.4) + 0.5) << shift;
	}
	return out;
}

/* A row's picture is as tall as the row's line: the row is the line's height and
 * not the icon's, so a theme with a 48 px icon does not make a 48 px row, and
 * every name is the same size beside the same-sized picture */
static int menu_icon_size(const struct wm *wm) {
	return menu_row_line(wm);
}

static int menu_rows_shown(const struct wm *wm) {
	int room = wm->config.menu_rows;
	if (room < 1) {
		room = 1;
	}
	return wm->menu.count < room ? wm->menu.count : room;
}

static int menu_width(const struct wm *wm, const struct output *output) {
	int width = output->box.width / 2;
	if (width < 320) {
		width = 320;
	}
	if (width > 640) {
		width = 640;
	}
	int limit = output->box.width - 2 * MENU_PAD;
	if (width > limit) {
		width = limit;
	}
	return width > 0 ? width : 0;
}

static int menu_height(const struct wm *wm) {
	return 2 * MENU_PAD + menu_line(wm) + MENU_GAP
		+ menu_rows_shown(wm) * menu_row_height(wm);
}

/* The plate's slide, as an offset above the place it comes to rest: it comes down
 * from the top edge of the screen over `animations[bar]` ms — the bar's own
 * length, because the menu is a plate that arrives the way the bar does — and the
 * curve is the clock's ease-out, so it lands without stopping dead. 0 when there
 * is nothing left to slide, which is what `animations = 0` is on every frame */
static int menu_slide_offset(struct wm *wm, const struct wlr_box *box) {
	struct menu *menu = &wm->menu;
	int duration = wm->animation_ms[ANIMATION_BAR];
	if (duration <= 0) {
		return 0;
	}
	double t = (double)(animation_now(wm) - menu->slide_since) / duration;
	if (t < 0) {
		t = 0;
	} else if (t > 1) {
		t = 1;
	}
	double curve = 1 - (1 - t) * (1 - t) * (1 - t);
	int travel = box->height + MENU_PAD;
	return (int)((1 - curve) * travel + 0.5);
}

/* Where the plate goes: centred across the screen, a quarter of the way down —
 * high enough to read without looking over the whole page, and not under the
 * pointer where the press that opened it left it. Kept inside the screen */
static void menu_box(const struct wm *wm, const struct output *output,
		struct wlr_box *box) {
	box->width = menu_width(wm, output);
	box->height = menu_height(wm);
	box->x = output->box.x + (output->box.width - box->width) / 2;
	box->y = output->box.y + output->box.height / 4;
	if (box->y + box->height > output->box.y + output->box.height) {
		box->y = output->box.y + output->box.height - box->height;
	}
	if (box->y < output->box.y) {
		box->y = output->box.y;
	}
}

/* A line as a node at `x`, `y`. The scene takes its own reference to the
 * buffer, so the one the line came in as goes either way */
static struct wlr_scene_buffer *menu_node(struct wlr_scene_tree *tree,
		struct wlr_buffer *buffer, int x, int y) {
	if (buffer == NULL) {
		return NULL;
	}
	struct wlr_scene_buffer *node = wlr_scene_buffer_create(tree, buffer);
	wlr_buffer_drop(buffer);
	if (node == NULL) {
		return NULL;
	}
	wlr_scene_node_set_position(&node->node, x, y);
	return node;
}

/* One line of text at `x`, `y`, cut at `width`: the field's line and a row's are
 * the same call, and the caller reads the buffer back for the width the cursor
 * goes after */
static struct wlr_scene_buffer *menu_text(struct wm *wm,
		struct wlr_scene_tree *tree, const char *text, uint32_t color, int x,
		int y, int width) {
	return menu_node(tree, text_draw(text_font(wm->config.font), text, color,
		0x00000000, 0, width), x, y);
}

/* The entries' pictures, one theme for as long as the plate is up: reading a
 * theme walks the data directories and every `index.theme` in the chain, which is
 * a price per open and not per row. A theme that cannot be read is a menu of
 * names — a launcher that refused to open over a missing theme would be worse
 * than one without pictures */
static void menu_theme_open(struct wm *wm) {
	struct menu *menu = &wm->menu;
	char name[ICON_THEME_MAX];
	wm_icon_theme_name(wm, name, sizeof(name));
	char err[ICON_MESSAGE_MAX] = "";
	menu->theme = calloc(1, sizeof(*menu->theme));
	menu->icon = calloc(DESKTOP_ENTRIES, sizeof(*menu->icon));
	menu->icon_tried = calloc(DESKTOP_ENTRIES, sizeof(*menu->icon_tried));
	if (menu->theme == NULL || menu->icon == NULL
			|| menu->icon_tried == NULL) {
		return;
	}
	if (!icon_theme_load(menu->theme, name, err, sizeof(err))) {
		wlr_log(WLR_INFO, "wet: the menu has no icon theme %s (%s)", name,
			err);
		free(menu->theme);
		menu->theme = NULL;
	}
}

/* The picture of the entry at `index`, looked up the first time the row is seen:
 * a menu of the desktop's programs is a few hundred lookups when it opens and a
 * few when it is typed in, so only the rows that are drawn are asked for. NULL
 * when the theme has no such picture, and the row is its name */
static struct wlr_buffer *menu_row_icon(struct wm *wm, int index) {
	struct menu *menu = &wm->menu;
	if (menu->theme == NULL || menu->icon == NULL || index < 0
			|| index >= menu->all_count) {
		return NULL;
	}
	if (!menu->icon_tried[index]) {
		menu->icon_tried[index] = true;
		const struct desktop_entry *entry = &menu->all[index];
		char name[ICON_NAME_MAX];
		snprintf(name, sizeof(name), "%s",
			entry->icon[0] != '\0' ? entry->icon : entry->id);
		char err[ICON_MESSAGE_MAX] = "";
		struct icon_image image;
		if (!icon_lookup(menu->theme, name, menu_icon_size(wm), &image,
				err, sizeof(err))) {
			wlr_log(WLR_DEBUG, "wet: the menu has no icon for %s (%s)",
				entry->id, err);
			return NULL;
		}
		// The pixels move into the buffer, so the lookup is paid once and
		// every frame of the plate draws the same picture: a PNG is installed
		// at the size the theme ships (96 px for a path `Icon=` like 0 A.D.'s)
		// and the scene scales it to the row
		menu->icon[index] = picture_buffer(&image);
		icon_image_fini(&image);
	}
	return menu->icon[index];
}

/* A row: the entry's picture, its name, and the entry's kind after the name in a
 * dimmer ink — all on one line, because a kind is a thing the row says about
 * itself and not a thing of its own. The line is the row, so a row with no
 * picture is a name at the same place as the ones with, and a row whose entry
 * has no kind is a name and nothing after it, which is not a gap */
static struct wlr_scene_buffer *menu_row(struct wm *wm,
		struct wlr_scene_tree *tree, int index, uint32_t color, int x, int y,
		int width) {
	const struct desktop_entry *entry = &wm->menu.all[index];
	int line = menu_line(wm);
	int row_line = menu_row_line(wm);
	int size = menu_icon_size(wm);
	struct wlr_buffer *picture = menu_row_icon(wm, index);
	int lead = 0;
	if (picture != NULL) {
		// The picture is a node of its own, scaled by the scene to the row's
		// line: the theme's size is the source's, and a picture taller than
		// the line would be a row taller than its slots
		struct wlr_scene_buffer *icon = wlr_scene_buffer_create(tree,
			picture);
		if (icon != NULL) {
			lead = size + MENU_ICON_GAP;
			wlr_scene_buffer_set_dest_size(icon, size, size);
			wlr_scene_node_set_position(&icon->node, x,
				y + (row_line - size) / 2);
		}
	}
	struct wlr_scene_buffer *node = menu_text(wm, tree, entry->name, color,
		x + lead, y + (row_line - line) / 2, width - lead);
	// The kind, after the name and on its line: the name's own width is what is
	// left of the row, and a kind too long for that is cut by the same width the
	// name is
	if (entry->generic[0] != '\0' && node != NULL) {
		int after = x + lead + (int)node->buffer->width + MENU_ICON_GAP;
		int room = width - (after - x);
		if (room > 0) {
			menu_text(wm, tree, entry->generic, menu_dim_ink(wm), after,
				y + (row_line - line) / 2, room);
		}
	}
	return node;
}

/* Is this entry one the config named? The names are `.desktop` ids, written the
 * way the bar writes them (`firefox`, not `firefox.desktop`) */
static int menu_preferred_index(struct wm *wm, const char *id) {
	for (int i = 0; i < wm->config.menu_prefer.count; i++) {
		const char *name = wm->config.menu_prefer.name[i];
		size_t len = strlen(name);
		const char *dot = strstr(name, ".desktop");
		if (dot != NULL) {
			len = (size_t)(dot - name);
		}
		if (strlen(id) == len && strncasecmp(id, name, len) == 0) {
			return i;
		}
	}
	return -1;
}

/* One entry's rank while the field has text: the score over the entry's name
 * and the fields a launcher also searches (GenericName, Keywords, the id), with
 * `menu_prefer` winning a tie only. 0 is no match. */
static int menu_entry_score(struct wm *wm, const struct desktop_entry *entry) {
	int score = menu_score_fields(wm->menu.typed, entry->name, entry->generic,
			entry->keywords, entry->id);
	if (score <= 1) {
		return 0;
	}
	return score * 2 + (menu_preferred_index(wm, entry->id) >= 0 ? 1 : 0);
}

/* The list, in the order it is drawn. Empty field: the names `menu_prefer` lists
 * first, in the order they are written, and then every entry as the directory
 * scan sorted it — the menu of a session that says nothing is the desktop's
 * programs, alphabetically. A field with something in it: the score's order, and
 * the preferred names win a tie only, so a name that fits better still comes
 * first. */
static void menu_filter(struct wm *wm) {
	struct menu *menu = &wm->menu;
	menu->count = 0;
	if (menu->len == 0) {
		for (int p = 0; p < wm->config.menu_prefer.count; p++) {
			for (int i = 0; i < menu->all_count; i++) {
				if (menu_preferred_index(wm, menu->all[i].id) != p) {
					continue;
				}
				menu->row[menu->count++] = i;
				break;
			}
		}
		for (int i = 0; i < menu->all_count; i++) {
			if (menu_preferred_index(wm, menu->all[i].id) >= 0) {
				continue;
			}
			menu->row[menu->count++] = i;
		}
		return;
	}
	// Ranked with the score, and the list's own order breaking a tie: the
	// entries are in the scan's order, so the sort is stable without an index
	for (int i = 0; i < menu->all_count; i++) {
		int score = menu_entry_score(wm, &menu->all[i]);
		if (score == 0) {
			continue;
		}
		int at = menu->count;
		while (at > 0) {
			const struct desktop_entry *before =
				&menu->all[menu->row[at - 1]];
			if (menu_entry_score(wm, before) >= score) {
				break;
			}
			menu->row[at] = menu->row[at - 1];
			at--;
		}
		menu->row[at] = i;
		menu->count++;
	}
}

/* The rows in view: the chosen one is always one of them, so a list longer than
 * the plate scrolls with the arrow keys rather than off the plate */
static void menu_scroll(struct wm *wm) {
	struct menu *menu = &wm->menu;
	int shown = menu_rows_shown(wm);
	if (shown <= 0) {
		return;
	}
	if (menu->chosen < menu->top) {
		menu->top = menu->chosen;
	}
	if (menu->chosen >= menu->top + shown) {
		menu->top = menu->chosen - shown + 1;
	}
	if (menu->top > menu->count - shown) {
		menu->top = menu->count - shown;
	}
	if (menu->top < 0) {
		menu->top = 0;
	}
}

/* Whether the cursor is lit: the first half of the blink after the last key, and
 * dark for the second. The clock is the animation clock, which is fixed in a
 * scenario — a plate whose cursor blinks on the wall clock would be a plate whose
 * pixels a scenario could not read */
static bool menu_cursor_lit(struct wm *wm) {
	int64_t since = wm->menu.cursor_since;
	int64_t now = animation_now(wm);
	int period = MENU_BLINK_ON + MENU_BLINK_OFF;
	int64_t phase = (now - since) % period;
	if (phase < 0) {
		phase += period;
	}
	return phase < MENU_BLINK_ON;
}

/* Turns the cursor to what the clock says, and asks for the frame that shows it:
 * the node is the plate's, so a cursor that is not on the screen is a cursor with
 * nothing to do */
static void menu_cursor_apply(struct wm *wm) {
	if (wm->menu.cursor == NULL) {
		return;
	}
	bool lit = menu_cursor_lit(wm);
	if (wm->menu.cursor->node.enabled == lit) {
		return;
	}
	wlr_scene_node_set_enabled(&wm->menu.cursor->node, lit);
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->wlr_output != NULL) {
			wlr_output_schedule_frame(output->wlr_output);
		}
	}
}

/* The next half of the blink, as the timer that wakes the session for it: the
 * loop has nothing else to do while a launcher is up, so the cursor is the one
 * thing that asks for a frame */
static void menu_blink_arm(struct wm *wm) {
	if (wm->menu.blink == NULL) {
		return;
	}
	int period = MENU_BLINK_ON + MENU_BLINK_OFF;
	int64_t phase = (animation_now(wm) - wm->menu.cursor_since) % period;
	if (phase < 0) {
		phase += period;
	}
	int64_t wait = phase < MENU_BLINK_ON ? MENU_BLINK_ON - phase
		: period - phase;
	if (wait < 1) {
		wait = 1;
	}
	wl_event_source_timer_update(wm->menu.blink, (int)wait);
}

static int menu_blink_tick(void *data) {
	struct wm *wm = data;
	if (!wm->menu.open) {
		return 0;
	}
	menu_cursor_apply(wm);
	menu_blink_arm(wm);
	return 0;
}

/* A key was the field's: the cursor starts over, lit, the way a terminal's does */
static void menu_cursor_reset(struct wm *wm) {
	wm->menu.cursor_since = animation_now(wm);
	menu_cursor_apply(wm);
	menu_blink_arm(wm);
}

/* The plate, drawn again: a reload of the list is a new set of nodes, because a
 * row is a picture and a picture is not resized. The tree is the menu's own, above
 * everything, and it is what `open` means */
static void menu_render(struct wm *wm) {
	struct menu *menu = &wm->menu;
	if (menu->tree != NULL) {
		wlr_scene_node_destroy(&menu->tree->node);
		menu->tree = NULL;
	}
	if (!menu->open || menu_line(wm) <= 0 || menu->output == NULL) {
		return;
	}
	menu_filter(wm);
	menu_scroll(wm);
	if (menu->count == 0) {
		menu->chosen = 0;
	}
	struct wlr_box box;
	menu_box(wm, menu->output, &box);
	// The place it rests at, and how far above it the slide has it: the tree is
	// moved and every row keeps the place it was given, so a frame of the slide
	// is a frame of the whole plate
	menu->base_y = box.y;
	menu->slide_offset = menu_slide_offset(wm, &box);
	struct wlr_scene_tree *tree = wlr_scene_tree_create(&wm->scene->tree);
	if (tree == NULL) {
		return;
	}
	wlr_scene_node_set_position(&tree->node, 0, -menu->slide_offset);
	// The plate is translucent (`bar_color` carries the alpha), so what it
	// shows through it is the backdrop: blurred, when this session blurs, and
	// sharp otherwise. The node is the plate's size and corners and sits under
	// it, so a plate with a radius is a rounded blur and not a sharp rectangle
	// with a rounded sheet on top
	if (wm->blur_passes > 0 && wm->blur_radius > 0) {
		struct wlr_scene_blur *blur = wlr_scene_blur_create(tree,
			box.width, box.height);
		if (blur != NULL) {
			if (!fx_corner_radii_is_empty(&wm->corner_radii)) {
				wlr_scene_blur_set_corner_radii(blur,
					wm->corner_radii);
			}
			wlr_scene_node_set_position(&blur->node, box.x, box.y);
		}
	}
	float plate_color[4];
	color_rgba(wm->config.bar_color, plate_color);
	struct wlr_scene_rect *plate = wlr_scene_rect_create(tree, box.width,
		box.height, plate_color);
	if (plate == NULL) {
		wlr_scene_node_destroy(&tree->node);
		return;
	}
	if (!fx_corner_radii_is_empty(&wm->corner_radii)) {
		wlr_scene_rect_set_corner_radii(plate, wm->corner_radii);
	}
	wlr_scene_node_set_position(&plate->node, box.x, box.y);

	uint32_t ink = wm->config.notify_text_color;
	int line = menu_line(wm);
	int row_height = menu_row_height(wm);
	int text_width_max = box.width - 2 * MENU_PAD;

	int y = box.y + MENU_PAD;
	{
		// The field's line, and the cursor after it — drawn on an empty field
		// too, at its left edge, because a plate with no text and nothing
		// marking it is a plate that does not say it is waiting for a key
		struct wlr_scene_buffer *typed = menu_text(wm, tree, menu->typed,
			ink, box.x + MENU_PAD, y, text_width_max);
		int cursor_x = box.x + MENU_PAD;
		if (typed != NULL) {
			cursor_x += (int)typed->buffer->width;
		}
		struct wlr_scene_rect *cursor = wlr_scene_rect_create(tree, 2,
			line, (float[]){ (ink >> 16 & 0xff) / 255.0f,
				(ink >> 8 & 0xff) / 255.0f, (ink & 0xff) / 255.0f,
				1.0f });
		if (cursor != NULL) {
			wlr_scene_node_set_position(&cursor->node, cursor_x, y);
			wlr_scene_node_raise_to_top(&cursor->node);
			wlr_scene_node_set_enabled(&cursor->node,
				menu_cursor_lit(wm));
		}
		menu->cursor = cursor;
	}

	int shown = menu_rows_shown(wm);
	for (int i = 0; i < shown; i++) {
		int index = menu->top + i;
		if (index >= menu->count) {
			break;
		}
		int row_y = y + line + MENU_GAP + i * row_height;
		if (index == menu->chosen) {
			// The chosen row is the plate with a band of ink over it: quiet
			// enough to read the name through, and not a colour of its own
			float band[4];
			color_rgba(ink, band);
			// `color_rgba` hands the colour over premultiplied, and the band
			// is the same ink at 16%: the channels have to come down with the
			// alpha, or the scene composites an almost opaque band and the name
			// written on it is the band's own colour — a row that reads as a
			// white bar with nothing on it
			for (int c = 0; c < 3; c++) {
				band[c] *= 0.16f;
			}
			band[3] = 0.16f;
			struct wlr_scene_rect *highlight = wlr_scene_rect_create(tree,
				box.width - 2 * MENU_PAD, row_height, band);
			if (highlight != NULL) {
				wlr_scene_node_set_position(&highlight->node,
					box.x + MENU_PAD, row_y);
			}
			// The row is drawn after the band, so the picture and the name are
			// over it and not washed by it: the band is a shade, and a shade over
			// a picture is a picture of the shade's colour
			menu_row(wm, tree, menu->row[index], ink,
				box.x + MENU_PAD, row_y + MENU_ROW_GAP / 2,
				text_width_max);
		} else {
			menu_row(wm, tree, menu->row[index], ink,
				box.x + MENU_PAD, row_y + MENU_ROW_GAP / 2,
				text_width_max);
		}
	}
	menu->tree = tree;
	menu->box = box;
	// What the pointer's press test reads is the plate as it is drawn, not where
	// it will be: a press during the slide is a press on the plate that is there
	menu->box.y -= menu->slide_offset;
	wlr_scene_node_raise_to_top(&tree->node);
}

/* One frame of the slide: the offset is read from the clock, and the frame that
 * finds it at 0 is the last one the slide asks for. A plate with no slide
 * (`animations[bar] = 0`) answers false on every frame, and so does one that is
 * not on the screen */
bool menu_update(struct wm *wm) {
	struct menu *menu = &wm->menu;
	if (!menu->open || menu->tree == NULL) {
		return false;
	}
	// The blink is read on every frame as well: a scenario that steps the fixed
	// clock takes the cursor to its other half with the frame it asks for, which
	// a timer armed in wall-clock ms could not follow
	menu_cursor_apply(wm);
	struct wlr_box box = menu->box;
	box.y = menu->base_y;
	int offset = menu_slide_offset(wm, &box);
	if (offset != menu->slide_offset) {
		menu->slide_offset = offset;
		wlr_scene_node_set_position(&menu->tree->node, 0, -offset);
		menu->box.y = menu->base_y - offset;
	}
	return offset != 0;
}

void menu_close(struct wm *wm) {
	struct menu *menu = &wm->menu;
	if (menu->blink != NULL) {
		wl_event_source_timer_update(menu->blink, 0);
	}
	menu->cursor = NULL;
	if (menu->tree != NULL) {
		wlr_scene_node_destroy(&menu->tree->node);
		menu->tree = NULL;
	}
	if (menu->icon_tried != NULL) {
		for (int i = 0; i < menu->all_count; i++) {
			if (menu->icon_tried[i] && menu->icon[i] != NULL) {
				wlr_buffer_drop(menu->icon[i]);
			}
		}
	}
	if (menu->theme != NULL) {
		icon_theme_fini(menu->theme);
		free(menu->theme);
		menu->theme = NULL;
	}
	free(menu->icon);
	menu->icon = NULL;
	free(menu->icon_tried);
	menu->icon_tried = NULL;
	free(menu->all);
	menu->all = NULL;
	free(menu->row);
	menu->row = NULL;
	menu->open = false;
	menu->output = NULL;
	menu->all_count = 0;
	menu->count = 0;
	menu->chosen = 0;
	menu->top = 0;
	menu->typed[0] = '\0';
	menu->len = 0;
}

/* The entries, read now: `lib/desktop` walks the data directories and the
 * sorting is the name's, so the list a session that says nothing opens to is the
 * desktop's programs in the order a person reads them */
static bool menu_entries(struct wm *wm) {
	struct menu *menu = &wm->menu;
	free(menu->all);
	free(menu->row);
	menu->all = calloc(DESKTOP_ENTRIES, sizeof(menu->all[0]));
	menu->row = calloc(DESKTOP_ENTRIES, sizeof(menu->row[0]));
	if (menu->all == NULL || menu->row == NULL) {
		return false;
	}
	menu->all_count = desktop_scan(menu->all, DESKTOP_ENTRIES);
	if (menu->all_count == 0) {
		wlr_log(WLR_ERROR, "wet: the menu has no entries to show");
		return false;
	}
	// A name the file lists that no directory has is one word typed wrong,
	// and the rest of the menu is still a menu: the line in the log is the
	// whole of what to do about it
	for (int p = 0; p < wm->config.menu_prefer.count; p++) {
		const char *name = wm->config.menu_prefer.name[p];
		bool found = false;
		for (int i = 0; i < menu->all_count && !found; i++) {
			found = menu_preferred_index(wm, menu->all[i].id) == p;
		}
		if (!found) {
			struct desktop_entry entry;
			char err[DESKTOP_MESSAGE_MAX] = "";
			if (!desktop_find(name, &entry, err, sizeof(err))) {
				int line = config_key_line(&wm->config, "menu_prefer");
				if (line > 0) {
					wlr_log(WLR_ERROR, "wet: line %d: menu_prefer = "
						"%s: %s", line, name, err);
				} else {
					wlr_log(WLR_ERROR, "wet: menu_prefer = %s: %s",
						name, err);
				}
			}
		}
	}
	return true;
}

void menu_open(struct wm *wm) {
	struct menu *menu = &wm->menu;
	if (menu->open) {
		menu_close(wm);
		return;
	}
	if (menu_line(wm) <= 0) {
		wlr_log(WLR_ERROR, "wet: no menu without a font");
		return;
	}
	// The other plates are the same kind of thing in the same place: one at a
	// time, and the arrow keys belong to the one that is up
	calendar_close(wm);
	history_close(wm);
	// The screen of the window with the focus, then the screen the pointer is
	// over when nothing has it (the signpost's session opens the menu with no
	// windows at all, and the pointer says which screen is being looked at),
	// and the first one when neither answers: a menu on a screen nobody is
	// looking at is no menu
	struct output *output = output_of_client(wm,
			find_client(wm, wm->focused));
	if (output == NULL) {
		struct wlr_output *at_point = wlr_output_layout_output_at(
			wm->output_layout, wm->pointer_x, wm->pointer_y);
		struct output *iter;
		wl_list_for_each(iter, &wm->outputs, link) {
			if (iter->wlr_output == at_point) {
				output = iter;
				break;
			}
		}
	}
	if (output == NULL) {
		output = first_output(wm);
	}
	if (output == NULL || output->wlr_output == NULL) {
		wlr_log(WLR_DEBUG, "wet: the menu has no screen to open on");
		return;
	}
	if (!menu_entries(wm)) {
		return;
	}
	menu_theme_open(wm);
	menu->open = true;
	menu->slide_since = animation_now(wm);
	menu->cursor_since = animation_now(wm);
	if (menu->blink == NULL) {
		menu->blink = wl_event_loop_add_timer(
			wl_display_get_event_loop(wm->display), menu_blink_tick, wm);
	}
	menu->output = output;
	menu->len = 0;
	menu->typed[0] = '\0';
	menu->chosen = 0;
	menu->top = 0;
	menu_render(wm);
	// A plate opened by a click has the pointer over it: the row under it is the
	// one the band starts on, which is also the row a press would run
	menu_hover(wm, wm->pointer_x, wm->pointer_y);
	menu_blink_arm(wm);
	wlr_log(WLR_INFO, "wet: the menu is open with %d entries",
		menu->all_count);
}

/* The row the keyboard is on, run: the entry's `Exec` as a command line, through
 * the same `spawn_command()` a `bind` uses, so the menu is a launcher and not a
 * second way of starting things. The one thing a `bind` cannot do is tell the
 * program it starts that a person asked for it: the menu holds no input serial
 * for a client to point at, so the token is this WM's own, and the window that
 * arrives with it takes the focus even though the menu held the keyboard until
 * a moment ago */
static void menu_run(struct wm *wm) {
	struct menu *menu = &wm->menu;
	if (menu->chosen < 0 || menu->chosen >= menu->count) {
		return;
	}
	const struct desktop_entry *entry = &menu->all[menu->row[menu->chosen]];
	char command[DESKTOP_EXEC_MAX];
	if (!desktop_command(entry, command, sizeof(command))) {
		wlr_log(WLR_ERROR, "wet: %s is an Exec with no command in it",
			entry->id);
		return;
	}
	wlr_log(WLR_INFO, "wet: the menu starts %s", command);
	char token[64];
	bool has_token = activation_token_make(wm, token, sizeof(token));
	menu_close(wm);
	if (has_token) {
		spawn_command_env(command, "XDG_ACTIVATION_TOKEN", token);
	} else {
		// No token is a window that arrives like any other: the program still
		// starts, which is more than a launch refused for a missing token
		spawn_command(command);
	}
}

/* The characters a key made, in the field: the filter is asked again and the
 * list is drawn from the first row, because the row the keyboard was on is a row
 * of the old list and means nothing in the new one */
void menu_type(struct wm *wm, const char *text) {
	if (!wm->menu.open || text == NULL || *text == '\0') {
		return;
	}
	size_t length = strlen(text);
	if (wm->menu.len + length >= sizeof(wm->menu.typed)) {
		wlr_log(WLR_DEBUG, "wet: the menu's field is full");
		return;
	}
	memcpy(wm->menu.typed + wm->menu.len, text, length);
	wm->menu.len += (int)length;
	wm->menu.typed[wm->menu.len] = '\0';
	wm->menu.chosen = 0;
	wm->menu.top = 0;
	menu_render(wm);
	menu_cursor_reset(wm);
}

/* A key as a symbol: the keys the menu answers itself, false for everything else
 * — a letter is `menu_type`'s, and a key the menu has no use for is nobody's.
 * False when the menu is closed, so a caller may ask unconditionally */
bool menu_press(struct wm *wm, xkb_keysym_t sym) {
	if (!wm->menu.open) {
		return false;
	}
	switch (sym) {
	case XKB_KEY_Escape:
		menu_close(wm);
		return true;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		menu_run(wm);
		return true;
	case XKB_KEY_BackSpace:
		if (wm->menu.len > 0) {
			// One character, and a UTF-8 character is a byte or more: the
			// continuation bytes are the ones with the top two bits 10
			wm->menu.len--;
			while (wm->menu.len > 0
					&& ((unsigned char)wm->menu.typed[wm->menu.len]
						& 0xc0) == 0x80) {
				wm->menu.len--;
			}
			wm->menu.typed[wm->menu.len] = '\0';
			wm->menu.chosen = 0;
			wm->menu.top = 0;
			menu_render(wm);
			menu_cursor_reset(wm);
		}
		return true;
	case XKB_KEY_Up:
	case XKB_KEY_Down:
		if (wm->menu.count > 0) {
			int step = sym == XKB_KEY_Up ? -1 : 1;
			wm->menu.chosen = (wm->menu.chosen + step
				+ wm->menu.count) % wm->menu.count;
			menu_render(wm);
			menu_cursor_reset(wm);
		}
		return true;
	default:
		return false;
	}
}

/* One key, while the plate is up. Every key is the menu's — the point of taking
 * the keyboard is that the window under it does not get the typing — and a key
 * the menu has no use for is refused rather than passed on: a letter that
 * reached a chat window while a launcher was open is a message nobody meant to
 * send */
bool menu_key(struct wm *wm, struct wlr_keyboard *keyboard, uint32_t keycode,
		bool pressed) {
	if (!wm->menu.open) {
		return false;
	}
	// Letting go is nothing: the row already did what it does on the press, and
	// a repeat is the press again
	if (!pressed) {
		return true;
	}
	xkb_keysym_t sym = xkb_state_key_get_one_sym(keyboard->xkb_state, keycode);
	uint32_t mods = wlr_keyboard_get_modifiers(keyboard)
		& KEYBINDING_MODIFIERS;
	if ((mods & ~WLR_MODIFIER_SHIFT) != 0) {
		// A chord is not a letter, and nothing in the menu is bound to one:
		// Super+q is the window's close in this WM, and the menu is a list.
		// False, so the key is a binding's as it is without the plate up —
		// Super+s takes the screenshot of a screen with the menu in it, which
		// is the only way to photograph the plate
		return false;
	}
	if (menu_press(wm, sym)) {
		return true;
	}
	char text[8] = "";
	int length = xkb_state_key_get_utf8(keyboard->xkb_state, keycode, text,
		sizeof(text));
	if (length <= 0) {
		// A key that makes no character (a modifier, a media key): nothing to
		// filter with, and nothing to refuse either
		return true;
	}
	text[length] = '\0';
	menu_type(wm, text);
	return true;
}

bool menu_hover(struct wm *wm, double x, double y) {
	struct menu *menu = &wm->menu;
	if (!menu->open || menu->tree == NULL) {
		return false;
	}
	int line = menu_line(wm);
	int row_height = menu_row_height(wm);
	if (line <= 0 || row_height <= 0) {
		return false;
	}
	// The plate as it is drawn: `menu->box` is where the slide has it, which is
	// the same box the press test reads
	double left = menu->box.x + MENU_PAD;
	double right = menu->box.x + menu->box.width - MENU_PAD;
	double first = menu->box.y + MENU_PAD + line + MENU_GAP;
	if (x < left || x >= right || y < first) {
		return false;
	}
	int slot = (int)((y - first) / row_height);
	if (slot < 0 || slot >= menu_rows_shown(wm)) {
		return false;
	}
	int index = menu->top + slot;
	if (index >= menu->count || index == menu->chosen) {
		return false;
	}
	// The band is the chosen row, so a hover is the same thing the arrow keys
	// do: the plate is drawn again, and the press a hover was followed by is the
	// row the band is on
	menu->chosen = index;
	menu_render(wm);
	return true;
}

bool menu_click(struct wm *wm, double x, double y) {
	if (!wm->menu.open) {
		return false;
	}
	struct menu *menu = &wm->menu;
	// A press inside picks the row under it, the way a press on the bar picks
	// an icon; outside, the press puts the plate away — and either way the
	// press stops here, because a menu that leaves a press to the window under
	// it is a press the person did not mean
	if (wlr_box_contains_point(&menu->box, x, y)) {
		int line = menu_line(wm);
		int row_height = menu_row_height(wm);
		int first = menu->box.y + MENU_PAD + line + MENU_GAP;
		if (y >= first && row_height > 0) {
			int index = wm->menu.top + (int)(y - first) / row_height;
			if (index < menu->top + menu_rows_shown(wm)
					&& index < menu->count) {
				menu->chosen = index;
				menu_run(wm);
			}
		}
		return true;
	}
	menu_close(wm);
	return true;
}
