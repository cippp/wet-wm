/*
 * The three files the compositor leaves in $XDG_RUNTIME_DIR/wet.
 *
 * `state` says what is happening now — the outputs, the workspaces and the
 * windows — one record per line, with the first word saying what the line is and
 * the free text (a title) last, so `grep` and `awk '{print $1}'` can read it
 * without a parser. `settings` is the config in effect, written in the config
 * file's own syntax: the channel can move a number or switch an effect, and the
 * file that describes the session has to say so. `session` is the working side
 * of the same session — the workspaces and the windows, in lines that are read
 * back as well as written: a `sed` on a workspace's `layout`, `mfact` or
 * `nmaster`, or on a client's `workspace`, `output` or `layout`, is the shell's
 * way into the session without a socket or a helper. `session` parses back into
 * the same fields, so it is a description and not a log.
 *
 * `state` is output only: nothing reads it back, so there is no precedence to
 * decide and a damaged file is thrown away and written again at the next change.
 * `settings` and `session` are both — what the compositor is set to, and the
 * live way to change it: both are watched here with inotify on the directory, and
 * an edit applies when it is written.
 * The config file is still read at startup and on `reload`, which is where "put
 * it back the way the file says" comes from; nothing else reads it, so there is
 * one watcher and one answer to what is in effect. That is also why these are
 * in /run and not in ~/.config — a session's state is not a setting, and
 * bringing it back after a restart is a different feature (session restore) with
 * a switch of its own.
 *
 * Written atomically — a `<file>.<pid>.new` file and a `rename` — because a
 * reader that opens one while it is being written (a bar, a script, `watch
 * cat`) must not see half of it, and the pid in the temp name keeps two
 * writers (the compositor and a script) off the same file. A change is written when it happens and not once per frame: the
 * calls are in the few places something changes (a window maps, the focus moves,
 * a workspace is switched, a setting is applied), so a frame that draws the same
 * state writes nothing.
 */

#include "wm.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

/* A string built a piece at a time: the state of a session with a few dozen
 * windows is a few kilobytes, and a growable buffer is less code than counting
 * the lines before writing them */
struct text {
	char *data;
	size_t length;
	size_t capacity;
	bool failed;
};

static void text_add(struct text *text, const char *format, ...) {
	va_list args;

	if (text->failed) {
		return;
	}
	va_start(args, format);
	int needed = vsnprintf(NULL, 0, format, args);
	va_end(args);
	if (needed < 0) {
		text->failed = true;
		return;
	}
	size_t want = text->length + (size_t)needed + 1;
	if (want > text->capacity) {
		size_t capacity = text->capacity > 0 ? text->capacity : 1024;
		while (capacity < want) {
			capacity *= 2;
		}
		char *data = realloc(text->data, capacity);
		if (data == NULL) {
			text->failed = true;
			return;
		}
		text->data = data;
		text->capacity = capacity;
	}
	va_start(args, format);
	vsnprintf(text->data + text->length, (size_t)needed + 1, format, args);
	va_end(args);
	text->length += (size_t)needed;
}

/* One byte at a time, for text that has to be cleaned as it is added */
static void text_add_char(struct text *text, char c) {
	if (text->failed) {
		return;
	}
	if (text->length + 2 > text->capacity) {
		size_t capacity = text->capacity > 0 ? text->capacity : 1024;
		while (capacity < text->length + 2) {
			capacity *= 2;
		}
		char *data = realloc(text->data, capacity);
		if (data == NULL) {
			text->failed = true;
			return;
		}
		text->data = data;
		text->capacity = capacity;
	}
	text->data[text->length++] = c;
	text->data[text->length] = '\0';
}

/* Free text in a line of `state`: one record per line means a newline or another
 * control character would split it, so those become spaces (and an app_id, which
 * is one token, has every whitespace turned into `_`). Ordinary spaces stay, so
 * a title reads as the title and a workspace name keeps its words */
static void text_add_clean(struct text *text, const char *value, bool token) {
	for (const char *p = value; *p != '\0'; p++) {
		unsigned char c = (unsigned char)*p;
		if (c < 0x20 || c == 0x7f) {
			c = token ? '_' : ' ';
		} else if (token && isspace(c)) {
			c = '_';
		}
		text_add_char(text, (char)c);
	}
}

/* The whole file or nothing: the new text goes next to the old one and is
 * renamed over it, which is one `rename` for a reader and never a half-written
 * line. A failure is logged once and not retried here — the next change writes
 * the whole thing again. */
static void file_write(const char *path, const struct text *text) {
	// Sized to the path and the pid, so the name cannot be cut and the compiler
	// has nothing to warn about: `.`, at most ten digits, `.new` and the NUL
	size_t size = strlen(path) + 16;
	char *temporary = malloc(size);
	if (temporary == NULL) {
		wlr_log(WLR_ERROR, "wet: %s: out of memory", path);
		return;
	}
	// The pid in the name: a script writing the same file at the same time
	// opens its own temp and not this one, so the two writes cannot mix
	snprintf(temporary, size, "%s.%d.new", path, (int)getpid());
	if (text->failed) {
		wlr_log(WLR_ERROR, "wet: %s: out of memory, not written", path);
		return;
	}
	FILE *file = fopen(temporary, "w");
	if (file == NULL) {
		wlr_log(WLR_ERROR, "wet: %s: %s", temporary, strerror(errno));
		free(temporary);
		return;
	}
	bool ok = text->data == NULL
		|| fputs(text->data, file) >= 0;
	if (fclose(file) != 0) {
		ok = false;
	}
	if (!ok) {
		wlr_log(WLR_ERROR, "wet: %s: not written", temporary);
		remove(temporary);
		free(temporary);
		return;
	}
	if (rename(temporary, path) != 0) {
		wlr_log(WLR_ERROR, "wet: %s: %s", path, strerror(errno));
		remove(temporary);
	}
	free(temporary);
}

static int workspace_windows(struct wm *wm, int workspace) {
	struct client *client;
	int count = 0;

	wl_list_for_each(client, &wm->clients, link) {
		if (client->mapped && client->workspace == workspace) {
			count++;
		}
	}
	return count;
}

static const char *window_state_name(enum window_state state) {
	switch (state) {
	case WINDOW_MAXIMIZED:
		return "maximized";
	case WINDOW_FULLSCREEN:
		return "fullscreen";
	case WINDOW_NORMAL:
		break;
	}
	return "normal";
}

/* What is happening now. The order is fixed so a scenario can read the lines
 * instead of searching them: the outputs in layout order, the workspaces the
 * session has by number, then the windows in the order the layout walks them — the master
 * column first, because that is the head of the client list. A field that has
 * nothing to say is `-`, so a line never loses its shape.
 *
 * The line is the contract (docs/wet-wm.md, `test/state_format.py`): the keys
 * are stable words, `app_id` is one token, the optional `sticky` flag comes
 * before `title`, and `title` is the rest of the line — spaces, quotes and all,
 * with control characters made spaces so one window is always one line. */
static void state_write(struct wm *wm) {
	struct text text = {0};

	text_add(&text, "wet state 2\n");
	// The session line: which process wrote this and how many writes it has
	// made. `wet --ls` reads the pid to warn about a state left by a session
	// that ended, and a poller reads the seq to skip a state it already saw
	wm->state_seq++;
	text_add(&text, "wet session pid %d seq %llu\n", (int)getpid(),
		wm->state_seq);
	text_add(&text, "current workspace %d\n", wm->workspace);

	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		struct wlr_box box;
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output,
			&box);
		text_add(&text, "output ");
		text_add_clean(&text, output->wlr_output->name, true);
		text_add(&text, " %dx%d at %d,%d %s\n",
			output->wlr_output->width, output->wlr_output->height,
			box.x, box.y,
			output->off || !output->wlr_output->enabled
				? "disabled" : "enabled");
	}

	for (int i = 0; i < wm->workspace_count; i++) {
		struct workspace *workspace = &wm->workspaces[i];
		const char *name = wm->workspace_name[i][0] != '\0'
			? wm->workspace_name[i] : "-";
		// mfact is a fraction of the width; a percent is what `setmfact`
		// speaks and what a person reads
		int mfact = (int)(workspace->mfact * 100.0f + 0.5f);
		text_add(&text, "workspace %d ", i + 1);
		text_add_clean(&text, name, false);
		text_add(&text, " %s mfact %d nmaster %d windows %d\n",
			layout_to_name(workspace->layout), mfact,
			workspace->nmaster, workspace_windows(wm, i + 1));
	}

	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		const char *app_id = client_app_id(client);
		const char *title = client_title(client);
		// Which screen is drawing it, which the workspace alone cannot say:
		// the workspaces are global, so two windows on workspace 1 can be on
		// two monitors. A window the layout does not put on any of them has
		// nothing to name
		struct output *screen = output_of_client(wm, client);
		const char *output = screen != NULL
			? screen->wlr_output->name : "-";
		// The box the window's surface has — the group's node, which is the
		// surface's corner, and what the last configure gave it, or what the
		// surface itself has when nothing configured it (a window placed at
		// the size it asked for, which is every window on a floating
		// workspace) — and the size it asked for when it mapped: the two
		// numbers a person needs to see whether the layout stretched a window
		// or the window kept its own
		struct wlr_box box = drawn_box(client);
		text_add(&text, "client %d workspace %d output ", client->id,
			client->workspace);
		text_add_clean(&text, output, true);
		text_add(&text, " %s %s %s geom %d,%d %dx%d wanted %dx%d app_id ",
			// A window waiting for the title its rules ask about is drawn where
			// a float goes, so it is a float in the state as well
			client->floating || client->rules_wait ? "float" : "tile",
			wm->focused == client->id ? "focused" : "unfocused",
			window_state_name(client->state),
			box.x, box.y, box.width, box.height,
			client->wanted.width, client->wanted.height);
		text_add_clean(&text, app_id[0] != '\0' ? app_id : "-", true);
		if (client->sticky) {
			text_add(&text, " sticky");
		}
		// A rule's `spawn` matched this window: the script ran for it (or was
		// held back by the grace window) and the script can tell which windows
		// are the rule's own from this flag
		if (client->rule_spawned) {
			text_add(&text, " spawned");
		}
		text_add(&text, " title ");
		text_add_clean(&text, title[0] != '\0' ? title : "-", false);
		text_add(&text, "\n");
	}

	file_write(wm->state_path, &text);
	free(text.data);
}

/* The config in effect: the values the file and the defaults left in `wm->config`,
 * with the numbers a channel command has moved since. Every one of them is
 * already a field of the compositor, so what is written here is what the
 * compositor is using, not what it used to read. */
/* One row per knob the channel can move: the field's offset in `struct config`
 * (what `settings` dumps) and in `struct wm` (what the compositor is using).
 * A table and not one line per field, because a line can be forgotten and a
 * forgotten line is a knob that resets to the file's value the next time
 * `settings` is written — silently, and only after a reload or a window. The
 * test (`test/settings_effective.py`) walks the channel's settable knobs and
 * reads `settings` back, so a new knob without a row fails there. */
struct effective_field {
	size_t config_offset;
	size_t wm_offset;
	size_t size;
};

#define EFFECTIVE(name) { \
	offsetof(struct config, name), offsetof(struct wm, name), \
	sizeof(((struct config *)0)->name) }

static const struct effective_field effective_fields[] = {
	EFFECTIVE(gaps),
	EFFECTIVE(out_gaps),
	EFFECTIVE(border_width),
	EFFECTIVE(smart_border),
	EFFECTIVE(gradient),
	EFFECTIVE(gradient_angle),
	EFFECTIVE(gradient_from),
	EFFECTIVE(gradient_to),
	EFFECTIVE(border_unfocused),
	EFFECTIVE(frame),
	EFFECTIVE(blur_passes),
	EFFECTIVE(blur_radius),
	EFFECTIVE(blur_style),
	EFFECTIVE(shadow_sigma),
	EFFECTIVE(glow),
	EFFECTIVE(glow_range),
	EFFECTIVE(glow_power),
	EFFECTIVE(glow_color),
	EFFECTIVE(warp_amplitude),
	EFFECTIVE(drag_fade),
	EFFECTIVE(drag_opaque),
	EFFECTIVE(drag_blur_mesh),
	EFFECTIVE(opacity),
	EFFECTIVE(opacity_effects),
	EFFECTIVE(opacity_mode),
	EFFECTIVE(opacity_unfocused),
	EFFECTIVE(theater_focus),
	EFFECTIVE(corner_radii),
	EFFECTIVE(animations_ms),
	EFFECTIVE(focus_transition),
	EFFECTIVE(workspace_transition),
	EFFECTIVE(animation_ms),
	EFFECTIVE(blur_cache),
};

static void settings_effective(struct wm *wm, struct config *effective) {
	*effective = wm->config;
	const char *source = (const char *)wm;
	char *target = (char *)effective;
	for (size_t i = 0;
			i < sizeof(effective_fields) / sizeof(effective_fields[0]);
			i++) {
		const struct effective_field *field = &effective_fields[i];
		memcpy(target + field->config_offset,
			source + field->wm_offset, field->size);
	}
	if (wm->background_set) {
		// The backdrop as it is drawn: a channel command can change its kind
		// and its colours, but only a config line names a picture, so the path
		// stays what the file said
		effective->background.kind = wm->background.kind;
		effective->background.a = wm->background.a;
		effective->background.b = wm->background.b;
		effective->background.cell = wm->background.cell;
		effective->background.angle = wm->background.angle;
		effective->background.fit = wm->background.fit;
	} else {
		// `kill_wallpaper`: no backdrop at all, which is the black the output
		// clears to. The file has no word for "none", and black is what is on
		// screen, so that is what it says
		memset(&effective->background, 0, sizeof(effective->background));
		effective->background.kind = BACKGROUND_SOLID;
		effective->background.a = 0xff000000;
	}
}

/* Whether the file already has exactly these bytes: a rewrite of the same text
 * is a rename with a new mtime under a reader. */
static bool text_same_file(const char *path, const struct text *text) {
	if (text->failed) {
		return false;
	}
	const char *data = text->data != NULL ? text->data : "";
	size_t length = text->length;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		return false;
	}
	char buffer[4096];
	size_t offset = 0;
	bool same = true;
	ssize_t n;
	while ((n = read(fd, buffer, sizeof(buffer))) > 0) {
		if (offset > length || (size_t)n > length - offset
				|| memcmp(data + offset, buffer, (size_t)n) != 0) {
			same = false;
			break;
		}
		offset += (size_t)n;
	}
	if (n < 0) {
		same = false;
	}
	close(fd);
	return same && offset == length;
}

/* Whether the file on disk still has the content the compositor last read or
 * wrote. If it does not, an edit is waiting for the watcher, and a write here
 * would put what was in effect a moment ago over it — the edit is gone without
 * a line in the log. */
static bool file_unchanged(const char *path, const struct config_stamp *stamp) {
	struct config_stamp now;

	config_stamp_get(path, &now);
	return config_stamp_same(&now, stamp);
}

static void settings_write(struct wm *wm) {
	struct config_location location = {0};
	struct config effective;
	char *dump = NULL;
	size_t dump_length = 0;

	settings_effective(wm, &effective);
	// The dump says where it came from, so it is given the source the compositor
	// read; the inline form has no path and is named by the variable
	location.inline_text = wm->config_inline;
	snprintf(location.text, sizeof(location.text), "%s", wm->config_path);

	FILE *stream = open_memstream(&dump, &dump_length);
	if (stream == NULL) {
		wlr_log(WLR_ERROR, "wet: settings: %s", strerror(errno));
		return;
	}
	config_dump(&effective, &location, stream);
	if (fclose(stream) != 0) {
		wlr_log(WLR_ERROR, "wet: settings: %s", strerror(errno));
		free(dump);
		return;
	}

	struct text text = {0};
	// The dump's own first line says it is the config in effect, which is the
	// file's title; what it cannot say is that this one is read back
	text_add(&text, "# written by the compositor, and read back: a session's\n"
		"# settings, in the config file's syntax. Edit this file and the\n"
		"# session takes it a second later; the config file is read at\n"
		"# startup and on `reload`, and `reload` is what puts it back\n");
	text_add(&text, "%s", dump);
	free(dump);

	// The bytes the file should have are already there: no rename, no new
	// mtime. Otherwise an edit that landed while this state was being built
	// stays for the watcher instead of being overwritten by the older dump
	if (!text_same_file(wm->settings_path, &text)
			&& file_unchanged(wm->settings_path, &wm->settings_stamp)) {
		file_write(wm->settings_path, &text);
		// The bytes this write put there, not whatever a `stat` says after it:
		// an edit between the rename and the stamp is still the person's edit
		config_stamp_set(&wm->settings_stamp, text.data, text.length);
	}
	free(text.data);
}

/* The session as it stands: the workspaces' layout, mfact and nmaster, and
 * every window's workspace, output and float flag. It is the file a person
 * edits with `sed`, so it has its own small syntax and its header says what
 * the lines mean; it is rewritten only when the text changed. */
static void session_write(struct wm *wm) {
	if (wm->session_path[0] == '\0' || wm->shutting_down) {
		return;
	}
	struct text text = {0};
	text_add(&text,
		"# wet session: the workspaces and windows, written by the compositor\n"
		"# and read back. Edit a line and it applies when it is written:\n"
		"#   workspace <n> layout <name> mfact <percent> nmaster <n>\n"
		"#   client <id> workspace <n> output <name> layout <tile|float>\n"
		"# Add `close` to a client line to ask that window to close. The count\n"
		"# of windows is in `state`.\n");
	for (int i = 0; i < wm->workspace_count; i++) {
		struct workspace *workspace = &wm->workspaces[i];
		int mfact = (int)(workspace->mfact * 100.0f + 0.5f);
		text_add(&text,
			"workspace %d layout %s mfact %d nmaster %d\n",
			i + 1, layout_to_name(workspace->layout), mfact,
			workspace->nmaster);
	}
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		struct output *screen = output_of_client(wm, client);
		const char *output = screen != NULL
			? screen->wlr_output->name : "-";
		text_add(&text, "client %d workspace %d output ", client->id,
			client->workspace);
		text_add_clean(&text, output, true);
		text_add(&text, " layout %s\n",
			client->floating ? "float" : "tile");
	}
	if (!text_same_file(wm->session_path, &text)
			&& file_unchanged(wm->session_path, &wm->session_stamp)) {
		file_write(wm->session_path, &text);
		config_stamp_set(&wm->session_stamp, text.data, text.length);
	}
	free(text.data);
}

struct session_workspace {
	bool seen;
	int index;
	bool has_layout;
	enum layout layout;
	bool has_mfact;
	int mfact;
	bool has_nmaster;
	int nmaster;
};

struct session_client {
	int id;
	bool has_workspace;
	int workspace;
	bool has_output;
	char output[128];
	bool has_layout;
	bool floating;
	bool close;
};

static bool session_error(char *err, size_t errlen, const char *format, ...) {
	va_list args;
	va_start(args, format);
	vsnprintf(err, errlen, format, args);
	va_end(args);
	return false;
}

static bool session_int(const char *text, int min, int max, int *out) {
	char *end = NULL;
	errno = 0;
	long value = strtol(text, &end, 10);
	if (errno != 0 || end == text || *end != '\0'
			|| value < min || value > max) {
		return false;
	}
	*out = (int)value;
	return true;
}

static struct output *session_output(struct wm *wm, const char *name) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (strcmp(output->wlr_output->name, name) == 0) {
			return output;
		}
	}
	return NULL;
}

/* Parses the whole file before anything moves: a line that does not read is the
 * file not being a request, and the session stays as it is until it does. */
static bool session_apply(struct wm *wm, const char *path, char *err,
		size_t errlen) {
	struct session_workspace workspaces[WORKSPACES] = {0};
	struct session_client *clients = NULL;
	size_t client_count = 0;
	size_t client_cap = 0;
	FILE *file = fopen(path, "r");
	if (file == NULL) {
		return session_error(err, errlen, "%s: %s", path, strerror(errno));
	}
	char *line = NULL;
	size_t capacity = 0;
	ssize_t length;
	int lineno = 0;
	bool ok = true;
	while (ok && (length = getline(&line, &capacity, file)) >= 0) {
		lineno++;
		if (length > 0 && line[length - 1] == '\n') {
			line[length - 1] = '\0';
		}
		char *tokens[64];
		int ntok = 0;
		char *save = NULL;
		for (char *token = strtok_r(line, " \t\r", &save);
				token != NULL;
				token = strtok_r(NULL, " \t\r", &save)) {
			if (ntok >= (int)(sizeof(tokens) / sizeof(tokens[0]))) {
				ok = session_error(err, errlen, "line %d: too many fields",
					lineno);
				break;
			}
			tokens[ntok++] = token;
		}
		if (!ok || ntok == 0 || tokens[0][0] == '#') {
			continue;
		}
		if (strcmp(tokens[0], "workspace") == 0) {
			int index = 0;
			if (ntok < 2 || !session_int(tokens[1], 1,
					wm->workspace_count < WORKSPACES
						? wm->workspace_count : WORKSPACES, &index)) {
				ok = session_error(err, errlen,
					"line %d: workspace needs a number 1..%d", lineno,
					wm->workspace_count);
				break;
			}
			struct session_workspace *update = &workspaces[index - 1];
			update->seen = true;
			update->index = index;
			for (int i = 2; ok && i < ntok; ) {
				if (strcmp(tokens[i], "layout") == 0) {
					enum layout layout;
					if (i + 1 >= ntok
							|| !layout_from_name(tokens[i + 1], &layout)) {
						ok = session_error(err, errlen,
							"line %d: unknown layout after workspace %d",
							lineno, index);
						break;
					}
					update->has_layout = true;
					update->layout = layout;
					i += 2;
				} else if (strcmp(tokens[i], "mfact") == 0) {
					int mfact;
					if (i + 1 >= ntok
							|| !session_int(tokens[i + 1], 10, 90, &mfact)) {
						ok = session_error(err, errlen,
							"line %d: mfact needs a percent 10..90",
							lineno);
						break;
					}
					update->has_mfact = true;
					update->mfact = mfact;
					i += 2;
				} else if (strcmp(tokens[i], "nmaster") == 0) {
					int nmaster;
					if (i + 1 >= ntok
							|| !session_int(tokens[i + 1], 0, 64,
								&nmaster)) {
						ok = session_error(err, errlen,
							"line %d: nmaster needs a number 0..64",
							lineno);
						break;
					}
					update->has_nmaster = true;
					update->nmaster = nmaster;
					i += 2;
				} else {
					ok = session_error(err, errlen,
						"line %d: unknown workspace field `%s`",
						lineno, tokens[i]);
				}
			}
		} else if (strcmp(tokens[0], "client") == 0) {
			int id = 0;
			if (ntok < 2 || !session_int(tokens[1], 1, INT32_MAX, &id)) {
				ok = session_error(err, errlen,
					"line %d: client needs an id", lineno);
				break;
			}
			if (find_client(wm, id) == NULL) {
				ok = session_error(err, errlen,
					"line %d: no client %d", lineno, id);
				break;
			}
			struct session_client update = { .id = id };
			bool any = false;
			for (int i = 2; ok && i < ntok; ) {
				if (strcmp(tokens[i], "workspace") == 0) {
					int workspace;
					if (i + 1 >= ntok
							|| !session_int(tokens[i + 1], 1,
								wm->workspace_count, &workspace)) {
						ok = session_error(err, errlen,
							"line %d: client %d needs a workspace "
							"1..%d", lineno, id,
							wm->workspace_count);
						break;
					}
					update.has_workspace = true;
					update.workspace = workspace;
					any = true;
					i += 2;
				} else if (strcmp(tokens[i], "output") == 0) {
					if (i + 1 >= ntok) {
						ok = session_error(err, errlen,
							"line %d: client %d needs an output",
							lineno, id);
						break;
					}
					struct output *output = session_output(wm,
						tokens[i + 1]);
					if (output == NULL || output->off
							|| !output->wlr_output->enabled) {
						ok = session_error(err, errlen,
							"line %d: no enabled output `%s`",
							lineno, tokens[i + 1]);
						break;
					}
					update.has_output = true;
					snprintf(update.output, sizeof(update.output), "%s",
						tokens[i + 1]);
					any = true;
					i += 2;
				} else if (strcmp(tokens[i], "layout") == 0) {
					if (i + 1 >= ntok
							|| (strcmp(tokens[i + 1], "tile") != 0
								&& strcmp(tokens[i + 1], "float") != 0)) {
						ok = session_error(err, errlen,
							"line %d: client %d layout must be "
							"tile or float", lineno, id);
						break;
					}
					update.has_layout = true;
					update.floating = strcmp(tokens[i + 1], "float") == 0;
					any = true;
					i += 2;
				} else if (strcmp(tokens[i], "close") == 0) {
					update.close = true;
					any = true;
					i += 1;
				} else {
					ok = session_error(err, errlen,
						"line %d: unknown client field `%s`",
						lineno, tokens[i]);
				}
			}
			if (!ok) {
				break;
			}
			if (!any) {
				ok = session_error(err, errlen,
					"line %d: client %d has nothing to change",
					lineno, id);
				break;
			}
			if (client_count == client_cap) {
				size_t new_cap = client_cap == 0 ? 16 : client_cap * 2;
				struct session_client *grown = realloc(clients,
					new_cap * sizeof(*clients));
				if (grown == NULL) {
					ok = session_error(err, errlen, "out of memory");
					break;
				}
				clients = grown;
				client_cap = new_cap;
			}
			clients[client_count++] = update;
		} else {
			ok = session_error(err, errlen, "line %d: unknown line `%s`",
				lineno, tokens[0]);
		}
	}
	free(line);
	fclose(file);
	if (!ok) {
		free(clients);
		return false;
	}

	bool relayout = false;
	bool workspace_changed = false;
	for (int i = 0; i < wm->workspace_count && i < WORKSPACES; i++) {
		struct session_workspace *update = &workspaces[i];
		if (!update->seen) {
			continue;
		}
		struct workspace *workspace = &wm->workspaces[i];
		bool changed = false;
		if (update->has_layout && workspace->layout != update->layout) {
			workspace->layout = update->layout;
			changed = true;
		}
		if (update->has_mfact) {
			int current = (int)(workspace->mfact * 100.0f + 0.5f);
			if (current != update->mfact) {
				workspace->mfact = update->mfact / 100.0f;
				changed = true;
			}
		}
		if (update->has_nmaster
				&& workspace->nmaster != update->nmaster) {
			workspace->nmaster = update->nmaster;
			changed = true;
		}
		if (changed) {
			workspace_changed = true;
			if (i + 1 == wm->workspace) {
				relayout = true;
			}
		}
	}
	for (size_t i = 0; i < client_count; i++) {
		struct session_client *update = &clients[i];
		struct client *client = find_client(wm, update->id);
		if (client == NULL) {
			continue;
		}
		if (update->has_workspace
				&& client->workspace != update->workspace) {
			workspace_move(wm, client, update->workspace);
		}
		if (update->has_layout && client->floating != update->floating) {
			client_set_floating(wm, client, update->floating);
		}
		if (update->has_output) {
			client_move_output(wm, client, update->output);
		}
		if (update->close) {
			client_send_close(client);
		}
	}
	free(clients);
	if (relayout) {
		arrange(wm);
	} else if (workspace_changed) {
		runtime_state_changed(wm);
	}
	runtime_session_changed(wm);
	return true;
}

/* The session file, read when the inotify watch says it changed or when the
 * one-second fallback timer runs: a stamp compare, so the file is only read when
 * somebody else wrote it. */
static bool session_watch_check(struct wm *wm, char *error, size_t errorlen,
		bool force) {
	if (wm->session_path[0] == '\0') {
		return true;
	}
	struct config_stamp now;
	config_stamp_get(wm->session_path, &now);
	bool same = config_stamp_same(&now, &wm->session_stamp);
	if (same && (!force || !wm->session_failed)) {
		return true;
	}
	// Taken before the read, so a file caught half-written is reported once and
	// not once per tick until the next save
	wm->session_stamp = now;
	if (!now.present) {
		wm->session_failed = false;
		wlr_log(WLR_INFO, "wet: session file is gone, writing it again");
		session_write(wm);
		return true;
	}
	if (now.size == 0) {
		wm->session_failed = false;
		wlr_log(WLR_INFO, "wet: session is empty, keeping what is on "
			"screen");
		return true;
	}
	char err[256] = "";
	if (!session_apply(wm, wm->session_path, err, sizeof(err))) {
		wm->session_failed = true;
		wlr_log(WLR_ERROR, "wet: session changed, keeping what is on "
			"screen: %s", err);
		if (error != NULL && errorlen > 0) {
			snprintf(error, errorlen, "%s", err);
		}
		return false;
	}
	wm->session_failed = false;
	wlr_log(WLR_INFO, "wet: session applied from %s", wm->session_path);
	return true;
}

/* The rules in force: the config file's first, the runtime file's after them
 * (so the last one that speaks is the script's), duplicates collapsed. The
 * runtime file is `rule = ...` lines only — it is a script's file and not a
 * second config, and a line that is not a rule is refused with its number. */
bool rules_runtime_apply(struct wm *wm, char *err, size_t errlen) {
	if (err != NULL && errlen > 0) {
		err[0] = '\0';
	}
	int config_count = wm->config.rules_count;
	if (config_count > MAX_RULES) {
		config_count = MAX_RULES;
	}
	// Built aside and copied over only when the whole file was taken: a bad
	// line refuses the file and leaves the rules in force as they were
	struct rule merged[MAX_RULES];
	int count = config_count;
	memcpy(merged, wm->config.rules,
		(size_t)count * sizeof(merged[0]));
	bool ok = true;
	bool present = false;
	if (wm->rules_path[0] != '\0') {
		// Only `rule` lines: the config parser would accept any key here,
		// and the file is not the config
		FILE *file = fopen(wm->rules_path, "r");
		if (file != NULL) {
			present = true;
			char *line = NULL;
			size_t capacity = 0;
			ssize_t length;
			int lineno = 0;
			while (ok && (length = getline(&line, &capacity, file)) >= 0) {
				lineno++;
				const char *p = line;
				while (*p == ' ' || *p == '\t') {
					p++;
				}
				if (*p == '\0' || *p == '\n' || *p == '\r'
						|| *p == '#') {
					continue;
				}
				if (strncmp(p, "rule", 4) != 0
						|| (p[4] != '=' && p[4] != ' '
							&& p[4] != '\t')) {
					if (err != NULL && errlen > 0) {
						snprintf(err, errlen,
							"line %d: only `rule = ...` "
							"lines belong in the rules "
							"file", lineno);
					}
					ok = false;
				}
			}
			free(line);
			fclose(file);
			if (!ok) {
				wlr_log(WLR_ERROR, "wet: %s: %s", wm->rules_path,
					err != NULL ? err : "not a rules file");
			}
		}
	}
	if (ok && present) {
		struct config runtime;
		config_defaults(&runtime);
		char parse_err[256] = "";
		if (!config_parse_settings(wm->rules_path, &runtime, parse_err,
				sizeof(parse_err))) {
			if (err != NULL && errlen > 0) {
				snprintf(err, errlen, "%s", parse_err);
			}
			wlr_log(WLR_ERROR, "wet: %s: %s", wm->rules_path,
				parse_err);
			ok = false;
		} else {
			// The file parsed: merge its rules after the config's
			for (int i = 0; i < runtime.rules_count && ok; i++) {
				const struct rule *rule = &runtime.rules[i];
				bool duplicate = false;
				for (int j = 0; j < count; j++) {
					if (rule_same(&merged[j], rule)) {
						duplicate = true;
						break;
					}
				}
				if (duplicate) {
					continue;
				}
				if (count == MAX_RULES) {
					if (err != NULL && errlen > 0) {
						snprintf(err, errlen,
							"more than %d rules in "
							"force", MAX_RULES);
					}
					wlr_log(WLR_ERROR, "wet: %s: more than %d "
						"rules in force", wm->rules_path,
						MAX_RULES);
					ok = false;
					break;
				}
				merged[count++] = *rule;
			}
		}
	}
	if (!ok) {
		// The first read of a bad file at startup: the config's rules
		// are still the ones in force. After that the previous rules
		// (config and runtime) stay, as the file only replaces them on a
		// successful read
		if (wm->rules_count == 0 && config_count > 0) {
			memcpy(wm->rules, wm->config.rules,
				(size_t)config_count * sizeof(wm->rules[0]));
			memset(&wm->rule_first[config_count], 0,
				(size_t)(MAX_RULES - config_count)
					* sizeof(wm->rule_first[0]));
			wm->rules_count = config_count;
		}
		return false;
	}
	memcpy(wm->rules, merged, (size_t)count * sizeof(wm->rules[0]));
	// The `tiled_first` places the config rules held stay theirs; the ones a
	// runtime rule held are counted again from the windows that map next
	if (config_count < MAX_RULES) {
		memset(&wm->rule_first[config_count], 0,
			(size_t)(MAX_RULES - config_count) * sizeof(wm->rule_first[0]));
	}
	wm->rules_count = count;
	return true;
}

/* The rules file, on the same watch and fallback timer as `settings`: a stamp
 * compare, so the file is only read when somebody else wrote it. */
static bool rules_watch_check(struct wm *wm, char *error, size_t errorlen,
		bool force) {
	if (wm->rules_path[0] == '\0') {
		return true;
	}
	struct config_stamp now;
	config_stamp_get(wm->rules_path, &now);
	bool same = config_stamp_same(&now, &wm->rules_stamp);
	if (same && (!force || !wm->rules_failed)) {
		return true;
	}
	// Taken before the read, so a file caught half-written is reported once
	wm->rules_stamp = now;
	char err[256] = "";
	if (!rules_runtime_apply(wm, err, sizeof(err))) {
		wm->rules_failed = true;
		if (error != NULL && errorlen > 0) {
			snprintf(error, errorlen, "%s", err);
		}
		return false;
	}
	wm->rules_failed = false;
	wlr_log(WLR_INFO, "wet: rules applied from %s", wm->rules_path);
	return true;
}

/* The state file's name, with or without a session behind it: `--ls` reads what
 * a running compositor wrote, so it needs the path and not the compositor. False
 * when there is no runtime directory to have a file in. */
bool runtime_state_path(char *buffer, size_t size) {
	const char *runtime = getenv("XDG_RUNTIME_DIR");

	if (runtime == NULL || runtime[0] != '/') {
		return false;
	}
	snprintf(buffer, size, "%s/wet/state", runtime);
	return true;
}

/* The settings file, and its stamp compared with the one the compositor's own
 * last write left: a file that is not what was written is an edit, and it is
 * applied the way a `reload` is. The inotify watch is on the `wet/` directory
 * and not on the file, because an atomic save (vim, `sed -i`, the sample
 * scripts) replaces the inode: `IN_MOVED_TO` names the file that arrived,
 * `IN_CLOSE_WRITE` the plain `>` once closed, `IN_DELETE` a file taken away —
 * the save applies at once and not at the next tick. The timer is the slow
 * safety net for what inotify missed, and the stamp is still the debounce */
#define SETTINGS_WATCH_MS 1000

static bool settings_watch_check(struct wm *wm, char *error, size_t errorlen,
		bool force) {
	struct config_stamp now;

	config_stamp_get(wm->settings_path, &now);
	bool same = config_stamp_same(&now, &wm->settings_stamp);
	if (same && (!force || !wm->settings_failed)) {
		return true;
	}
	// Taken before the read, so a file caught half-written is reported once and
	// not once per tick until the next save
	wm->settings_stamp = now;
	// An empty file is the one half-written file that parses: no lines is a valid
	// config, and it is the defaults — a session that a shell redirect emptied
	// for a moment would jump to the float layout. A save that is one is seen
	// again at the next tick, with something in it
	if (now.size == 0) {
		wm->settings_failed = false;
		wlr_log(WLR_INFO, "wet: settings is empty, keeping what is on "
			"screen");
		return true;
	}
	char err[256] = "";
	if (!config_apply_settings(wm, wm->settings_path, err, sizeof(err))) {
		wm->settings_failed = true;
		wlr_log(WLR_ERROR, "wet: settings changed, keeping what is on "
			"screen: %s", err);
		if (error != NULL && errorlen > 0) {
			snprintf(error, errorlen, "%s", err);
		}
		return false;
	}
	wm->settings_failed = false;
	// Said at INFO because it is the only sign a person gets that their
	// save was the one that moved the session, and it names the file
	wlr_log(WLR_INFO, "wet: settings applied from %s",
		wm->settings_path);
	return true;
}

/* One pass of the watcher, for the timer, the inotify event and `wet --tick`:
 * both files are compared with the content hashes of the last write, so an
 * unchanged file is skipped and an edit applies even when the timer has not
 * reached its second yet. `force` is `wet --tick`: read the files even if the
 * stamp says they were read, so a bad line still fails the command after the
 * inotify watcher has already reported and skipped it. The error names the line
 * that did not apply, for `--tick`. */
bool runtime_watch_now(struct wm *wm, char *err, size_t errlen, bool force) {
	char settings_err[256] = "";
	char session_err[256] = "";
	char rules_err[256] = "";
	bool settings = settings_watch_check(wm, settings_err,
					sizeof(settings_err), force);
	bool session = session_watch_check(wm, session_err,
					sizeof(session_err), force);
	bool rules = rules_watch_check(wm, rules_err, sizeof(rules_err),
			force);
	if (wm->settings_watch != NULL) {
		wl_event_source_timer_update(wm->settings_watch, SETTINGS_WATCH_MS);
	}
	if (err != NULL && errlen > 0) {
		err[0] = '\0';
		if (!settings) {
			snprintf(err, errlen, "settings: %s", settings_err);
		} else if (!session) {
			snprintf(err, errlen, "session: %s", session_err);
		} else if (!rules) {
			snprintf(err, errlen, "rules: %s", rules_err);
		}
	}
	return settings && session && rules;
}

static int settings_watch_tick(void *data) {
	runtime_watch_now(data, NULL, 0, false);
	return 0;
}

/* A name in `wet/` changed: if it is one of the three files read back, one
 * pass of the watcher now. The compositor's own write is one of these events
 * too (`settings.<pid>.new` renamed to `settings`), and the pass sees the
 * stamp it left and does nothing, so the watch cannot answer itself */
static int settings_watch_event(int fd, uint32_t mask, void *data) {
	struct wm *wm = data;
	(void)mask;
	bool changed = false;

	char buffer[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	for (;;) {
		ssize_t n = read(fd, buffer, sizeof(buffer));
		if (n <= 0) {
			break;
		}
		for (char *ptr = buffer; ptr < buffer + n;) {
			const struct inotify_event *event =
				(const struct inotify_event *)ptr;
			if (event->len > 0 && (strcmp(event->name, "settings") == 0
					|| strcmp(event->name, "session") == 0
					|| strcmp(event->name, "rules") == 0)) {
				changed = true;
			}
			ptr += sizeof(struct inotify_event) + event->len;
		}
	}
	if (changed) {
		runtime_watch_now(wm, NULL, 0, false);
	}
	return 0;
}

/* One watcher, and it is this file: the live way into a running session. The
 * config file is read at startup and on `reload` and is not watched, so there is
 * never a question of which of the two just won. */
static void settings_watch_start(struct wm *wm) {
	struct wl_event_loop *loop = wl_display_get_event_loop(wm->display);

	config_stamp_get(wm->settings_path, &wm->settings_stamp);
	if (wm->session_path[0] != '\0') {
		config_stamp_get(wm->session_path, &wm->session_stamp);
	}
	if (wm->rules_path[0] != '\0') {
		config_stamp_get(wm->rules_path, &wm->rules_stamp);
	}
	char directory[PATH_MAX];
	snprintf(directory, sizeof(directory), "%s", wm->settings_path);
	char *slash = strrchr(directory, '/');
	if (slash != NULL) {
		*slash = '\0';
	}
	wm->settings_watch_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (wm->settings_watch_fd >= 0) {
		if (inotify_add_watch(wm->settings_watch_fd, directory,
				IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE) < 0) {
			wlr_log(WLR_INFO, "wet: cannot watch %s with inotify: %s; "
				"the one-second tick stays", directory,
				strerror(errno));
			close(wm->settings_watch_fd);
			wm->settings_watch_fd = -1;
		} else {
			wm->settings_dir_watch = wl_event_loop_add_fd(loop,
				wm->settings_watch_fd, WL_EVENT_READABLE,
				settings_watch_event, wm);
			if (wm->settings_dir_watch == NULL) {
				wlr_log(WLR_ERROR, "wet: cannot add the settings "
					"watcher to the loop; the tick stays");
				close(wm->settings_watch_fd);
				wm->settings_watch_fd = -1;
			}
		}
	}
	wm->settings_watch = wl_event_loop_add_timer(loop, settings_watch_tick,
		wm);
	if (wm->settings_watch == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot watch %s, a `reload` still works",
			wm->settings_path);
		return;
	}
	wl_event_source_timer_update(wm->settings_watch, SETTINGS_WATCH_MS);
}

void runtime_watch_fini(struct wm *wm) {
	if (wm->settings_dir_watch != NULL) {
		wl_event_source_remove(wm->settings_dir_watch);
		wm->settings_dir_watch = NULL;
	}
	if (wm->settings_watch_fd >= 0) {
		close(wm->settings_watch_fd);
		wm->settings_watch_fd = -1;
	}
	if (wm->settings_watch != NULL) {
		wl_event_source_remove(wm->settings_watch);
		wm->settings_watch = NULL;
	}
}

/* The OSD drop directory: `$XDG_RUNTIME_DIR/wet/osd`. A file written there —
 * by a volume script, a brightness daemon, anything that can write a file — is
 * shown as the WM's OSD and removed when its `osd_timeout` is up. Files are
 * watched with inotify in the Wayland loop, not the one-second tick: the file's
 * `IN_CLOSE_WRITE` (a plain `>`) or `IN_MOVED_TO` (an editor's atomic save) is
 * the moment it appears. The name is the OSD: `volume` with `70` shows
 * `volume 70%` and a 70% bar, and `130` shows `volume 130%` with a full bar;
 * a `.txt` file shows its text with no bar. Files
 * that are symlinks, not regular, empty, too large or do not parse are ignored
 * with a line in the log and removed, so a bad drop cannot stick around */
#define OSD_FILE_MAX 4096
#define OSD_TEXT_MAX 256

static bool osd_file_read(const char *path, char *text, size_t textlen,
		int *value) {
	struct stat st;

	if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode)
			|| st.st_size <= 0 || st.st_size > OSD_FILE_MAX) {
		return false;
	}
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0) {
		return false;
	}
	char buffer[OSD_FILE_MAX + 1];
	ssize_t n = read(fd, buffer, sizeof(buffer) - 1);
	close(fd);
	if (n <= 0) {
		return false;
	}
	buffer[n] = '\0';
	size_t length = (size_t)n;
	while (length > 0 && isspace((unsigned char)buffer[length - 1])) {
		buffer[--length] = '\0';
	}
	char *start = buffer;
	while (*start != '\0' && isspace((unsigned char)*start)) {
		start++;
	}
	if (*start == '\0') {
		return false;
	}
	const char *base = strrchr(path, '/');
	base = base != NULL ? base + 1 : path;
	size_t namelen = strlen(base);
	if (namelen > 4 && strcmp(base + namelen - 4, ".txt") == 0) {
		// A free message: one line on the plate, newlines folded to spaces
		size_t out = 0;
		for (const char *c = start; *c != '\0' && out + 1 < textlen; c++) {
			text[out++] = (*c == '\n' || *c == '\r') ? ' ' : *c;
		}
		text[out] = '\0';
		if (out == 0) {
			return false;
		}
		*value = 0;
		return true;
	}
	char *end = NULL;
	long parsed = strtol(start, &end, 10);
	while (end != NULL && *end != '\0' && isspace((unsigned char)*end)) {
		end++;
	}
	if (end == start || (end != NULL && *end != '\0') || parsed < 0
			|| parsed > OSD_VALUE_MAX) {
		return false;
	}
	snprintf(text, textlen, "%s %ld%%", base, parsed);
	*value = (int)parsed;
	return true;
}

static void runtime_osd_show_next(struct wm *wm);

static int runtime_osd_timer_expire(void *data) {
	struct wm *wm = data;

	if (wm->osd_current != NULL) {
		unlink(wm->osd_current);
		free(wm->osd_current);
		wm->osd_current = NULL;
	}
	runtime_osd_show_next(wm);
	return 0;
}

static void runtime_osd_show_next(struct wm *wm) {
	while (wm->osd_queue_count > 0) {
		char *path = wm->osd_queue[0];
		wm->osd_queue_count--;
		memmove(wm->osd_queue, wm->osd_queue + 1,
			(size_t)wm->osd_queue_count * sizeof(wm->osd_queue[0]));
		char text[OSD_TEXT_MAX];
		int value = 0;
		if (!osd_file_read(path, text, sizeof(text), &value)) {
			unlink(path);
			free(path);
			continue;
		}
		if (wm->config.osd_timeout == 0) {
			// osd_timeout = 0 is the effect off: the file is still
			// consumed and removed, nothing is drawn
			unlink(path);
			free(path);
			continue;
		}
		wm->osd_current = path;
		notify_osd(wm, text, value);
		if (wm->osd_timer != NULL) {
			wl_event_source_timer_update(wm->osd_timer,
				wm->config.osd_timeout);
		}
		return;
	}
}

static void runtime_osd_add(struct wm *wm, const char *name) {
	char path[PATH_MAX];

	if (name[0] == '\0' || name[0] == '.') {
		return;
	}
	if (snprintf(path, sizeof(path), "%s/%s", wm->osd_dir, name)
			>= (int)sizeof(path)) {
		return;
	}
	char text[OSD_TEXT_MAX];
	int value = 0;
	if (!osd_file_read(path, text, sizeof(text), &value)) {
		wlr_log(WLR_INFO, "wet: osd: ignoring %s (not a value or .txt)",
			path);
		unlink(path);
		return;
	}
	if (wm->osd_current != NULL && strcmp(wm->osd_current, path) == 0) {
		// The file on screen was written again (`echo 60 > volume`, a key
		// repeat): update that plate now and restart both clocks. Queueing
		// it would leave the old value up until its timeout, and the
		// timeout would unlink the file before the queued entry is read
		if (wm->config.osd_timeout == 0) {
			unlink(wm->osd_current);
			free(wm->osd_current);
			wm->osd_current = NULL;
			if (wm->osd_timer != NULL) {
				wl_event_source_timer_update(wm->osd_timer, 0);
			}
			runtime_osd_show_next(wm);
			return;
		}
		notify_osd(wm, text, value);
		if (wm->osd_timer != NULL) {
			wl_event_source_timer_update(wm->osd_timer,
				wm->config.osd_timeout);
		}
		return;
	}
	for (int i = 0; i < wm->osd_queue_count; i++) {
		if (strcmp(wm->osd_queue[i], path) == 0) {
			return;
		}
	}
	if (wm->osd_queue_count >= (int)(sizeof(wm->osd_queue)
			/ sizeof(wm->osd_queue[0]))) {
		wlr_log(WLR_INFO, "wet: osd: queue full, ignoring %s", path);
		unlink(path);
		return;
	}
	char *copy = strdup(path);
	if (copy == NULL) {
		return;
	}
	wm->osd_queue[wm->osd_queue_count++] = copy;
}

static int runtime_osd_watch_event(int fd, uint32_t mask, void *data) {
	struct wm *wm = data;
	(void)mask;

	char buffer[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	for (;;) {
		ssize_t n = read(fd, buffer, sizeof(buffer));
		if (n <= 0) {
			break;
		}
		for (char *ptr = buffer; ptr < buffer + n;) {
			const struct inotify_event *event =
				(const struct inotify_event *)ptr;
			if (event->mask & (IN_CLOSE_WRITE | IN_MOVED_TO)
					&& event->len > 0) {
				runtime_osd_add(wm, event->name);
			}
			ptr += sizeof(struct inotify_event) + event->len;
		}
	}
	if (wm->osd_current == NULL) {
		runtime_osd_show_next(wm);
	}
	return 0;
}

static void runtime_osd_clear_dir(const char *directory) {
	DIR *dir = opendir(directory);
	if (dir == NULL) {
		return;
	}
	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL) {
		if (strcmp(entry->d_name, ".") == 0
				|| strcmp(entry->d_name, "..") == 0) {
			continue;
		}
		char path[PATH_MAX];
		if (snprintf(path, sizeof(path), "%s/%s", directory,
				entry->d_name) < (int)sizeof(path)) {
			unlink(path);
		}
	}
	closedir(dir);
}

static void runtime_osd_watch_start(struct wm *wm) {
	wm->osd_watch_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (wm->osd_watch_fd < 0) {
		wlr_log(WLR_ERROR, "wet: osd: inotify: %s", strerror(errno));
		return;
	}
	if (inotify_add_watch(wm->osd_watch_fd, wm->osd_dir,
			IN_CLOSE_WRITE | IN_MOVED_TO) < 0) {
		wlr_log(WLR_ERROR, "wet: osd: cannot watch %s: %s", wm->osd_dir,
			strerror(errno));
		close(wm->osd_watch_fd);
		wm->osd_watch_fd = -1;
		return;
	}
	struct wl_event_loop *loop = wl_display_get_event_loop(wm->display);
	wm->osd_watch = wl_event_loop_add_fd(loop, wm->osd_watch_fd,
		WL_EVENT_READABLE, runtime_osd_watch_event, wm);
	wm->osd_timer = wl_event_loop_add_timer(loop, runtime_osd_timer_expire,
		wm);
	if (wm->osd_watch == NULL || wm->osd_timer == NULL) {
		wlr_log(WLR_ERROR, "wet: osd: cannot add the watcher to the loop");
		if (wm->osd_watch != NULL) {
			wl_event_source_remove(wm->osd_watch);
			wm->osd_watch = NULL;
		}
		if (wm->osd_timer != NULL) {
			wl_event_source_remove(wm->osd_timer);
			wm->osd_timer = NULL;
		}
		close(wm->osd_watch_fd);
		wm->osd_watch_fd = -1;
	}
}

void runtime_osd_fini(struct wm *wm) {
	if (wm->osd_watch != NULL) {
		wl_event_source_remove(wm->osd_watch);
		wm->osd_watch = NULL;
	}
	if (wm->osd_timer != NULL) {
		wl_event_source_remove(wm->osd_timer);
		wm->osd_timer = NULL;
	}
	if (wm->osd_watch_fd >= 0) {
		close(wm->osd_watch_fd);
		wm->osd_watch_fd = -1;
	}
	while (wm->osd_queue_count > 0) {
		free(wm->osd_queue[--wm->osd_queue_count]);
	}
	free(wm->osd_current);
	wm->osd_current = NULL;
}

/* The directory is one session's, and `flock` on `wet/lock` is what says so: held
 * for the session's life and released when the process ends. A second session
 * started from inside one — `~/wet` in a terminal, which is how the wayland
 * backend is tried — inherits `$XDG_RUNTIME_DIR` and so the same `wet/`: without
 * the lock the two would share `state` and `settings`, and the settings watcher
 * would answer the other session's write-back with its own, once a second and
 * forever (measured: a real session and a nested one, both rewriting
 * `settings`). The fd is `O_CLOEXEC` because the lock is the session's: a client
 * it starts, and Xwayland, would otherwise inherit it and keep the directory
 * taken after the session is gone. A lock that cannot be made is not a reason to
 * keep the files away from the session that could have had them. */
static int owner_fd = -1;

/* A temp file a crashed writer left in `wet/`: `<file>.<pid>.new` from this
 * compositor or `<file>.<pid>.script-new` from a script. Removed at startup,
 * when the directory is this session's and nobody is writing to it */
static void runtime_temp_clean(const char *directory) {
	DIR *dir = opendir(directory);
	if (dir == NULL) {
		return;
	}
	static const char *suffixes[] = { ".new", ".script-new" };
	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL) {
		size_t len = strlen(entry->d_name);
		bool stale = false;
		for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]);
				i++) {
			size_t suffix = strlen(suffixes[i]);
			if (len > suffix && strcmp(entry->d_name + len - suffix,
					suffixes[i]) == 0) {
				stale = true;
				break;
			}
		}
		if (!stale) {
			continue;
		}
		char path[PATH_MAX];
		if (snprintf(path, sizeof(path), "%s/%s", directory,
				entry->d_name) < (int)sizeof(path)) {
			unlink(path);
		}
	}
	closedir(dir);
}

static bool runtime_owner_claim(const char *directory) {
	char path[PATH_MAX];

	snprintf(path, sizeof(path), "%s/lock", directory);
	int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (fd < 0) {
		return true;
	}
	if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
		close(fd);
		return false;
	}
	owner_fd = fd;
	return true;
}

void runtime_start(struct wm *wm) {
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char directory[PATH_MAX];

	wm->settings_watch_fd = -1;
	wm->osd_watch_fd = -1;

	// Without a runtime directory there is nowhere of this session's own to
	// write: /tmp is shared, and a file another session could write into is not
	// a state file. A compositor that got this far has one — the socket is in it
	// — so this is the odd case, said once and not retried
	if (runtime == NULL || runtime[0] != '/') {
		wlr_log(WLR_INFO, "wet: no $XDG_RUNTIME_DIR, no state, settings or "
			"session file");
		return;
	}
	snprintf(directory, sizeof(directory), "%s/wet", runtime);
	if (mkdir(directory, 0700) != 0 && errno != EEXIST) {
		wlr_log(WLR_ERROR, "wet: %s: %s", directory, strerror(errno));
		return;
	}
	if (!runtime_owner_claim(directory)) {
		wlr_log(WLR_INFO, "wet: another session owns %s: this one runs on "
			"its config file and writes no state, settings or session",
			directory);
		return;
	}
	runtime_temp_clean(directory);
	// Only now: an empty path is what says there is no file to write, so a
	// directory that could not be made does not leave a path that half works
	runtime_state_path(wm->state_path, sizeof(wm->state_path));
	snprintf(wm->settings_path, sizeof(wm->settings_path), "%s/wet/settings",
		runtime);
	snprintf(wm->session_path, sizeof(wm->session_path), "%s/wet/session",
		runtime);
	snprintf(wm->rules_path, sizeof(wm->rules_path), "%s/wet/rules",
		runtime);
	// The file a script writes its `rule = ...` lines into: made once, with
	// the shape at the top, because a file that is not there is a file nobody
	// finds. Its rules are read back here, after the config's, and once per
	// change like the other two
	int rules_fd = open(wm->rules_path, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (rules_fd >= 0) {
		static const char header[] =
			"# wet rules: extra `rule = ...` lines, written by a script and\n"
			"# applied after the config file's rules. One rule per line, in\n"
			"# the config file's syntax; a line written twice is one rule.\n"
			"# Read when it is written, and kept across a `reload`.\n";
		ssize_t ignored = write(rules_fd, header, sizeof(header) - 1);
		(void)ignored;
		close(rules_fd);
	}
	if (rules_runtime_apply(wm, NULL, 0)) {
		config_stamp_get(wm->rules_path, &wm->rules_stamp);
	}
	// The OSD drop directory: created beside the files, cleared of what an
	// earlier session left, and watched for new drops
	snprintf(wm->osd_dir, sizeof(wm->osd_dir), "%s/wet/osd", runtime);
	if (mkdir(wm->osd_dir, 0700) != 0 && errno != EEXIST) {
		wlr_log(WLR_ERROR, "wet: %s: %s", wm->osd_dir, strerror(errno));
		wm->osd_dir[0] = '\0';
	} else {
		runtime_osd_clear_dir(wm->osd_dir);
		runtime_osd_watch_start(wm);
	}
	runtime_changed(wm);
	session_write(wm);
	settings_watch_start(wm);
}

/* Something the files describe has changed. Both are written, because the two
 * share every reason to change (a window that maps changes the state and a
 * session that started with it) and a mark that writes a file whose contents did
 * not change is a rename of the same bytes. */
void runtime_changed(struct wm *wm) {
	// A compositor on its way out is not worth describing: the windows are being
	// destroyed, and the last write would report a session nobody has
	if (wm->state_path[0] == '\0' || wm->shutting_down) {
		return;
	}
	state_write(wm);
	settings_write(wm);
}

/* Only the state file. A window that maximizes or goes fullscreen changes what
 * `state` says and nothing the session's config holds, and `settings` is the
 * live file a session reads back: rewriting it for a window is a rename of the
 * same bytes with a new mtime, a change anyone watching that file would see. */
void runtime_state_changed(struct wm *wm) {
	if (wm->state_path[0] == '\0' || wm->shutting_down) {
		return;
	}
	state_write(wm);
}

/* Only the session file: the same windows and workspaces, without rewriting
 * `state` or `settings` for an edit that moved only a layout or a window. */
void runtime_session_changed(struct wm *wm) {
	session_write(wm);
}
