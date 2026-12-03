/*
 * The launcher's menu: a plate with a field and the names of the desktop's
 * entries, filtered as they are typed — the launcher bar's idea, with a keyboard
 * instead of a strip of icons.
 *
 * A plate of the WM's own and not a client, the calendar's sibling: no surface,
 * no rule, no seat. It is above everything while it is open, it takes every key
 * (that is the whole of what opening a menu means), and a press outside it puts
 * it away. What it draws is `lib/menu`'s order over `lib/desktop`'s entries and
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

#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/box.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>

#include "calendar.h"
#include "desktop.h"
#include "protocols/protocols.h"
#include "history.h"
#include "menu_score.h"
#include "text.h"
#include "wm.h"

/* The plate's margin, the air under a row's line, and the gap between the field
 * and the list */
#define MENU_PAD 8
#define MENU_ROW_GAP 6
#define MENU_GAP 6

static int menu_line(const struct wm *wm) {
	return text_height(text_font(wm->config.font));
}

static int menu_row_height(const struct wm *wm) {
	int line = menu_line(wm);
	return line > 0 ? line + MENU_ROW_GAP : 0;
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

/* One line of text at `x`, `y`, cut at `width`: the field's line and a row's are
 * the same call, and the caller reads the buffer back for the width the cursor
 * goes after */
static struct wlr_scene_buffer *menu_text(struct wm *wm,
		struct wlr_scene_tree *tree, const char *text, uint32_t color, int x,
		int y, int width) {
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
	wlr_buffer_drop(buffer);
	wlr_scene_node_set_position(&node->node, x, y);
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
		int score = menu_score(menu->typed, menu->all[i].name);
		if (score <= 1) {
			continue;
		}
		// The preferred name wins a tie and nothing else
		if (menu_preferred_index(wm, menu->all[i].id) >= 0) {
			score = score * 2 + 1;
		} else {
			score = score * 2;
		}
		int at = menu->count;
		while (at > 0) {
			const struct desktop_entry *before =
				&menu->all[menu->row[at - 1]];
			int before_score = menu_score(menu->typed, before->name) * 2;
			if (menu_preferred_index(wm, before->id) >= 0) {
				before_score++;
			}
			if (before_score >= score) {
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
	struct wlr_scene_tree *tree = wlr_scene_tree_create(&wm->scene->tree);
	if (tree == NULL) {
		return;
	}
	float plate_color[4];
	color_rgba(wm->config.bar_color, plate_color);
	struct wlr_scene_rect *plate = wlr_scene_rect_create(tree, box.width,
		box.height, plate_color);
	if (plate == NULL) {
		wlr_scene_node_destroy(&tree->node);
		return;
	}
	if (!corner_radii_is_empty(wm->corner_radii)) {
		wlr_scene_rect_set_corner_radii(plate, wm->corner_radii);
	}
	wlr_scene_node_set_position(&plate->node, box.x, box.y);

	uint32_t ink = wm->config.notify_text_color;
	int line = menu_line(wm);
	int row_height = menu_row_height(wm);
	int text_width_max = box.width - 2 * MENU_PAD;

	int y = box.y + MENU_PAD;
	if (menu->len > 0) {
		struct wlr_scene_buffer *typed = menu_text(wm, tree, menu->typed,
			ink, box.x + MENU_PAD, y, text_width_max);
		// The cursor is a rectangle of the ink, after the last character:
		// the field says where the typing goes without a font of its own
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
		}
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
			band[3] = 0.16f;
			struct wlr_scene_rect *highlight = wlr_scene_rect_create(tree,
				box.width - 2 * MENU_PAD, row_height, band);
			if (highlight != NULL) {
				wlr_scene_node_set_position(&highlight->node,
					box.x + MENU_PAD, row_y);
			}
			menu_text(wm, tree, menu->all[menu->row[index]].name, ink,
				box.x + MENU_PAD, row_y + MENU_ROW_GAP / 2,
				text_width_max);
			if (highlight != NULL) {
				// The name is drawn over the band
				wlr_scene_node_raise_to_top(&highlight->node);
			}
		} else {
			menu_text(wm, tree, menu->all[menu->row[index]].name, ink,
				box.x + MENU_PAD, row_y + MENU_ROW_GAP / 2,
				text_width_max);
		}
	}
	menu->tree = tree;
	menu->box = box;
	wlr_scene_node_raise_to_top(&tree->node);
}

void menu_close(struct wm *wm) {
	struct menu *menu = &wm->menu;
	if (menu->tree != NULL) {
		wlr_scene_node_destroy(&menu->tree->node);
		menu->tree = NULL;
	}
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
	// The screen of the window with the focus, or the first one when nothing
	// has it: a menu on a screen nobody is looking at is no menu
	struct output *output = output_of_client(wm,
			find_client(wm, wm->focused));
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
	menu->open = true;
	menu->output = output;
	menu->len = 0;
	menu->typed[0] = '\0';
	menu->chosen = 0;
	menu->top = 0;
	menu_render(wm);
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
		}
		return true;
	case XKB_KEY_Up:
	case XKB_KEY_Down:
		if (wm->menu.count > 0) {
			int step = sym == XKB_KEY_Up ? -1 : 1;
			wm->menu.chosen = (wm->menu.chosen + step
				+ wm->menu.count) % wm->menu.count;
			menu_render(wm);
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
		// Super+q is the window's close in this WM, and the menu is a list
		wlr_log(WLR_DEBUG, "wet: the menu refuses a chord");
		return true;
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
