/*
 * The config file: the three things a person changes without recompiling — the
 * space between tiles, the names of the workspaces, and what the keys do. It is
 * a flat list of `key = value` lines, parsed here by hand: a format this small
 * does not need a dependency, and the parse is strict so that a typo is a
 * message and not a setting that quietly did nothing.
 *
 * The file is read once at startup and again on `reload`, and the whole file is
 * applied or none of it is: a half-applied config is a state nobody can reason
 * about, and `reload` is exactly when a person is editing it.
 *
 * Path: $NEW_WM_CONFIG if it is set, else $XDG_CONFIG_HOME/new-wm/config, else
 * $HOME/.config/new-wm/config. A missing file is not an error — the defaults are
 * a working compositor — and it is not created either.
 */

#include "wm.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The defaults, which are also what a config file starts from: it only has to
 * name what it changes. Super+Escape quits, Super+q closes, Super+Tab swaps with
 * the previous window, Super+f floats, the digits show a workspace and
 * Super+Shift+digit sends the focused window to one. */
void config_defaults(struct config *config) {
	memset(config, 0, sizeof(*config));
	config->gaps = 0;

	config->bindings[config->binding_count++] =
		(struct keybinding){ .sym = XKB_KEY_Escape, .action = BIND_QUIT };
	config->bindings[config->binding_count++] =
		(struct keybinding){ .sym = XKB_KEY_q, .action = BIND_CLOSE };
	config->bindings[config->binding_count++] =
		(struct keybinding){ .sym = XKB_KEY_Tab, .action = BIND_SWAP };
	config->bindings[config->binding_count++] =
		(struct keybinding){ .sym = XKB_KEY_f, .action = BIND_FLOAT };
	for (int i = 1; i <= WORKSPACES; i++) {
		xkb_keysym_t sym = XKB_KEY_1 + (i - 1);
		config->bindings[config->binding_count++] = (struct keybinding){
			.sym = sym, .action = BIND_WORKSPACE, .arg = i,
		};
		config->bindings[config->binding_count++] = (struct keybinding){
			.sym = sym, .shift = true, .action = BIND_SEND, .arg = i,
		};
	}
}

/* A key's name to its keysym, the same names `key` takes: a letter, a digit,
 * `tab`, `escape`, or whatever xkbcommon knows. Lowercased first, so `Q` and `q`
 * are the same key and the keyboard's syms (which are lowercase for a letter
 * held with Super) match what the config said. */
bool key_from_name(const char *name, xkb_keysym_t *sym) {
	char lower[64];
	size_t len = strlen(name);
	if (len == 0 || len >= sizeof(lower)) {
		return false;
	}
	for (size_t i = 0; i <= len; i++) {
		lower[i] = (char)tolower((unsigned char)name[i]);
	}
	*sym = xkb_keysym_from_name(lower, XKB_KEYSYM_CASE_INSENSITIVE);
	return *sym != XKB_KEY_NoSymbol;
}

const struct keybinding *keybinding_find(struct wm *wm, xkb_keysym_t sym,
		bool shift) {
	for (int i = 0; i < wm->binding_count; i++) {
		if (wm->bindings[i].sym == sym && wm->bindings[i].shift == shift) {
			return &wm->bindings[i];
		}
	}
	return NULL;
}

/* Adds a binding, or replaces the one on the same key: a config that says
 * `bind super+q = float` means that key, not a second meaning for it. */
static bool binding_put(struct config *config, const struct keybinding *binding,
		char *err, size_t errlen) {
	for (int i = 0; i < config->binding_count; i++) {
		if (config->bindings[i].sym == binding->sym
				&& config->bindings[i].shift == binding->shift) {
			config->bindings[i] = *binding;
			return true;
		}
	}
	if (config->binding_count == MAX_BINDINGS) {
		snprintf(err, errlen, "more than %d bindings", MAX_BINDINGS);
		return false;
	}
	config->bindings[config->binding_count++] = *binding;
	return true;
}

/* "workspace 2", "send 3", "quit": an action and its argument, if it has one. */
static bool action_parse(const char *text, enum binding_action *action,
		int *arg, char *err, size_t errlen) {
	struct {
		const char *name;
		enum binding_action action;
		bool takes_arg;
	} actions[] = {
		{ "quit", BIND_QUIT, false },
		{ "close", BIND_CLOSE, false },
		{ "swap", BIND_SWAP, false },
		{ "float", BIND_FLOAT, false },
		{ "reload", BIND_RELOAD, false },
		{ "workspace", BIND_WORKSPACE, true },
		{ "send", BIND_SEND, true },
	};

	for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++) {
		size_t len = strlen(actions[i].name);
		if (strncmp(text, actions[i].name, len) != 0) {
			continue;
		}
		const char *rest = text + len;
		if (!actions[i].takes_arg) {
			if (*rest != '\0') {
				continue;
			}
			*action = actions[i].action;
			*arg = 0;
			return true;
		}
		if (*rest != ' ') {
			continue;
		}
		char *end = NULL;
		long value = strtol(rest + 1, &end, 10);
		if (end == rest + 1 || *end != '\0' || value < 1
				|| value > WORKSPACES) {
			snprintf(err, errlen, "a workspace is a number 1..%d",
				WORKSPACES);
			return false;
		}
		*action = actions[i].action;
		*arg = (int)value;
		return true;
	}
	snprintf(err, errlen, "unknown action '%s'", text);
	return false;
}

/* "super+q" or "super+shift+q": the modifiers are spelled out, and Super is
 * always one of them, so a binding cannot be something the WM does not have. */
static bool binding_parse(const char *text, struct keybinding *binding,
		char *err, size_t errlen) {
	const char *plus = strrchr(text, '+');
	if (plus == NULL || plus == text) {
		snprintf(err, errlen, "a binding is super+<key>");
		return false;
	}
	char modifiers[32];
	size_t mods_len = (size_t)(plus - text);
	if (mods_len >= sizeof(modifiers)) {
		snprintf(err, errlen, "the modifiers are too long");
		return false;
	}
	memcpy(modifiers, text, mods_len);
	modifiers[mods_len] = '\0';
	if (strcmp(modifiers, "super") == 0) {
		binding->shift = false;
	} else if (strcmp(modifiers, "super+shift") == 0) {
		binding->shift = true;
	} else {
		snprintf(err, errlen, "the modifiers are super or super+shift");
		return false;
	}
	if (!key_from_name(plus + 1, &binding->sym)) {
		snprintf(err, errlen, "unknown key '%s'", plus + 1);
		return false;
	}
	return true;
}

static char *trim(char *text) {
	while (*text == ' ' || *text == '\t') {
		text++;
	}
	size_t len = strlen(text);
	while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\t'
			|| text[len - 1] == '\n' || text[len - 1] == '\r')) {
		text[--len] = '\0';
	}
	return text;
}

/* Reads the file into `config`, which comes in holding the defaults. Returns
 * false with a message that names the line — the file is only applied when the
 * whole of it parses. */
static bool config_parse(const char *path, struct config *config, char *err,
		size_t errlen) {
	FILE *file = fopen(path, "r");
	if (file == NULL) {
		snprintf(err, errlen, "cannot open %s", path);
		return false;
	}
	char line[512];
	int number = 0;
	bool ok = true;
	while (fgets(line, sizeof(line), file) != NULL) {
		number++;
		if (strchr(line, '\n') == NULL && !feof(file)) {
			snprintf(err, errlen, "line %d: too long", number);
			ok = false;
			break;
		}
		char *text = trim(line);
		if (*text == '\0' || *text == '#') {
			continue;
		}
		char *equals = strchr(text, '=');
		if (equals == NULL) {
			snprintf(err, errlen, "line %d: expected key = value", number);
			ok = false;
			break;
		}
		*equals = '\0';
		char *key = trim(text);
		char *value = trim(equals + 1);
		char detail[128] = "";
		bool good;
		if (strcmp(key, "gaps") == 0) {
			char *end = NULL;
			long gaps = strtol(value, &end, 10);
			good = end != value && *end == '\0' && gaps >= 0 && gaps <= 1000;
			if (good) {
				config->gaps = (int)gaps;
			} else {
				snprintf(detail, sizeof(detail),
					"gaps is a number 0..1000");
			}
		} else if (strncmp(key, "workspace ", 10) == 0) {
			const char *number_text = trim(key + 10);
			char *end = NULL;
			long index = strtol(number_text, &end, 10);
			good = end != number_text && *end == '\0'
				&& index >= 1 && index <= WORKSPACES
				&& *value != '\0' && strlen(value) < WORKSPACE_NAME;
			if (good) {
				snprintf(config->names[index - 1], WORKSPACE_NAME, "%s",
					value);
			} else {
				snprintf(detail, sizeof(detail),
					"workspace <1..%d> = <name of at most %d characters>",
					WORKSPACES, WORKSPACE_NAME - 1);
			}
		} else if (strncmp(key, "bind ", 5) == 0) {
			struct keybinding binding = {0};
			good = binding_parse(trim(key + 5), &binding, detail,
				sizeof(detail))
				&& action_parse(value, &binding.action, &binding.arg,
					detail, sizeof(detail))
				&& binding_put(config, &binding, detail, sizeof(detail));
		} else {
			good = false;
			snprintf(detail, sizeof(detail), "unknown key '%s'", key);
		}
		if (!good) {
			snprintf(err, errlen, "line %d: %s", number, detail);
			ok = false;
			break;
		}
	}
	fclose(file);
	return ok;
}

/* Applies a parsed config to the running compositor. The gaps are the one thing
 * that changes the picture without a window doing anything, so a change lays the
 * windows out again. */
void config_apply(struct wm *wm, const struct config *config) {
	bool gaps_changed = config->gaps != wm->gaps;
	wm->gaps = config->gaps;
	memcpy(wm->workspace_name, config->names, sizeof(wm->workspace_name));
	memcpy(wm->bindings, config->bindings, sizeof(wm->bindings));
	wm->binding_count = config->binding_count;
	if (gaps_changed) {
		arrange(wm);
	}
}

/* Startup: the path from the environment or the XDG directories, the defaults,
 * and the file if there is one. A file that does not parse is reported and
 * ignored — a compositor that will not start because of a typo in a config is
 * one you cannot fix from inside it. */
void config_start(struct wm *wm) {
	const char *path = getenv("NEW_WM_CONFIG");
	char default_path[PATH_MAX];
	if (path == NULL) {
		const char *xdg = getenv("XDG_CONFIG_HOME");
		const char *home = getenv("HOME");
		if (xdg != NULL && *xdg != '\0') {
			snprintf(default_path, sizeof(default_path),
				"%s/new-wm/config", xdg);
		} else if (home != NULL && *home != '\0') {
			snprintf(default_path, sizeof(default_path),
				"%s/.config/new-wm/config", home);
		} else {
			default_path[0] = '\0';
		}
		path = default_path;
	}
	snprintf(wm->config_path, sizeof(wm->config_path), "%s", path);

	struct config config;
	config_defaults(&config);
	if (wm->config_path[0] != '\0') {
		char err[256];
		if (config_parse(wm->config_path, &config, err, sizeof(err))) {
			wlr_log(WLR_INFO, "new-wm: config from %s", wm->config_path);
		} else if (strstr(err, "cannot open") == NULL) {
			// Missing is the normal case; unreadable is worth saying out loud
			wlr_log(WLR_ERROR, "new-wm: %s", err);
			wlr_log(WLR_ERROR, "new-wm: keeping the defaults");
			config_defaults(&config);
		}
	}
	config_apply(wm, &config);
}

/* `reload`: the same file, read again. Nothing is applied unless all of it
 * parses, and the error says which line is wrong. */
bool config_reload(struct wm *wm, char *err, size_t errlen) {
	if (wm->config_path[0] == '\0') {
		snprintf(err, errlen, "no config file: $NEW_WM_CONFIG and "
			"$XDG_CONFIG_HOME are empty");
		return false;
	}
	struct config config;
	config_defaults(&config);
	if (!config_parse(wm->config_path, &config, err, errlen)) {
		return false;
	}
	config_apply(wm, &config);
	return true;
}
