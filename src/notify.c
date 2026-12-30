#define _POSIX_C_SOURCE 200809L

#include "wm.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>

#include "history.h"
#include "icon.h"
#include "infobar.h"
#include "text.h"

/* The one line the WM has to say something of its own: a config that does not
 * parse, and `notify` on the channel. It is not a client and it is not a layer
 * surface — it is a node of ours, above everything, for as long as the config
 * says. Text is the whole reason this file exists: a box with no message in it
 * would be a rectangle, and the message is what a person needs to read. */

/* Space between the letters and the plate's edge, and between the plate and the
 * top of the screen */
#define NOTIFY_PAD 10
#define NOTIFY_MARGIN 24
/* ...and between an icon and the text after it */
#define NOTIFY_ICON_GAP 8
/* The space between the toast and the OSD when both are at the top */
#define NOTIFY_STACK_GAP 8

/* No message is wider than this share of the output: a config error is a
 * sentence, and a plate across the whole screen is not a notification */
#define NOTIFY_MAX_WIDTH 0.8

/* The OSD's value bar: its height, and how far it sits from the plate's bottom
 * edge (inside NOTIFY_PAD, so it is drawn on the plate and not beside it) */
#define OSD_BAR_HEIGHT 4
#define OSD_BAR_MARGIN 3

/* One error plate: the WM's own message on one output. The buffer is shared;
 * the tree above the scene and its place on the layout's coordinates are per
 * output (see notify_error()) */
struct notify_plate {
	struct wl_list link;
	struct output *output;
	struct wlr_scene_tree *tree;
	struct wlr_scene_buffer *buffer;
	struct wlr_box box;
	bool has_box;
	// The plate's size as drawn: kept, because the scene buffer releases its
	// wlr_buffer after the first frame and the size is no longer readable there
	int width, height;
};

static void notify_plates_destroy(struct wm *wm) {
	struct notify_plate *plate, *next;
	wl_list_for_each_safe(plate, next, &wm->notify.plates, link) {
		if (plate->tree != NULL) {
			wlr_scene_node_destroy(&plate->tree->node);
		}
		wl_list_remove(&plate->link);
		free(plate);
	}
	if (wm->notify.error_buffer != NULL) {
		wlr_buffer_drop(wm->notify.error_buffer);
		wm->notify.error_buffer = NULL;
	}
	wm->notify.sticky = false;
}

static void notify_stack_place(struct wm *wm);

static void notify_dismiss(struct wm *wm) {
	if (wm->notify.tree != NULL) {
		wlr_scene_node_destroy(&wm->notify.tree->node);
		wm->notify.tree = NULL;
	}
	wm->notify.scene_buffer = NULL;
	wm->notify.has_box = false;
	notify_plates_destroy(wm);
	// The OSD, if it is up, moves up into the place the toast left
	notify_stack_place(wm);
}

#ifdef HAVE_FCFT

/* The `Icon=` of the desktop entry `app_id` names: `<app_id>.desktop` under the
 * applications directories, XDG's order (`$XDG_DATA_HOME`, then
 * `$XDG_DATA_DIRS`). False when no entry or no `Icon=` — a client that says
 * nothing is a plate with no picture and its message still drawn */
static bool desktop_entry_icon(const char *app_id, char *out, size_t len) {
	if (app_id[0] == '\0' || strchr(app_id, '/') != NULL) {
		return false;
	}
	const char *home = getenv("HOME");
	char dirs[6 * PATH_MAX];
	snprintf(dirs, sizeof(dirs), "%s/.local/share:/usr/local/share:/usr/share",
		home != NULL ? home : "");
	const char *env = getenv("XDG_DATA_HOME");
	char search[8 * PATH_MAX];
	snprintf(search, sizeof(search), "%s:%s", env != NULL ? env : "", dirs);

	const char *begin = search;
	while (*begin != '\0') {
		const char *end = strchr(begin, ':');
		size_t length = end != NULL ? (size_t)(end - begin) : strlen(begin);
		if (length > 0 && length < PATH_MAX) {
			char path[PATH_MAX];
			snprintf(path, sizeof(path), "%.*s/applications/%s.desktop",
				(int)length, begin, app_id);
			FILE *file = fopen(path, "r");
			if (file != NULL) {
				bool in_entry = false, found = false;
				char line[512];
				while (!found && fgets(line, sizeof(line), file) != NULL) {
					if (line[0] == '[') {
						// The first group is the entry's; the actions
						// after it carry keys of their own
						if (in_entry) {
							break;
						}
						in_entry = strncmp(line, "[Desktop Entry]", 15) == 0;
						continue;
					}
					if (!in_entry || strncmp(line, "Icon=", 5) != 0) {
						continue;
					}
					char *value = line + 5;
					value[strcspn(value, "\r\n")] = '\0';
					snprintf(out, len, "%s", value);
					found = true;
				}
				fclose(file);
				if (found) {
					return true;
				}
			}
		}
		if (end == NULL) {
			break;
		}
		begin = end + 1;
	}
	return false;
}

/* `Icon=firefox.svg` is a file name in a name's clothes: a theme indexes names
 * without an extension, so the suffix is dropped and the name tried again */
static bool icon_without_suffix(const struct icon_theme *theme, const char *name,
		int size, struct icon_image *image) {
	static const char *suffixes[] = { ".png", ".svg", ".xpm" };
	char bare[ICON_MESSAGE_MAX];
	snprintf(bare, sizeof(bare), "%s", name);
	char *dot = strrchr(bare, '.');
	if (dot == NULL) {
		return false;
	}
	for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
		if (strcmp(dot, suffixes[i]) != 0) {
			continue;
		}
		*dot = '\0';
		char err[256] = "";
		return icon_lookup(theme, bare, size, image, err, sizeof(err));
	}
	return false;
}

/* The picture for a client's message, in the order the client means it: the
 * entry's `Icon=` from the theme, the name it gave itself (`app_id` is usually
 * named after its icon), and the `app_icon` argument — a path the library
 * decodes without a theme, or another name. False when none of them is in the
 * theme: the message is drawn without a picture */
static bool notify_icon(struct wm *wm, const char *app_id, const char *app_icon,
		int size, struct icon_image *image) {
	if (size <= 0) {
		return false;
	}
	char err[256] = "";
	char theme_name[ICON_THEME_MAX];
	wm_icon_theme_name(wm, theme_name, sizeof(theme_name));

	struct icon_theme theme;
	if (!icon_theme_load(&theme, theme_name, err, sizeof(err))) {
		return false;
	}
	bool found = false;
	if (app_id != NULL && app_id[0] != '\0') {
		char name[ICON_MESSAGE_MAX];
		if (!desktop_entry_icon(app_id, name, sizeof(name))) {
			snprintf(name, sizeof(name), "%s", app_id);
		}
		// `Icon=/usr/share/pixmaps/foo.png` is a path and not a name — the
		// library decodes it without a theme — and the rest is the theme's
		// own lookup
		found = icon_lookup(&theme, name, size, image,
			err, sizeof(err));
		if (!found) {
			found = icon_without_suffix(&theme, name, size, image);
		}
		if (!found && strcmp(name, app_id) != 0) {
			found = icon_lookup(&theme, app_id, size, image, err,
				sizeof(err));
		}
	}
	if (!found && app_icon != NULL && app_icon[0] != '\0') {
		found = icon_lookup(&theme, app_icon, size, image, err,
			sizeof(err));
		if (!found) {
			found = icon_without_suffix(&theme, app_icon, size, image);
		}
	}
	icon_theme_fini(&theme);
	return found;
}

/* The message, drawn into pixels by the text module: the plate's colour under the
 * whole box and the line over it. The colours are the config's, read here rather
 * than at start-up, because the config is loaded after this module is
 * initialized — and a critical message is the critical pair */
#define NOTIFY_AVATAR_SCALE 2

static struct wlr_buffer *notify_draw(struct wm *wm, const char *text,
		enum notify_urgency urgency, const struct notify_detail *detail,
		const uint32_t *own_foreground, const uint32_t *own_background,
		int max_width, const char *own_icon) {
	bool critical = urgency >= NOTIFY_CRITICAL;
	// The OSD has colours of its own; a toast's are the urgency's
	uint32_t foreground = own_foreground != NULL ? *own_foreground
		: critical ? wm->config.notify_critical_text_color
			: wm->config.notify_text_color;
	uint32_t background = own_background != NULL ? *own_background
		: critical ? wm->config.notify_critical_color
			: wm->config.notify_color;
	// A body makes the plate a card: the summary is the bold title, the body
	// the rows under it, and the icon is an avatar twice the toast's size
	bool card = detail != NULL && detail->body != NULL
		&& detail->body[0] != '\0';
	int icon_size = wm->config.notify_icon_size > 0
		? (card ? wm->config.notify_icon_size * NOTIFY_AVATAR_SCALE
			: wm->config.notify_icon_size) : 0;
	// The client's own pixels first, if it sent any: a client that hands over a
	// picture means that picture, and the theme is what a client with no
	// picture falls back to
	struct icon_image icon;
	bool has_icon = false;
	bool moved = false;
	if (detail != NULL && detail->image != NULL && icon_size > 0) {
		icon.pixels = detail->image;
		icon.width = detail->image_width;
		icon.height = detail->image_height;
		has_icon = true;
	} else if (icon_size > 0 && own_icon != NULL && own_icon[0] != '\0') {
		// The OSD names its icon directly (`volume`, `brightness`): it
		// has no client and no desktop entry to ask
		has_icon = notify_icon(wm, NULL, own_icon, icon_size, &icon);
		moved = has_icon;
	} else if (icon_size > 0) {
		has_icon = notify_icon(wm, detail != NULL ? detail->app_id : NULL,
			detail != NULL ? detail->app_icon : NULL, icon_size, &icon);
		moved = has_icon;
	}
	// The toast's own pattern, or the session's one font when the file names
	// no `notify_font`: a message is read standing up, a title bar next to the
	// window it names, and that is a size apart more often than a font apart
	struct fcft_font *font = text_font(wm->config.notify_font[0] != '\0'
			? wm->config.notify_font : wm->config.font);
	struct wlr_buffer *buffer;
	if (card) {
		buffer = text_draw_card(font,
			detail->title != NULL ? detail->title : "", detail->body,
			foreground, background, NOTIFY_PAD,
			max_width >= 0 ? max_width : -1,
			has_icon ? &icon : NULL, NOTIFY_ICON_GAP);
	} else {
		buffer = text_draw_icon(font, text, foreground, background,
			NOTIFY_PAD, -1, has_icon ? &icon : NULL, NOTIFY_ICON_GAP);
	}
	if (moved) {
		icon_image_fini(&icon);
	}
	return buffer;
}

#endif

void notify_hide(struct wm *wm) {
	// The message left the plate: the list gets it, if it was a client's
	history_record(wm);
	notify_dismiss(wm);
	if (wm->notify.timer != NULL) {
		wl_event_source_timer_update(wm->notify.timer, 0);
	}
}

bool notify_click(struct wm *wm, double x, double y) {
	if (wm->notify.sticky) {
		struct notify_plate *plate;
		wl_list_for_each(plate, &wm->notify.plates, link) {
			const struct wlr_box *box = &plate->box;
			if (plate->tree == NULL || !plate->has_box
					|| x < box->x || y < box->y
					|| x >= box->x + box->width
					|| y >= box->y + box->height) {
				continue;
			}
			// The error is the session's, not one screen's: one click takes
			// it off every output
			notify_plates_destroy(wm);
			return true;
		}
		return false;
	}
	const struct wlr_box *box = &wm->notify.box;
	if (wm->notify.tree == NULL || !wm->notify.has_box
			|| x < box->x || y < box->y
			|| x >= box->x + box->width || y >= box->y + box->height) {
		return false;
	}
	// A click is the notification's default action when it has one, and the
	// message goes either way: reason 2 is the person closing it, which is what
	// a click on a toast is
	notify_bus_activate(wm);
	notify_hide(wm);
	notify_bus_closed(wm, 2);
	return true;
}

static int notify_timeout(void *data) {
	struct wm *wm = data;

	history_record(wm);
	notify_dismiss(wm);
	// A message from the bus is closed there too: the client that put it up
	// asked to be told, and a bar counts the notifications it still has to show
	notify_bus_closed(wm, 1);
	return 0;
}

#ifdef HAVE_FCFT

/* The screen the plate goes on: the one the pointer is on, which is the screen
 * `place_client()` gives a new window, because it is the one the person is
 * looking at. NULL when there is nothing to draw on */
static bool notify_box(struct wm *wm, struct wlr_box *box) {
	struct wlr_output *wlr_output = wlr_output_layout_output_at(
		wm->output_layout, wm->pointer_x, wm->pointer_y);
	wlr_output_layout_get_box(wm->output_layout, wlr_output, box);
	if (box->width <= 0 || box->height <= 0) {
		wlr_output_layout_get_box(wm->output_layout, NULL, box);
	}
	return box->width > 0 && box->height > 0;
}

/* The middle of the top edge of one screen, as wide as its message. A message
 * wider than most of the screen is drawn smaller rather than off the edge: a
 * config error is a line, and a line nobody can finish reading is not a
 * message. The box it ended up in is the caller's, for the click test */
static void notify_place_size(struct wlr_scene_buffer *scene_buffer,
		int width, int height, const struct wlr_box *box, int top_offset,
		struct wlr_box *placed) {
	int max = (int)(box->width * NOTIFY_MAX_WIDTH);
	if (width > max && max > 0) {
		height = height * max / width;
		wlr_scene_buffer_set_dest_size(scene_buffer, max, height);
		width = max;
	}
	int x = box->x + (box->width - width) / 2;
	if (x < box->x) {
		x = box->x;
	}
	int y = box->y + NOTIFY_MARGIN + top_offset;
	wlr_scene_node_set_position(&scene_buffer->node, x, y);
	*placed = (struct wlr_box){ .x = x, .y = y, .width = width,
		.height = height };
}

static void notify_place_buffer(struct wlr_scene_buffer *scene_buffer,
		int width, int height, const struct wlr_box *box, int top_offset,
		struct wlr_box *placed) {
	notify_place_size(scene_buffer, width, height, box, top_offset, placed);
}

/* The OSD at its configured position on the pointer's output: its horizontal
 * edge (left, centre or right), its vertical one (top, where the stack offset
 * applies, or bottom) and `osd_margin` from the edges it touches */
static void notify_place_osd(struct wlr_scene_buffer *scene_buffer,
		int width, int height, const struct wlr_box *box, int margin,
		enum osd_position position, int top_offset, struct wlr_box *placed) {
	int max = (int)(box->width * NOTIFY_MAX_WIDTH);
	if (width > max && max > 0) {
		height = height * max / width;
		wlr_scene_buffer_set_dest_size(scene_buffer, max, height);
		width = max;
	}
	bool bottom = position == OSD_POSITION_BOTTOM_LEFT
		|| position == OSD_POSITION_BOTTOM_CENTER
		|| position == OSD_POSITION_BOTTOM_RIGHT;
	int x;
	if (position == OSD_POSITION_TOP_LEFT
			|| position == OSD_POSITION_BOTTOM_LEFT) {
		x = box->x + margin;
	} else if (position == OSD_POSITION_TOP_RIGHT
			|| position == OSD_POSITION_BOTTOM_RIGHT) {
		x = box->x + box->width - margin - width;
	} else {
		x = box->x + (box->width - width) / 2;
	}
	if (x < box->x) {
		x = box->x;
	}
	int y = bottom ? box->y + box->height - margin - height
		: box->y + margin + top_offset;
	wlr_scene_node_set_position(&scene_buffer->node, x, y);
	*placed = (struct wlr_box){ .x = x, .y = y, .width = width,
		.height = height };
}

/* The toast and the OSD are one column at the top of the pointer's screen, in
 * the order they appeared: the older at the top, the newer below it with
 * NOTIFY_STACK_GAP between them. Called whenever one appears or leaves, so the
 * one left moves up; a plate that is not on screen is not placed. Guards
 * `shutting_down`: notify_fini() dismisses the plates while the scene goes. */
static void notify_stack_place(struct wm *wm) {
	if (wm->shutting_down) {
		return;
	}
	bool toast = wm->notify.tree != NULL
		&& wm->notify.scene_buffer != NULL;
	bool osd = wm->notify.osd.tree != NULL
		&& wm->notify.osd.scene_buffer != NULL;
	if (!toast && !osd) {
		return;
	}
	struct wlr_box screen;
	if (!notify_box(wm, &screen)) {
		return;
	}
	enum osd_position position = wm->config.osd_position;
	bool osd_bottom = position == OSD_POSITION_BOTTOM_LEFT
		|| position == OSD_POSITION_BOTTOM_CENTER
		|| position == OSD_POSITION_BOTTOM_RIGHT;
	// A bottom OSD is out of the toast's way and does not stack with it; a
	// top one takes its row in the column in the order it appeared
	bool toast_first = toast && (!osd || osd_bottom
		|| wm->notify.seq <= wm->notify.osd.seq);
	int top_offset = 0;
	if (toast_first) {
		notify_place_buffer(wm->notify.scene_buffer, wm->notify.width,
			wm->notify.height, &screen, top_offset, &wm->notify.box);
		wm->notify.has_box = true;
		if (osd && !osd_bottom) {
			top_offset = wm->notify.box.height + NOTIFY_STACK_GAP;
		}
	}
	if (osd) {
		notify_place_osd(wm->notify.osd.scene_buffer,
			wm->notify.osd.width, wm->notify.osd.height, &screen,
			wm->config.osd_margin, position,
			osd_bottom ? 0 : top_offset, &wm->notify.osd.box);
		wm->notify.osd.has_box = true;
		// The bar is a node of the same tree, not part of the buffer: it
		// moves with the plate when the stack puts the OSD in a new row
		if (wm->notify.osd.blur != NULL) {
			wlr_scene_blur_set_size(wm->notify.osd.blur,
				wm->notify.osd.box.width, wm->notify.osd.box.height);
			wlr_scene_node_set_position(&wm->notify.osd.blur->node,
				wm->notify.osd.box.x, wm->notify.osd.box.y);
		}
		if (wm->notify.osd.bar != NULL) {
			wlr_scene_node_set_position(&wm->notify.osd.bar->node,
				wm->notify.osd.box.x + NOTIFY_PAD,
				wm->notify.osd.box.y + wm->notify.osd.box.height
					- OSD_BAR_MARGIN - OSD_BAR_HEIGHT);
		}
		if (!toast_first && !osd_bottom) {
			top_offset = wm->notify.osd.box.height + NOTIFY_STACK_GAP;
		}
	}
	if (toast && !toast_first) {
		notify_place_buffer(wm->notify.scene_buffer, wm->notify.width,
			wm->notify.height, &screen, top_offset, &wm->notify.box);
		wm->notify.has_box = true;
	}
}

#endif

/* Which workspace a message belongs to: the one the application's window is on.
 * A browser on two workspaces is one application, so the answer is its most
 * recently focused window — the one the person was using. 0 when no window of
 * that name exists: a message from `notify-send` or a daemon is the session's
 * and not a workspace's, and the plate already says it. */
static int notify_workspace(struct wm *wm, const char *app_id) {
	if (app_id == NULL || app_id[0] == '\0') {
		return 0;
	}
	struct client *client;
	wl_list_for_each(client, &wm->focus_order, focus_link) {
		if (client->mapped && strcmp(client_app_id(client), app_id) == 0) {
			return client->workspace;
		}
	}
	return 0;
}

/* A critical message pins the workspace its application is on, when that is not
 * the one on screen: the plate is one line and goes by itself, and the person
 * who was elsewhere needs a mark that outlives it. Cleared when the workspace
 * is shown (`workspace_switch()`), not when the plate goes. */
static void notify_mark_urgent(struct wm *wm, enum notify_urgency urgency,
		const struct notify_detail *detail) {
	if (urgency < NOTIFY_CRITICAL || detail == NULL) {
		return;
	}
	int workspace = notify_workspace(wm, detail->app_id);
	if (workspace == 0 || workspace == wm->workspace
			|| wm->workspace_urgent[workspace - 1]) {
		return;
	}
	wm->workspace_urgent[workspace - 1] = true;
	infobar_workspaces(wm);
}

void notify_show(struct wm *wm, const char *text,
		enum notify_urgency urgency, const struct notify_detail *detail) {
	// The dot outlives the plate, so a session that draws no plate at all still
	// gets one: `notify_timeout = 0` is a log line and nothing on screen, and
	// the workspace mark is the only visible part left
	notify_mark_urgent(wm, urgency, detail);
	// The message on the plate goes into the session's list before this one takes
	// its place: a plate shows one at a time, and a message replaced in the same
	// second is exactly the one a person misses
	history_record(wm);
	// A client's message is one a person can miss, so it is remembered until it
	// leaves; the WM's own toasts (a config that does not parse) are not
	if (detail != NULL && detail->app_id != NULL
			&& detail->app_id[0] != '\0') {
		snprintf(wm->notify.app, sizeof(wm->notify.app), "%s",
			detail->app_id);
		snprintf(wm->notify.message, sizeof(wm->notify.message), "%s", text);
		wm->notify.urgency = (int)urgency;
		wm->notify.record = true;
	}
	// Nothing is drawn with the effect off, and the log line the caller wrote is
	// all the message there is — the same as a build without a font. There is no
	// plate to leave later, so the list gets it here
	if (wm->config.notify_timeout == 0) {
		history_record(wm);
		return;
	}
	notify_dismiss(wm);

	if (!wm->notify.text) {
		// Reported once, at start-up: a machine without fcft is a build that
		// says what is wrong in the log and nowhere else
		history_record(wm);
		return;
	}

#ifdef HAVE_FCFT
	// A message before the first screen: the config is read before the backend
	// names an output, and the plate is placed against the layout. Held for the
	// output that arrives, which is the first frame there is to read it on
	struct wlr_box box;
	if (!notify_box(wm, &box)) {
		snprintf(wm->notify.pending, sizeof(wm->notify.pending), "%s", text);
		wm->notify.pending_urgency = (int)urgency;
		wm->notify.has_pending = true;
		wlr_log(WLR_INFO, "wet: no screen yet, the message waits for the "
				"first output");
		return;
	}

	struct wlr_buffer *buffer = notify_draw(wm, text, urgency, detail, NULL,
		NULL, (int)(box.width * NOTIFY_MAX_WIDTH), NULL);
	if (buffer == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot draw the message: %s", text);
		return;
	}
	struct wlr_scene_tree *tree = wlr_scene_tree_create(&wm->scene->tree);
	struct wlr_scene_buffer *scene_buffer = tree != NULL
		? wlr_scene_buffer_create(tree, buffer) : NULL;
	if (tree == NULL || scene_buffer == NULL) {
		wlr_scene_node_destroy(&tree->node);
		wlr_buffer_drop(buffer);
		wlr_log(WLR_ERROR, "wet: cannot draw the message: %s", text);
		return;
	}
	wlr_buffer_drop(buffer);
	// The plate's corners are the windows': one `radius` for everything the
	// compositor draws, or a rounded window next to a square toast
	if (!fx_corner_radii_is_empty(&wm->corner_radii)) {
		wlr_scene_buffer_set_corner_radii(scene_buffer, wm->corner_radii);
	}
	wm->notify.tree = tree;
	wm->notify.scene_buffer = scene_buffer;
	wm->notify.width = scene_buffer->buffer != NULL
		? scene_buffer->buffer->width : 0;
	wm->notify.height = scene_buffer->buffer != NULL
		? scene_buffer->buffer->height : 0;
	wm->notify.seq = ++wm->notify.sequence;
	notify_stack_place(wm);

	if (wm->notify.timer == NULL) {
		wm->notify.timer = wl_event_loop_add_timer(
			wl_display_get_event_loop(wm->display), notify_timeout, wm);
	}
	if (wm->notify.timer != NULL) {
		wl_event_source_timer_update(wm->notify.timer,
			wm->config.notify_timeout);
	}
	// The sound is part of the message and not of the plate: it plays while
	// the plate is up, and `suppress-sound` is a client asking for a silent
	// notification
	if (detail != NULL && !detail->suppress_sound) {
		const char *name = detail->sound_name;
		const char *file = detail->sound_file;
		if (name == NULL && file == NULL) {
			// The client asked for the message and not for a sound: the file's
			// fallback for this urgency, or silence. A `/` in it is a file — a
			// path is not a name the sound theme has — and anything else is a
			// name
			const char *fallback = wm->config.notify_sound[urgency];
			if (fallback[0] != '\0') {
				if (strchr(fallback, '/') != NULL) {
					file = fallback;
				} else {
					name = fallback;
				}
			}
		}
		sound_play(wm, file, name);
	}
#endif
}

static void notify_osd_dismiss(struct wm *wm) {
	if (wm->notify.osd.tree != NULL) {
		wlr_scene_node_destroy(&wm->notify.osd.tree->node);
		wm->notify.osd.tree = NULL;
	}
	wm->notify.osd.scene_buffer = NULL;
	wm->notify.osd.blur = NULL;
	wm->notify.osd.bar = NULL;
	wm->notify.osd.has_box = false;
	// The toast, if it is up, moves up into the place the OSD left
	notify_stack_place(wm);
}

static int notify_osd_timeout(void *data) {
	struct wm *wm = data;
	// Not a notification: no history entry, no bus close, just off the screen
	notify_osd_dismiss(wm);
	return 0;
}

void notify_osd(struct wm *wm, const char *name, const char *text, int value) {
	if (value < 0) {
		value = 0;
	}
	if (value > OSD_VALUE_MAX) {
		value = OSD_VALUE_MAX;
	}
	// `osd_timeout = 0` is the effect off, and a build without a font has
	// nothing to draw: the caller's log line is all there is
	if (wm->config.osd_timeout == 0 || !wm->notify.text) {
		return;
	}
#ifdef HAVE_FCFT
	struct wlr_box box;
	if (!notify_box(wm, &box)) {
		wlr_log(WLR_INFO, "wet: no screen yet, no OSD");
		return;
	}
	notify_osd_dismiss(wm);
	bool blur = wm->blur_passes > 0 && wm->blur_radius > 0;
	// With the blur on, an opaque plate would hide it: the default colour
	// gets an alpha a person can see the backdrop through, and a colour the
	// config already gave an alpha keeps its own
	uint32_t background = wm->config.osd_color;
	if (blur && (background >> 24) == 0xff) {
		background = (0xc7u << 24) | (background & 0x00ffffffu);
	}
	struct wlr_buffer *buffer = notify_draw(wm, text, NOTIFY_NORMAL, NULL,
		&wm->config.osd_text_color, &background, -1, name);
	if (buffer == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot draw the OSD: %s", text);
		return;
	}
	struct wlr_scene_tree *tree = wlr_scene_tree_create(&wm->scene->tree);
	// The OSD's own radius, or the windows' when none was set
	struct fx_corner_radii osd_radii = wm->config.osd_radius < 0
		? wm->corner_radii : corner_radii_all(wm->config.osd_radius);
	// The blur node is the first child of the tree, so it is under the plate,
	// and the same size and corners: what shows through the plate is blurred
	struct wlr_scene_blur *osd_blur = NULL;
	if (tree != NULL && blur) {
		osd_blur = wlr_scene_blur_create(tree, buffer->width,
			buffer->height);
		if (osd_blur != NULL && !fx_corner_radii_is_empty(&osd_radii)) {
			wlr_scene_blur_set_corner_radii(osd_blur, osd_radii);
		}
	}
	struct wlr_scene_buffer *scene_buffer = tree != NULL
		? wlr_scene_buffer_create(tree, buffer) : NULL;
	wlr_buffer_drop(buffer);
	if (tree == NULL || scene_buffer == NULL) {
		if (tree != NULL) {
			wlr_scene_node_destroy(&tree->node);
		}
		wlr_log(WLR_ERROR, "wet: cannot draw the OSD: %s", text);
		return;
	}
	if (!fx_corner_radii_is_empty(&osd_radii)) {
		wlr_scene_buffer_set_corner_radii(scene_buffer, osd_radii);
	}
	wm->notify.osd.tree = tree;
	wm->notify.osd.scene_buffer = scene_buffer;
	wm->notify.osd.blur = osd_blur;
	wm->notify.osd.width = scene_buffer->buffer != NULL
		? scene_buffer->buffer->width : 0;
	wm->notify.osd.height = scene_buffer->buffer != NULL
		? scene_buffer->buffer->height : 0;
	wm->notify.osd.seq = ++wm->notify.sequence;
	notify_stack_place(wm);
	struct wlr_box placed = wm->notify.osd.box;

	// The bar is the plate's inner width: `value` of 100 fills it, and the
	// fill is the message colour on the plate the toast uses. The message's
	// own box is also its bottom padding, so the bar sits in that padding.
	// Above 100 (a PipeWire boost up to OSD_VALUE_MAX) the bar stays full and
	// the text carries the number
	int inner = placed.width - 2 * NOTIFY_PAD;
	if (inner < 0) {
		inner = 0;
	}
	int bar_width = inner * value / 100;
	if (bar_width > inner) {
		bar_width = inner;
	}
	float color[4];
	color_rgba(wm->config.osd_bar_color, color);
	wm->notify.osd.bar = wlr_scene_rect_create(tree, bar_width,
		OSD_BAR_HEIGHT, color);
	if (wm->notify.osd.bar != NULL) {
		// A gradient from the bar's colour to its end colour: with the same
		// colour in both stops it is the solid bar the OSD always had
		float stops[8];
		color_rgba(wm->config.osd_bar_color, &stops[0]);
		color_rgba(wm->config.osd_bar_end_color, &stops[4]);
		struct fx_gradient gradient = {
			.kind = FX_GRADIENT_LINEAR,
			.angle = 90,
			.range = { .x = 0, .y = 0, .width = bar_width,
				.height = OSD_BAR_HEIGHT },
			.origin = { 0.5f, 0.5f },
			.blend = true,
			.colors_size = 2,
			.colors = stops,
		};
		wlr_scene_rect_set_gradient(wm->notify.osd.bar, &gradient);
		wlr_scene_node_set_position(&wm->notify.osd.bar->node,
			placed.x + NOTIFY_PAD,
			placed.y + placed.height - OSD_BAR_MARGIN - OSD_BAR_HEIGHT);
		if (bar_width <= 0) {
			wlr_scene_node_set_enabled(&wm->notify.osd.bar->node, false);
		}
	}

	if (wm->notify.osd.timer == NULL) {
		wm->notify.osd.timer = wl_event_loop_add_timer(
			wl_display_get_event_loop(wm->display), notify_osd_timeout, wm);
	}
	if (wm->notify.osd.timer != NULL) {
		wl_event_source_timer_update(wm->notify.osd.timer,
			wm->config.osd_timeout);
	}
#endif
}

void notify_error_clear(struct wm *wm) {
	if (wm->notify.sticky) {
		notify_plates_destroy(wm);
	}
	// A held-back error is not on screen yet: a config that reloads before the
	// first output has nothing to be shown on either
	if (wm->notify.has_pending && wm->notify.pending_sticky) {
		wm->notify.has_pending = false;
		wm->notify.pending_sticky = false;
	}
}

/* The error plates, one per enabled output, placed where the outputs are now.
 * The buffer is drawn once by notify_error() and shared; a new output gets its
 * plate here, an output switched off keeps its plate disabled, and the boxes
 * follow a layout change */
void notify_error_refresh(struct wm *wm) {
	if (!wm->notify.sticky) {
		return;
	}
#ifdef HAVE_FCFT
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		struct notify_plate *plate = NULL, *found;
		wl_list_for_each(found, &wm->notify.plates, link) {
			if (found->output == output) {
				plate = found;
				break;
			}
		}
		if (output->off) {
			if (plate != NULL && plate->tree != NULL) {
				wlr_scene_node_destroy(&plate->tree->node);
				plate->tree = NULL;
				plate->buffer = NULL;
				plate->has_box = false;
			}
			continue;
		}
		if (wm->notify.error_buffer == NULL) {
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
			wl_list_insert(&wm->notify.plates, &plate->link);
		}
		if (plate->tree == NULL) {
			plate->tree = wlr_scene_tree_create(&wm->scene->tree);
			plate->buffer = plate->tree != NULL
				? wlr_scene_buffer_create(plate->tree,
					wm->notify.error_buffer) : NULL;
			if (plate->tree == NULL || plate->buffer == NULL) {
				if (plate->tree != NULL) {
					wlr_scene_node_destroy(&plate->tree->node);
				}
				plate->tree = NULL;
				plate->buffer = NULL;
				continue;
			}
			if (!fx_corner_radii_is_empty(&wm->corner_radii)) {
				wlr_scene_buffer_set_corner_radii(plate->buffer,
					wm->corner_radii);
			}
			plate->width = wm->notify.error_buffer->width;
			plate->height = wm->notify.error_buffer->height;
		}
		notify_place_size(plate->buffer, plate->width, plate->height,
			&screen, 0, &plate->box);
		plate->has_box = true;
	}
#endif
}

void notify_error(struct wm *wm, const char *text) {
	// The toast that was on screen belongs to a client and goes into the
	// history; the error replaces it and is never recorded
	history_record(wm);
	notify_dismiss(wm);
	snprintf(wm->notify.error, sizeof(wm->notify.error), "%s", text);
	if (!wm->notify.text) {
		// No font: the log line the caller wrote is the whole message
		return;
	}
	// No screen yet: held for the first output, like the toast. The first
	// output is the first chance to draw it on every screen there is
	bool any = false;
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (!output->off) {
			any = true;
			break;
		}
	}
	if (wm->notify.timer != NULL) {
		wl_event_source_timer_update(wm->notify.timer, 0);
	}
	if (!any) {
		snprintf(wm->notify.pending, sizeof(wm->notify.pending), "%s", text);
		wm->notify.pending_urgency = NOTIFY_CRITICAL;
		wm->notify.has_pending = true;
		wm->notify.pending_sticky = true;
		return;
	}
#ifdef HAVE_FCFT
	struct wlr_buffer *buffer = notify_draw(wm, text, NOTIFY_CRITICAL, NULL,
		NULL, NULL, -1, NULL);
	if (buffer == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot draw the error: %s", text);
		return;
	}
	wm->notify.error_buffer = buffer;
	wm->notify.sticky = true;
	notify_error_refresh(wm);
#endif
}

void notify_output_gone(struct wm *wm, struct output *output) {
	struct notify_plate *plate, *next;
	wl_list_for_each_safe(plate, next, &wm->notify.plates, link) {
		if (plate->output == output) {
			if (plate->tree != NULL) {
				wlr_scene_node_destroy(&plate->tree->node);
			}
			wl_list_remove(&plate->link);
			free(plate);
		}
	}
}

void notify_pending_show(struct wm *wm) {
	if (!wm->notify.has_pending) {
		return;
	}
	wm->notify.has_pending = false;
	char text[sizeof(wm->notify.pending)];
	snprintf(text, sizeof(text), "%s", wm->notify.pending);
	if (wm->notify.pending_sticky) {
		wm->notify.pending_sticky = false;
		notify_error(wm, text);
		return;
	}
	notify_show(wm, text, (enum notify_urgency)wm->notify.pending_urgency,
			NULL);
}

bool notify_init(struct wm *wm) {
	wl_list_init(&wm->notify.plates);
#ifdef HAVE_FCFT
	wm->notify.text = text_init();
	return true;
#else
	return false;
#endif
}

void notify_fini(struct wm *wm) {
	notify_dismiss(wm);
	notify_osd_dismiss(wm);
	if (wm->notify.timer != NULL) {
		wl_event_source_remove(wm->notify.timer);
		wm->notify.timer = NULL;
	}
	if (wm->notify.osd.timer != NULL) {
		wl_event_source_remove(wm->notify.osd.timer);
		wm->notify.osd.timer = NULL;
	}
	wm->notify.text = false;
}
