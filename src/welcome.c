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
 * It is put away by the first key or press and never comes back: it is a
 * signpost, not a widget, and a plate that stayed under the fingers while a
 * session started would be a plate in the way.
 */
#include "welcome.h"

#include <stdio.h>
#include <string.h>

#include <wlr/types/wlr_scene.h>
#include <wlr/util/box.h>
#include <wlr/util/log.h>

#include "text.h"
#include "wm.h"

#define WELCOME_PAD 18
#define WELCOME_GAP 6
#define WELCOME_MAX_LINES 8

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

void welcome_close(struct wm *wm) {
	if (wm->welcome.tree != NULL) {
		wlr_scene_node_destroy(&wm->welcome.tree->node);
		wm->welcome.tree = NULL;
	}
	wm->welcome.open = false;
}

void welcome_show(struct wm *wm) {
	if (wm->welcome.open || wm->welcome.shown || !wm->config_none) {
		return;
	}
	if (text_height(text_font(wm->config.font)) <= 0) {
		// No font, no plate: the log line is the whole thing (as with the
		// toast), and there is nothing to draw that a person could read
		return;
	}
	struct output *output = first_output(wm);
	if (output == NULL) {
		return;
	}
	struct wlr_box screen = output->box;
	if (screen.width <= 0 || screen.height <= 0) {
		return;
	}

	char lines[WELCOME_MAX_LINES][512];
	int count = welcome_lines(wm, lines);
	int line_height = text_height(text_font(wm->config.font));

	struct wlr_scene_tree *tree = wlr_scene_tree_create(&wm->scene->tree);
	if (tree == NULL) {
		return;
	}
	// The plate is as wide as its longest line and no wider than the screen:
	// a path longer than that is cut with the ellipsis text_draw() makes
	int max_width = screen.width - 2 * WELCOME_PAD;
	int width = 0;
	for (int i = 0; i < count; i++) {
		struct wlr_buffer *buffer = text_draw(text_font(wm->config.font),
			lines[i], 0xffffffff, 0x00000000, 0, max_width);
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
		.x = screen.x + (screen.width - width) / 2,
		.y = screen.y + (screen.height - height) / 2,
		.width = width,
		.height = height,
	};
	float plate_color[4];
	color_rgba(wm->config.notify_color, plate_color);
	struct wlr_scene_rect *plate = wlr_scene_rect_create(tree, box.width,
		box.height, plate_color);
	if (plate == NULL) {
		wlr_scene_node_destroy(&tree->node);
		return;
	}
	// The plate's corners are the windows', like the toast's
	if (!fx_corner_radii_is_empty(&wm->corner_radii)) {
		wlr_scene_rect_set_corner_radii(plate, wm->corner_radii);
	}
	wlr_scene_node_set_position(&plate->node, box.x, box.y);

	for (int i = 0; i < count; i++) {
		// The first line is the plate's reason for being there, in the colour
		// the toast uses for a message that is not a client's
		uint32_t ink = i == 0 ? wm->config.notify_critical_color
			: wm->config.notify_text_color;
		struct wlr_buffer *buffer = text_draw(text_font(wm->config.font),
			lines[i], ink, 0x00000000, 0, box.width - 2 * WELCOME_PAD);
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
	wm->welcome.tree = tree;
	wm->welcome.box = box;
	wm->welcome.open = true;
	wm->welcome.shown = true;
	wlr_scene_node_raise_to_top(&tree->node);
	// The log has the same thing for a session whose screen nobody is looking
	// at — a session manager's log, a VT that is not the one in front
	for (int i = 0; i < count; i++) {
		wlr_log(WLR_INFO, "wet: %s", lines[i]);
	}
}

bool welcome_click(struct wm *wm, double x, double y) {
	if (!wm->welcome.open) {
		return false;
	}
	// A press anywhere is a person who has started using the session: the plate
	// goes. On the plate the press is the plate's — it is not passed on, since
	// there is nothing under it a person meant — and anywhere else it is the
	// window's, and goes on
	bool inside = wlr_box_contains_point(&wm->welcome.box, x, y);
	welcome_close(wm);
	return inside;
}
