/*
 * The plate a session with no config file shows, drawn by the WM the way the
 * toast is: a tree of the scene, a rect, and the lines of text `text_draw()`
 * makes. Not a client, no surface, no rule.
 *
 * The lines are the session's own facts and not advice: the two default keys
 * that get a person started (the menu, which needs no terminal installed, and
 * the launcher bar's line), and the three lines a file would need — with the
 * path the config would come from, which is the one thing a person cannot guess
 * (`$WET_CONFIG`, or the XDG directory the WM looked in).
 *
 * It is sticky and on every enabled output, like the config error plate: a
 * click on any copy takes all of them off, and a config read clears it for good.
 * Keys do not take it down — the session with no config has the launcher open
 * over it, and Escape closes the launcher, not the signpost.
 */
#include "welcome.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wayland-server-core.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/box.h>
#include <wlr/util/log.h>

#include "menu.h"
#include "text.h"
#include "wm.h"

#define WELCOME_PAD 18
#define WELCOME_GAP 6
#define WELCOME_MAX_LINES 8

/* One plate: the signpost on one output. The lines are drawn per plate, so a
 * plate on a smaller screen is sized for that screen */
struct welcome_plate {
	struct wl_list link;
	struct output *output;
	struct wlr_scene_tree *tree;
	struct wlr_box box;
	bool has_box;
};

/* The plate's lines, in the order they are read: what this is, what the keys do,
 * where the file goes, and what to write in it. The first one is the only one in
 * the plate's warning colour — it is the answer to "why am I looking at this" */
static int welcome_lines(struct wm *wm, char lines[WELCOME_MAX_LINES]
		[512]) {
	int count = 0;
	snprintf(lines[count++], 512,
		"wet: no config file yet. This session is the defaults.");
	// The menu is the one way to a program that does not need anything
	// installed: every other default key acts on windows a person does not have
	// yet. A file that wrote its own table has no default keys to name
	if (wm->config.default_binds) {
		snprintf(lines[count++], 512,
			"Super+Shift+D  the menu: type a name, Return starts it");
		snprintf(lines[count++], 512,
			"Super+Tab switches windows, Super+q closes one");
	} else {
		snprintf(lines[count++], 512,
			"`default_binds = 0`: the menu is `bind .. = menu`");
	}
	if (wm->config_path[0] != '\0') {
		// A path is PATH_MAX long and a line is not: the plate cuts it, and the
		// log has the whole of it below
		snprintf(lines[count++], 512, "The file: %.480s", wm->config_path);
	} else {
		snprintf(lines[count++], 512, "The file: "
			"$XDG_CONFIG_HOME/wet/config");
	}
	snprintf(lines[count++], 512, "  monitor = eDP-1 1920x1080");
	snprintf(lines[count++], 512, "  bar = firefox kitty gimp");
	snprintf(lines[count++], 512, "  exec = foot");
	return count;
}

void welcome_init(struct wm *wm) {
	wl_list_init(&wm->welcome.plates);
}

static void welcome_plates_destroy(struct wm *wm) {
	struct welcome_plate *plate, *next;
	wl_list_for_each_safe(plate, next, &wm->welcome.plates, link) {
		if (plate->tree != NULL) {
			wlr_scene_node_destroy(&plate->tree->node);
		}
		wl_list_remove(&plate->link);
		free(plate);
	}
}

void welcome_close(struct wm *wm) {
	welcome_plates_destroy(wm);
	wm->welcome.open = false;
}

/* One plate's tree for `screen`: the box is as wide as its longest line and
 * centred on the screen, and without a font there is nothing to draw */
static void welcome_plate_build(struct wm *wm, struct welcome_plate *plate,
		const struct wlr_box *screen) {
	if (plate->tree != NULL) {
		wlr_scene_node_destroy(&plate->tree->node);
		plate->tree = NULL;
	}
	plate->has_box = false;
	struct fcft_font *font = text_font(wm->config.font);
	int line_height = text_height(font);
	if (line_height <= 0) {
		return;
	}
	char lines[WELCOME_MAX_LINES][512];
	int count = welcome_lines(wm, lines);

	struct wlr_scene_tree *tree = wlr_scene_tree_create(&wm->scene->tree);
	if (tree == NULL) {
		return;
	}
	// The plate is as wide as its longest line and no wider than the screen:
	// a path longer than that is cut with the ellipsis text_draw() makes
	int max_width = screen->width - 2 * WELCOME_PAD;
	if (max_width < 0) {
		wlr_scene_node_destroy(&tree->node);
		return;
	}
	int width = 0;
	for (int i = 0; i < count; i++) {
		struct wlr_buffer *buffer = text_draw(font, lines[i],
			0xffffffff, 0x00000000, 0, max_width);
		if (buffer == NULL) {
			continue;
		}
		if ((int)buffer->width > width) {
			width = (int)buffer->width;
		}
		wlr_buffer_drop(buffer);
	}
	width += 2 * WELCOME_PAD;
	int height = count * line_height + (count - 1) * WELCOME_GAP
		+ 2 * WELCOME_PAD;
	struct wlr_box box = {
		.x = screen->x + (screen->width - width) / 2,
		.y = screen->y + (screen->height - height) / 2,
		.width = width,
		.height = height,
	};
	float plate_color[4];
	color_rgba(wm->config.notify_color, plate_color);
	struct wlr_scene_rect *rect = wlr_scene_rect_create(tree, box.width,
		box.height, plate_color);
	if (rect == NULL) {
		wlr_scene_node_destroy(&tree->node);
		return;
	}
	// The plate's corners are the windows', like the toast's
	if (!fx_corner_radii_is_empty(&wm->corner_radii)) {
		wlr_scene_rect_set_corner_radii(rect, wm->corner_radii);
	}
	wlr_scene_node_set_position(&rect->node, box.x, box.y);

	for (int i = 0; i < count; i++) {
		// The first line is the plate's reason for being there, in the colour
		// the toast uses for a message that is not a client's
		uint32_t ink = i == 0 ? wm->config.notify_critical_color
			: wm->config.notify_text_color;
		struct wlr_buffer *buffer = text_draw(font, lines[i], ink,
			0x00000000, 0, box.width - 2 * WELCOME_PAD);
		if (buffer == NULL) {
			continue;
		}
		struct wlr_scene_buffer *node = wlr_scene_buffer_create(tree,
			buffer);
		wlr_buffer_drop(buffer);
		if (node == NULL) {
			continue;
		}
		wlr_scene_node_set_position(&node->node, box.x + WELCOME_PAD,
			box.y + WELCOME_PAD + i * (line_height + WELCOME_GAP));
	}
	plate->tree = tree;
	plate->box = box;
	plate->has_box = true;
}

void welcome_refresh(struct wm *wm) {
	if (!wm->welcome.open) {
		return;
	}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		struct welcome_plate *plate = NULL, *found;
		wl_list_for_each(found, &wm->welcome.plates, link) {
			if (found->output == output) {
				plate = found;
				break;
			}
		}
		if (output->off) {
			if (plate != NULL && plate->tree != NULL) {
				wlr_scene_node_destroy(&plate->tree->node);
				plate->tree = NULL;
				plate->has_box = false;
			}
			continue;
		}
		struct wlr_box screen;
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output,
			&screen);
		if (screen.width <= 0 || screen.height <= 0) {
			continue;
		}
		if (plate == NULL) {
			plate = calloc(1, sizeof(*plate));
			if (plate == NULL) {
				continue;
			}
			plate->output = output;
			wl_list_insert(&wm->welcome.plates, &plate->link);
		}
		welcome_plate_build(wm, plate, &screen);
	}
}

void welcome_show(struct wm *wm) {
	if (!wm->config_none) {
		return;
	}
	if (text_height(text_font(wm->config.font)) <= 0) {
		// No font, no plate and no menu: the log line is the whole thing (as
		// with the toast), and there is nothing to draw that a person could
		// read. Said once, not on every output
		if (!wm->welcome.shown) {
			wm->welcome.shown = true;
			wlr_log(WLR_ERROR, "wet: no font, so the signpost and the menu "
				"cannot be drawn");
		}
		return;
	}
	if (first_output(wm) == NULL) {
		return;
	}
	if (!wm->welcome.shown) {
		wm->welcome.shown = true;
		wm->welcome.open = true;
		// The log has the same thing for a session whose screen nobody is
		// looking at — a session manager's log, a VT that is not the one in
		// front
		char lines[WELCOME_MAX_LINES][512];
		int count = welcome_lines(wm, lines);
		for (int i = 0; i < count; i++) {
			wlr_log(WLR_INFO, "wet: %s", lines[i]);
		}
	}
	welcome_refresh(wm);
	// The launcher, once and by itself: on a session with no config there is
	// no terminal and no window, and the default keys cannot get a program
	// started without it. A config read (`reload`) does not open it again
	if (!wm->welcome.menu_shown && wm->config_none) {
		wm->welcome.menu_shown = true;
		menu_open(wm);
	}
}

void welcome_output_gone(struct wm *wm, struct output *output) {
	struct welcome_plate *plate, *next;
	wl_list_for_each_safe(plate, next, &wm->welcome.plates, link) {
		if (plate->output == output) {
			if (plate->tree != NULL) {
				wlr_scene_node_destroy(&plate->tree->node);
			}
			wl_list_remove(&plate->link);
			free(plate);
		}
	}
}

bool welcome_click(struct wm *wm, double x, double y) {
	if (!wm->welcome.open) {
		return false;
	}
	struct welcome_plate *plate;
	wl_list_for_each(plate, &wm->welcome.plates, link) {
		if (plate->tree == NULL || !plate->has_box
				|| !wlr_box_contains_point(&plate->box, x, y)) {
			continue;
		}
		// The signpost is the session's, not one screen's: one click takes it
		// off every output
		welcome_close(wm);
		return true;
	}
	return false;
}
