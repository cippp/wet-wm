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

/* No message is wider than this share of the output: a config error is a
 * sentence, and a plate across the whole screen is not a notification */
#define NOTIFY_MAX_WIDTH 0.8

static void notify_dismiss(struct wm *wm) {
	if (wm->notify.tree != NULL) {
		wlr_scene_node_destroy(&wm->notify.tree->node);
		wm->notify.tree = NULL;
	}
	wm->notify.has_box = false;
}

#ifdef HAVE_FCFT

/* The theme the icons come from: the config's name, or the one the desktop is
 * set to. GTK's `settings.ini` is where every bar reads it, and `hicolor` is the
 * one every theme inherits, so a machine that says nothing still has the
 * specification's fallback */
static void icon_theme_name(struct wm *wm, char *out, size_t len) {
	if (wm->config.icon_theme[0] != '\0') {
		snprintf(out, len, "%s", wm->config.icon_theme);
		return;
	}
	const char *home = getenv("HOME");
	char path[PATH_MAX];
	snprintf(path, sizeof(path), "%s/gtk-3.0/settings.ini",
		home != NULL ? home : "");
	FILE *file = fopen(path, "r");
	if (file == NULL) {
		snprintf(out, len, "hicolor");
		return;
	}
	snprintf(out, len, "hicolor");
	char line[512];
	while (fgets(line, sizeof(line), file) != NULL) {
		char *value = strchr(line, '=');
		if (value == NULL
				|| strncmp(line, "gtk-icon-theme-name", 19) != 0) {
			continue;
		}
		value++;
		while (*value == ' ' || *value == '\t') {
			value++;
		}
		size_t length = strcspn(value, "\r\n");
		value[length] = '\0';
		if (*value == '"' || *value == '\'') {
			value++;
			value[strcspn(value, "\"'")] = '\0';
		}
		if (*value != '\0') {
			snprintf(out, len, "%s", value);
		}
		break;
	}
	fclose(file);
}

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
		struct icon_image *image) {
	if (wm->config.notify_icon_size <= 0) {
		return false;
	}
	char err[256] = "";
	char theme_name[ICON_THEME_MAX];
	icon_theme_name(wm, theme_name, sizeof(theme_name));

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
		found = icon_lookup(&theme, name, wm->config.notify_icon_size, image,
			err, sizeof(err));
		if (!found) {
			found = icon_without_suffix(&theme, name,
				wm->config.notify_icon_size, image);
		}
		if (!found && strcmp(name, app_id) != 0) {
			found = icon_lookup(&theme, app_id, wm->config.notify_icon_size,
				image, err, sizeof(err));
		}
	}
	if (!found && app_icon != NULL && app_icon[0] != '\0') {
		found = icon_lookup(&theme, app_icon, wm->config.notify_icon_size,
			image, err, sizeof(err));
		if (!found) {
			found = icon_without_suffix(&theme, app_icon,
				wm->config.notify_icon_size, image);
		}
	}
	icon_theme_fini(&theme);
	return found;
}

/* The message, drawn into pixels by the text module: the plate's colour under the
 * whole box and the line over it. The colours are the config's, read here rather
 * than at start-up, because the config is loaded after this module is
 * initialized — and a critical message is the critical pair */
static struct wlr_buffer *notify_draw(struct wm *wm, const char *text,
		enum notify_urgency urgency, const struct notify_detail *detail) {
	bool critical = urgency >= NOTIFY_CRITICAL;
	uint32_t foreground = critical ? wm->config.notify_critical_text_color
		: wm->config.notify_text_color;
	uint32_t background = critical ? wm->config.notify_critical_color
		: wm->config.notify_color;
	// The client's own pixels first, if it sent any: a client that hands over a
	// picture means that picture, and the theme is what a client with no
	// picture falls back to
	struct icon_image icon;
	bool has_icon = false;
	bool moved = false;
	if (detail != NULL && detail->image != NULL
			&& wm->config.notify_icon_size > 0) {
		icon.pixels = detail->image;
		icon.width = detail->image_width;
		icon.height = detail->image_height;
		has_icon = true;
	} else {
		has_icon = notify_icon(wm, detail != NULL ? detail->app_id : NULL,
			detail != NULL ? detail->app_icon : NULL, &icon);
		moved = has_icon;
	}
	// The toast's own pattern, or the session's one font when the file names
	// no `notify_font`: a message is read standing up, a title bar next to the
	// window it names, and that is a size apart more often than a font apart
	struct fcft_font *font = text_font(wm->config.notify_font[0] != '\0'
			? wm->config.notify_font : wm->config.font);
	struct wlr_buffer *buffer = text_draw_icon(font, text, foreground,
		background, NOTIFY_PAD, -1, has_icon ? &icon : NULL,
		NOTIFY_ICON_GAP);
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

/* The middle of the top edge, as wide as its message. A message wider than most
 * of the screen is drawn smaller rather than off the edge: a config error is a
 * line, and a line nobody can finish reading is not a message */
static void notify_place(struct wm *wm, struct wlr_scene_buffer *scene_buffer,
		const struct wlr_box *box) {
	int width = scene_buffer->dst_width > 0 ? scene_buffer->dst_width
		: scene_buffer->buffer != NULL ? scene_buffer->buffer->width : 0;
	int height = scene_buffer->dst_height > 0 ? scene_buffer->dst_height
		: scene_buffer->buffer != NULL ? scene_buffer->buffer->height : 0;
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
	wlr_scene_node_set_position(&wm->notify.tree->node, x,
		box->y + NOTIFY_MARGIN);
	// Where the plate ended up, as drawn: the pointer's click test, and the
	// same box a screenshot of the plate would have
	wm->notify.box = (struct wlr_box){ .x = x, .y = box->y + NOTIFY_MARGIN,
		.width = width, .height = height };
	wm->notify.has_box = true;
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
	struct wlr_buffer *buffer = notify_draw(wm, text, urgency, detail);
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
	if (!corner_radii_is_empty(wm->corner_radii)) {
		wlr_scene_buffer_set_corner_radii(scene_buffer, wm->corner_radii);
	}
	wm->notify.tree = tree;
	struct wlr_box box;
	if (notify_box(wm, &box)) {
		notify_place(wm, scene_buffer, &box);
	}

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

bool notify_init(struct wm *wm) {
#ifdef HAVE_FCFT
	wm->notify.text = text_init();
	return true;
#else
	return false;
#endif
}

void notify_fini(struct wm *wm) {
	notify_dismiss(wm);
	if (wm->notify.timer != NULL) {
		wl_event_source_remove(wm->notify.timer);
		wm->notify.timer = NULL;
	}
	wm->notify.text = false;
}
