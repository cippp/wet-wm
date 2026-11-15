/*
 * The config file: what a person changes without recompiling — the space between
 * tiles, the names of the workspaces, what the keys do, the effects, and the
 * programs that start with the compositor. It is
 * a flat list of `key = value` lines, parsed here by hand: a format this small
 * does not need a dependency, and the parse is strict so that a typo is a
 * message and not a setting that quietly did nothing.
 *
 * The file is read once at startup, again on `reload`, and again on its own when
 * it changes (`config_watch_start()`), and the whole file is applied or none of
 * it is: a half-applied config is a state nobody can reason about, and `reload`
 * is exactly when a person is editing it.
 *
 * Path: $NEW_WM_CONFIG if it is set, else $XDG_CONFIG_HOME/new-wm/config, else
 * $HOME/.config/new-wm/config. A missing file is not an error — the defaults are
 * a working compositor — and it is not created either.
 */

#include "wm.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* The defaults, which are also what a config file starts from: it only has to
 * name what it changes. Super+Escape quits, Super+q closes, Super+Tab swaps with
 * the previous window, Super+f floats, the digits show a workspace and
 * Super+Shift+digit sends the focused window to one. They are written with
 * Super and moved to `mod` when the file asks for another key; a binding the
 * file names is never moved. */
void config_defaults(struct config *config) {
	// No `monitor` lines unless the file has them: every output draws
	memset(config, 0, sizeof(*config));
	config->mod_key = WLR_MODIFIER_LOGO;
	config->gaps = 0;
	config->out_gaps = 0;
	config->snap = 0;
	// The effects are off unless the file turns them on; the border is the one
	// that exists by default, because it is what says who has the focus
	config->border_width = BORDER_WIDTH;
	// dwl's default, and the reason the option exists: the only tiled window on
	// an output is the desktop, and a frame around the desktop is a frame around
	// the screen. `smart_border = 0` keeps the border there
	config->smart_border = true;
	// No gradient until the file asks for one; the stops under it are the two
	// colours the border already has, so a file that only says `gradient = 45`
	// gets the focus colour running into the resting one
	config->gradient = false;
	config->gradient_angle = 45.0f;
	config->gradient_from = 0x005577;
	config->gradient_to = 0x444444;
	// The cache is dwl's default for a tiled window but off here: it changes
	// what the renderer samples, not what is drawn, and an effect that is on
	// has to be one the person asked for
	config->blur_cache = false;
	// The backdrop the compositor has always had before anyone said otherwise:
	// a scene with nothing under the windows would be black, and a shadow
	// cannot be measured on black. A file that names a colour or an image is
	// what a person wants instead
	config->wallpaper_color = 0x00ff00;
	// No workspace has a layout of its own until a line says so
	for (int i = 0; i < WORKSPACES; i++) {
		config->workspace_layout[i] = -1;
	}

	const uint32_t mod = WLR_MODIFIER_LOGO;
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod, .sym = XKB_KEY_Escape, .action = BIND_QUIT };
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod, .sym = XKB_KEY_q, .action = BIND_CLOSE };
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod, .sym = XKB_KEY_Tab, .action = BIND_SWAP };
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod, .sym = XKB_KEY_f, .action = BIND_FLOAT };
	// Super+f already floats; fullscreen is the one behind the shift
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod | WLR_MODIFIER_SHIFT, .sym = XKB_KEY_f,
		.action = BIND_FULLSCREEN };
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod | WLR_MODIFIER_SHIFT, .sym = XKB_KEY_m,
		.action = BIND_MAXIMIZE };
	// dwl's keys for the master column, its count, and zoom: h and l move the
	// split, i and d add a window to the column or take one away
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod, .sym = XKB_KEY_h, .action = BIND_SETMFACT, .arg = -5 };
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod, .sym = XKB_KEY_l, .action = BIND_SETMFACT, .arg = +5 };
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod, .sym = XKB_KEY_i, .action = BIND_INCNMASTER, .arg = +1 };
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod, .sym = XKB_KEY_d, .action = BIND_INCNMASTER, .arg = -1 };
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod, .sym = XKB_KEY_Return, .action = BIND_ZOOM };
	// dwl's three layouts on three keys, its own spelling where it has one
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod, .sym = XKB_KEY_t, .action = BIND_LAYOUT,
		.arg = LAYOUT_TILE };
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod, .sym = XKB_KEY_m, .action = BIND_LAYOUT,
		.arg = LAYOUT_MONOCLE };
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod, .sym = XKB_KEY_space, .action = BIND_LAYOUT,
		.arg = LAYOUT_FLOAT };
	for (int i = 1; i <= WORKSPACES; i++) {
		xkb_keysym_t sym = XKB_KEY_1 + (i - 1);
		config->bindings[config->binding_count++] = (struct keybinding){
			.mods = mod, .sym = sym, .action = BIND_WORKSPACE, .arg = i,
		};
		config->bindings[config->binding_count++] = (struct keybinding){
			.mods = mod | WLR_MODIFIER_SHIFT, .sym = sym,
			.action = BIND_SEND, .arg = i,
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
		uint32_t mods) {
	for (int i = 0; i < wm->binding_count; i++) {
		if (wm->bindings[i].sym == sym
				&& wm->bindings[i].mods == (mods & KEYBINDING_MODIFIERS)) {
			return &wm->bindings[i];
		}
	}
	return NULL;
}

/* The binding already on these modifiers and this key, or NULL. Two lines that
 * name the same key are one key, and this is what says so — both when the later
 * one replaces the earlier and when it is only worth a warning. */
static struct keybinding *binding_lookup(struct config *config,
		const struct keybinding *binding) {
	for (int i = 0; i < config->binding_count; i++) {
		if (config->bindings[i].sym == binding->sym
				&& config->bindings[i].mods == binding->mods) {
			return &config->bindings[i];
		}
	}
	return NULL;
}

/* Adds a binding, or replaces the one on the same key: a config that says
 * `bind super+q = float` means that key, not a second meaning for it. The
 * caller warns when the file wrote the key twice, so the replaced line is not
 * lost without a word. */
static bool binding_put(struct config *config, const struct keybinding *binding,
		char *err, size_t errlen) {
	struct keybinding *existing = binding_lookup(config, binding);
	if (existing != NULL) {
		existing->action = binding->action;
		existing->arg = binding->arg;
		snprintf(existing->command, BINDING_COMMAND, "%s", binding->command);
		existing->from_file = binding->from_file;
		existing->line = binding->line;
		return true;
	}
	if (config->binding_count == MAX_BINDINGS) {
		snprintf(err, errlen, "more than %d bindings", MAX_BINDINGS);
		return false;
	}
	config->bindings[config->binding_count++] = *binding;
	return true;
}

/* True when a binding the file wrote names the same modifiers and key. The
 * defaults are written with Super and only moved to `mod` later, so this is
 * what says a default and a file line are one key after that move. */
static bool binding_shadowed(const struct keybinding *bindings, int count,
		const struct keybinding *binding) {
	for (int i = 0; i < count; i++) {
		if (bindings[i].from_file && bindings[i].sym == binding->sym
				&& bindings[i].mods == binding->mods) {
			return true;
		}
	}
	return false;
}

/* One row per action: the word the file writes, the action, and what follows it.
 * One table for both directions — parsing, and describing a binding back to the
 * person in a warning — so the two cannot drift. */
struct action {
	const char *name;
	enum binding_action action;
	// 0: no argument, 1: a workspace, 2: a command line, 3: a step,
	// 4: a layout
	int argument;
};

static const struct action actions[] = {
		{ "quit", BIND_QUIT, 0 },
		{ "close", BIND_CLOSE, 0 },
		{ "swap", BIND_SWAP, 0 },
		{ "float", BIND_FLOAT, 0 },
		{ "reload", BIND_RELOAD, 0 },
		{ "workspace", BIND_WORKSPACE, 1 },
		{ "send", BIND_SEND, 1 },
		{ "spawn", BIND_SPAWN, 2 },
		{ "fullscreen", BIND_FULLSCREEN, 0 },
		{ "maximize", BIND_MAXIMIZE, 0 },
		{ "zoom", BIND_ZOOM, 0 },
		{ "setmfact", BIND_SETMFACT, 3 },
		{ "incnmaster", BIND_INCNMASTER, 3 },
		{ "layout", BIND_LAYOUT, 4 },
};

/* "workspace 2", "send 3", "quit": an action and its argument, if it has one. */
static bool action_parse(const char *text, struct keybinding *binding,
		char *err, size_t errlen) {
	for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++) {
		size_t len = strlen(actions[i].name);
		if (strncmp(text, actions[i].name, len) != 0) {
			continue;
		}
		const char *rest = text + len;
		if (actions[i].argument == 0) {
			if (*rest != '\0') {
				continue;
			}
			binding->action = actions[i].action;
			binding->arg = 0;
			return true;
		}
		if (*rest != ' ') {
			continue;
		}
		rest++;
		if (actions[i].argument == 2) {
			if (*rest == '\0' || strlen(rest) >= BINDING_COMMAND) {
				snprintf(err, errlen, "spawn needs a command of at most %d "
					"characters", BINDING_COMMAND - 1);
				return false;
			}
			binding->action = actions[i].action;
			snprintf(binding->command, BINDING_COMMAND, "%s", rest);
			return true;
		}
		char *end = NULL;
		long value = strtol(rest, &end, 10);
		if (actions[i].argument == 4) {
			enum layout layout;
			if (!layout_from_name(rest, &layout)) {
				snprintf(err, errlen,
					"a layout is tile, float or monocle");
				return false;
			}
			binding->action = actions[i].action;
			binding->arg = (int)layout;
			return true;
		}
		if (actions[i].argument == 3) {
			if (end == rest || *end != '\0' || value < -100
					|| value > 100) {
				snprintf(err, errlen,
					"%s takes a step -100..100", actions[i].name);
				return false;
			}
			binding->action = actions[i].action;
			binding->arg = (int)value;
			return true;
		}
		if (end == rest || *end != '\0' || value < 1
				|| value > WORKSPACES) {
			snprintf(err, errlen, "a workspace is a number 1..%d",
				WORKSPACES);
			return false;
		}
		binding->action = actions[i].action;
		binding->arg = (int)value;
		return true;
	}
	snprintf(err, errlen, "unknown action '%s'", text);
	return false;
}

/* "tile", "float", "monocle": the layout a name means. One copy, because the
 * config file, the `layout` action and the channel's command all name it — and a
 * table rather than a chain of comparisons because the warning about a replaced
 * `layout` binding needs the name that goes with the number. */
static const char *layout_names[] = {
	[LAYOUT_TILE] = "tile",
	[LAYOUT_FLOAT] = "float",
	[LAYOUT_MONOCLE] = "monocle",
};

bool layout_from_name(const char *name, enum layout *layout) {
	for (size_t i = 0; i < sizeof(layout_names) / sizeof(layout_names[0]); i++) {
		if (strcmp(name, layout_names[i]) == 0) {
			*layout = (enum layout)i;
			return true;
		}
	}
	return false;
}

static const char *layout_to_name(enum layout layout) {
	if (layout < 0
			|| (size_t)layout >= sizeof(layout_names) / sizeof(layout_names[0])) {
		return "?";
	}
	return layout_names[layout];
}

/* A binding back in the words the file writes it in: what a warning about a line
 * that was replaced has to say, since the line itself is not quoted back. */
static void binding_describe(const struct keybinding *binding, char *out,
		size_t outlen) {
	for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++) {
		if (actions[i].action != binding->action) {
			continue;
		}
		switch (actions[i].argument) {
		case 2:
			snprintf(out, outlen, "%s %s", actions[i].name,
				binding->command);
			return;
		case 4:
			snprintf(out, outlen, "%s %s", actions[i].name,
				layout_to_name((enum layout)binding->arg));
			return;
		case 1:
		case 3:
			snprintf(out, outlen, "%s %d", actions[i].name, binding->arg);
			return;
		default:
			snprintf(out, outlen, "%s", actions[i].name);
			return;
		}
	}
	snprintf(out, outlen, "an action that is no longer known");
}

/* "super+shift" to the bits a binding stores: the four modifiers, in any order,
 * and nothing else. Named one by one rather than with a table because the names
 * are what a person types and the error has to repeat the one that was wrong. */
bool modifiers_parse(const char *text, uint32_t *mods, char *err,
		size_t errlen) {
	*mods = 0;
	if (*text == '\0') {
		return true;
	}
	char copy[64];
	snprintf(copy, sizeof(copy), "%s", text);
	char *save = NULL;
	for (char *token = strtok_r(copy, "+", &save); token != NULL;
			token = strtok_r(NULL, "+", &save)) {
		uint32_t bit;
		if (strcmp(token, "super") == 0 || strcmp(token, "logo") == 0) {
			bit = WLR_MODIFIER_LOGO;
		} else if (strcmp(token, "alt") == 0) {
			bit = WLR_MODIFIER_ALT;
		} else if (strcmp(token, "ctrl") == 0
				|| strcmp(token, "control") == 0) {
			bit = WLR_MODIFIER_CTRL;
		} else if (strcmp(token, "shift") == 0) {
			bit = WLR_MODIFIER_SHIFT;
		} else {
			snprintf(err, errlen, "unknown modifier '%s'", token);
			return false;
		}
		*mods |= bit;
	}
	return true;
}

/* "alt+return", "ctrl+shift+q", or a key on its own for what has no modifier:
 * the modifiers before the last `+` are the whole of what the binding wants. */
static bool binding_parse(const char *text, struct keybinding *binding,
		char *err, size_t errlen) {
	const char *plus = strrchr(text, '+');
	const char *name = plus == NULL ? text : plus + 1;
	char modifiers[64] = "";
	if (plus != NULL) {
		size_t mods_len = (size_t)(plus - text);
		if (mods_len >= sizeof(modifiers)) {
			snprintf(err, errlen, "the modifiers are too long");
			return false;
		}
		memcpy(modifiers, text, mods_len);
		modifiers[mods_len] = '\0';
	}
	if (!modifiers_parse(modifiers, &binding->mods, err, errlen)) {
		return false;
	}
	if (!key_from_name(name, &binding->sym)) {
		snprintf(err, errlen, "unknown key '%s'", name);
		return false;
	}
	binding->from_file = true;
	return true;
}

/* A whole number in a range, with nothing after it: a config value is not a
 * prefix of something else. */
static bool parse_int(const char *text, int min, int max, int *out) {
	char *end = NULL;
	long value = strtol(text, &end, 10);
	if (end == text || *end != '\0' || value < min || value > max) {
		return false;
	}
	*out = (int)value;
	return true;
}

/* A colour as a person writes it, `#RRGGBB`, or `RRGGBB` like the control
 * channel's commands: the one number the backdrop, the gradient's stops and the
 * wallpaper's colour are written in. */
static bool parse_color(const char *text, uint32_t *out) {
	const char *digits = *text == '#' ? text + 1 : text;
	char *end = NULL;
	unsigned long color = strtoul(digits, &end, 16);
	if (*digits == '\0' || end == NULL || *end != '\0' || color > 0xffffff) {
		return false;
	}
	*out = (uint32_t)color;
	return true;
}

/* The same for a float: sigma is one, and the post-processing parameters are
 * not configurable, so this is the only one. */
static bool parse_float(const char *text, float min, float max, float *out) {
	char *end = NULL;
	float value = strtof(text, &end);
	if (end == text || *end != '\0' || value < min || value > max) {
		return false;
	}
	*out = value;
	return true;
}

/* The words of a `rule` line: a token is a run of characters up to a space, or a
 * quoted string, which is how a title with spaces stays one token. The titles a
 * rule exists for are sentences ("Private Browsing — Mozilla Firefox"), and the
 * rest of the line is space separated, so this is the one place the file needs
 * quotes. */
static int rule_split(char *line, char *tokens[], int max) {
	int count = 0;
	char *p = line;

	while (*p != '\0' && count < max) {
		while (*p == ' ' || *p == '\t') {
			*p++ = '\0';
		}
		if (*p == '\0') {
			break;
		}
		if (*p == '"') {
			tokens[count++] = ++p;
			while (*p != '\0' && *p != '"') {
				p++;
			}
			if (*p == '"') {
				*p++ = '\0';
			}
		} else {
			tokens[count++] = p;
			while (*p != '\0' && *p != ' ' && *p != '\t') {
				p++;
			}
		}
	}
	return count;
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

/* What the file says that does not stop it from being applied but is almost
 * certainly a mistake: a key bound on two lines, where the first one has no
 * effect. Collected while parsing and logged only once the whole file is taken,
 * so a file that is rejected does not report warnings about a config nobody has. */
#define CONFIG_WARNINGS 8
#define CONFIG_WARNING 200

struct warnings {
	char text[CONFIG_WARNINGS][CONFIG_WARNING];
	int count;
	int dropped;
};

static void warn_add(struct warnings *warnings, const char *fmt, ...) {
	if (warnings == NULL) {
		return;
	}
	if (warnings->count == CONFIG_WARNINGS) {
		warnings->dropped++;
		return;
	}
	va_list args;
	va_start(args, fmt);
	vsnprintf(warnings->text[warnings->count], CONFIG_WARNING, fmt, args);
	va_end(args);
	warnings->count++;
}

/* At ERROR because it is the level a log always shows, and a line that has no
 * effect is not something to find out by pressing the key and watching nothing
 * happen. */
static void warnings_log(const struct warnings *warnings) {
	if (warnings == NULL) {
		return;
	}
	for (int i = 0; i < warnings->count; i++) {
		wlr_log(WLR_ERROR, "new-wm: config: %s", warnings->text[i]);
	}
	if (warnings->dropped > 0) {
		wlr_log(WLR_ERROR, "new-wm: config: and %d more like it",
			warnings->dropped);
	}
}

/* Reads the file into `config`, which comes in holding the defaults. Returns
 * false with a message that names the line — the file is only applied when the
 * whole of it parses. Warnings about lines that parse but cannot do anything are
 * collected in `warnings`, which may be NULL. */
static bool config_parse(const char *path, struct config *config, char *err,
		size_t errlen, struct warnings *warnings) {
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
		if (strcmp(key, "out_gaps") == 0) {
			char *end = NULL;
			long gaps = strtol(value, &end, 10);
			good = end != value && *end == '\0' && gaps >= 0 && gaps <= 1000;
			if (good) {
				config->out_gaps = (int)gaps;
			} else {
				snprintf(detail, sizeof(detail),
					"out_gaps is a number 0..1000");
			}
		} else if (strcmp(key, "snap") == 0) {
			char *end = NULL;
			long snap = strtol(value, &end, 10);
			good = end != value && *end == '\0' && snap >= 0 && snap <= 1000;
			if (good) {
				config->snap = (int)snap;
			} else {
				snprintf(detail, sizeof(detail),
					"snap is a number 0..1000");
			}
		} else if (strcmp(key, "gaps") == 0) {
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
		} else if (strcmp(key, "layout") == 0) {
			good = layout_from_name(value, &config->layout);
			if (!good) {
				snprintf(detail, sizeof(detail),
					"layout = <tile|float|monocle>");
			}
		} else if (strncmp(key, "layout ", 7) == 0) {
			int index = 0;
			enum layout layout;
			good = parse_int(trim(key + 7), 1, WORKSPACES, &index)
				&& layout_from_name(value, &layout);
			if (good) {
				config->workspace_layout[index - 1] = (int)layout;
			} else {
				snprintf(detail, sizeof(detail),
					"layout <1..%d> = <tile|float|monocle>", WORKSPACES);
			}
		} else if (strcmp(key, "mod") == 0) {
			uint32_t mods = 0;
			good = modifiers_parse(value, &mods, detail, sizeof(detail))
				&& mods != 0;
			if (good) {
				config->mod_key = mods;
			} else if (detail[0] == '\0') {
				snprintf(detail, sizeof(detail),
					"mod = <super|alt|ctrl|shift>, one or more");
			}
		} else if (strncmp(key, "bind ", 5) == 0) {
			struct keybinding binding = {0};
			good = binding_parse(trim(key + 5), &binding, detail,
				sizeof(detail))
				&& action_parse(value, &binding, detail, sizeof(detail));
			if (good) {
				binding.line = number;
				const struct keybinding *replaced =
					binding_lookup(config, &binding);
				// Only a line replacing another line: a file that gives a
				// default key another action is doing what it is there for
				if (replaced != NULL && replaced->from_file) {
					char was[CONFIG_WARNING];
					binding_describe(replaced, was, sizeof(was));
					warn_add(warnings, "line %d: `%s` was already bound to "
						"`%s` on line %d, so that line has no effect",
						number, trim(key + 5), was, replaced->line);
				}
				good = binding_put(config, &binding, detail,
					sizeof(detail));
			}
		} else if (strcmp(key, "blur") == 0) {
			int passes = 0;
			int radius = 0;
			char extra[8] = "";
			good = sscanf(value, "%d %d %7s", &passes, &radius, extra) == 2
				&& passes >= 0 && passes <= 8
				&& radius >= 0 && radius <= 64;
			if (good) {
				config->blur_passes = passes;
				config->blur_radius = radius;
			} else {
				snprintf(detail, sizeof(detail),
					"blur = <passes 0..8> <radius 0..64>");
			}
		} else if (strcmp(key, "shadow") == 0) {
			good = parse_float(value, 0.0f, 200.0f, &config->shadow_sigma);
			if (!good) {
				snprintf(detail, sizeof(detail),
					"shadow = <sigma 0..200>");
			}
		} else if (strcmp(key, "border") == 0) {
			good = parse_int(value, 0, 64, &config->border_width);
			if (!good) {
				snprintf(detail, sizeof(detail), "border = <px 0..64>");
			}
		} else if (strcmp(key, "radius") == 0) {
			int radius = 0;
			good = parse_int(value, 0, 200, &radius);
			if (good) {
				config->corner_radii = corner_radii_all(radius);
			} else {
				snprintf(detail, sizeof(detail), "radius = <px 0..200>");
			}
		} else if (strcmp(key, "corner_radii") == 0) {
			int radii[4] = {0};
			char extra[8] = "";
			good = sscanf(value, "%d %d %d %d %7s", &radii[0], &radii[1],
				&radii[2], &radii[3], extra) == 4;
			for (int i = 0; good && i < 4; i++) {
				good = radii[i] >= 0 && radii[i] <= 200;
			}
			if (good) {
				config->corner_radii = corner_radii_new(radii[0], radii[1],
					radii[2], radii[3]);
			} else {
				snprintf(detail, sizeof(detail),
					"corner_radii = <tl> <tr> <br> <bl>, each 0..200");
			}
		} else if (strcmp(key, "smart_border") == 0) {
			int enabled = 0;
			good = parse_int(value, 0, 1, &enabled);
			if (good) {
				config->smart_border = enabled != 0;
			} else {
				snprintf(detail, sizeof(detail),
					"smart_border = <0|1>");
			}
		} else if (strcmp(key, "gradient") == 0) {
			// `off` is what the default is; an angle in degrees, CSS's order
			if (strcmp(value, "off") == 0) {
				config->gradient = false;
				good = true;
			} else {
				good = parse_float(value, 0.0f, 360.0f,
					&config->gradient_angle);
				if (good) {
					config->gradient = true;
				} else {
					snprintf(detail, sizeof(detail),
						"gradient = off|<degrees 0..360>");
				}
			}
		} else if (strcmp(key, "gradient_from") == 0
				|| strcmp(key, "gradient_to") == 0) {
			uint32_t color = 0;
			good = parse_color(value, &color);
			if (good) {
				if (key[9] == 'f') {
					config->gradient_from = color;
				} else {
					config->gradient_to = color;
				}
			} else {
				snprintf(detail, sizeof(detail),
					"%s = <#RRGGBB>", key);
			}
		} else if (strcmp(key, "wallpaper_color") == 0) {
			good = parse_color(value, &config->wallpaper_color);
			if (!good) {
				snprintf(detail, sizeof(detail),
					"wallpaper_color = <#RRGGBB>");
			}
		} else if (strcmp(key, "wallpaper_path") == 0) {
			good = *value != '\0' && strlen(value) < PATH_MAX;
			if (good) {
				snprintf(config->wallpaper_path,
					sizeof(config->wallpaper_path), "%s", value);
			} else {
				snprintf(detail, sizeof(detail),
					"wallpaper_path = <png file, or nothing>");
			}
		} else if (strcmp(key, "blur_cache") == 0) {
			int enabled = 0;
			good = parse_int(value, 0, 1, &enabled);
			if (good) {
				config->blur_cache = enabled != 0;
			} else {
				snprintf(detail, sizeof(detail),
					"blur_cache = <0|1>");
			}
		} else if (strcmp(key, "exec") == 0) {
			// A line each, so two programs are two lines and neither has to be
			// quoted; they run in the order the file gives them
			good = *value != '\0' && strlen(value) < BINDING_COMMAND
				&& config->autostart_count < MAX_AUTOSTART;
			if (good) {
				snprintf(config->autostart[config->autostart_count++],
					BINDING_COMMAND, "%s", value);
			} else if (config->autostart_count == MAX_AUTOSTART) {
				snprintf(detail, sizeof(detail),
					"more than %d exec lines", MAX_AUTOSTART);
			} else {
				snprintf(detail, sizeof(detail),
					"exec = <command of at most %d characters>",
					BINDING_COMMAND - 1);
			}
		} else if (strcmp(key, "monitor") == 0) {
			// `<name> off`: the panel that is on the other side of the room, and
			// the words are the ones the channel's `monitor` takes. `on` is what
			// a config file means when it says nothing, so writing it is an error
			// that says what the line should look like
			char name[MONITOR_NAME_MAX] = {0};
			char state[16] = {0};
			int fields = sscanf(value, "%63s %15s", name, state);
			// The set says no when it is full, or when the name would not fit —
			// a truncated name matches nothing, or the wrong output
			if (fields != 2 || strcmp(state, "off") != 0) {
				snprintf(detail, sizeof(detail),
					"monitor = <output name> off");
				good = false;
			} else if (!monitor_names_set(&config->monitors_off, name, true)) {
				snprintf(detail, sizeof(detail),
					"more than %d monitor lines", MONITOR_NAMES_MAX);
				good = false;
			} else {
				good = true;
			}
		} else if (strcmp(key, "rule") == 0) {
			// `<app_id|*> "<title|*>" [float|tile] [workspace <n>]`: the app_id
			// is one word (an app_id has no spaces), the title is quoted because
			// a page title is a sentence, and `*` is "anything" in either place.
			// The actions are words too, in the order a window goes through them
			char *tokens[8];
			int count = rule_split(value, tokens, 8);
			good = false;
			snprintf(detail, sizeof(detail), "rule = <app_id|*> \"<title|*>\" "
				"[float|tile] [workspace <n>]");
			if (count >= 2 && config->rules_count < MAX_RULES) {
				struct rule *rule = &config->rules[config->rules_count];
				rule->floating = -1;
				rule->workspace = 0;
				bool ok_rule = true;
				if (strcmp(tokens[0], "*") != 0) {
					ok_rule = strlen(tokens[0]) < RULE_APP_ID;
					if (ok_rule) {
						snprintf(rule->app_id, RULE_APP_ID, "%s", tokens[0]);
					}
				}
				if (ok_rule && strcmp(tokens[1], "*") != 0) {
					ok_rule = strlen(tokens[1]) < RULE_TITLE;
					if (ok_rule) {
						snprintf(rule->title, RULE_TITLE, "%s", tokens[1]);
					}
				}
				for (int i = 2; ok_rule && i < count; i++) {
					if (strcmp(tokens[i], "float") == 0) {
						rule->floating = 1;
					} else if (strcmp(tokens[i], "tile") == 0) {
						rule->floating = 0;
					} else if (strcmp(tokens[i], "workspace") == 0
							&& i + 1 < count) {
						if (!parse_int(tokens[++i], 1, WORKSPACES,
								&rule->workspace)) {
							ok_rule = false;
						}
					} else {
						ok_rule = false;
					}
				}
				if (ok_rule) {
					config->rules_count++;
					good = true;
				}
			} else if (config->rules_count == MAX_RULES) {
				snprintf(detail, sizeof(detail),
					"more than %d rule lines", MAX_RULES);
			}
		} else if (strcmp(key, "animations") == 0) {
			good = parse_int(value, 0, 10000, &config->animations_ms);
			if (!good) {
				snprintf(detail, sizeof(detail),
					"animations = <ms 0..10000>");
			}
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
void config_apply(struct wm *wm, const struct config *config, bool startup) {
	// The gap and the border are part of the box a window is given, so a change
	// in either is a change of the layout; the rest is a change of what is drawn
	// on that box
	bool relayout = config->gaps != wm->gaps
		|| config->out_gaps != wm->out_gaps
		|| config->border_width != wm->border_width
		// `smart_border` decides whether a window has a border at all, and
		// that is room in its box, not paint on it
		|| config->smart_border != wm->smart_border;
	// The file's `layout` is the one the compositor starts in, and every workspace
	// starts in it unless the file names that workspace — `layout 2 = monocle` —
	// because a workspace the session never visited still starts where the file
	// says. A reload does not move it: the person has a key for that, and taking
	// the windows back to the file's layout on every edit is not what `reload`
	// means
	if (startup) {
		for (int i = 0; i < WORKSPACES; i++) {
			enum layout layout = config->workspace_layout[i] < 0
				? config->layout
				: (enum layout)config->workspace_layout[i];
			if (wm->workspaces[i].layout == layout) {
				continue;
			}
			wm->workspaces[i].layout = layout;
			relayout = true;
		}
	}
	wm->gaps = config->gaps;
	wm->out_gaps = config->out_gaps;
	wm->snap = config->snap;
	wm->border_width = config->border_width;
	wm->smart_border = config->smart_border;
	wm->gradient = config->gradient;
	wm->gradient_angle = config->gradient_angle;
	wm->gradient_from = config->gradient_from;
	wm->gradient_to = config->gradient_to;
	wm->blur_passes = config->blur_passes;
	wm->blur_radius = config->blur_radius;
	wm->shadow_sigma = config->shadow_sigma;
	wm->corner_radii = config->corner_radii;
	// A renderer with no animation pass draws the built-in fades only on Vulkan;
	// a config that asks for one where there is none keeps the compositor
	// working and says so, instead of refusing the whole file
	if (config->animations_ms > 0 && !wm->animation_supported) {
		wlr_log(WLR_INFO, "new-wm: animations = %d ignored, the renderer has "
			"no animation pass", config->animations_ms);
		wm->animations_ms = 0;
	} else {
		wm->animations_ms = config->animations_ms;
	}
	memcpy(wm->workspace_name, config->names, sizeof(wm->workspace_name));
	memcpy(wm->bindings, config->bindings, sizeof(wm->bindings));
	wm->binding_count = config->binding_count;
	// `mod = alt` moves the keys nobody rebound, and the mouse with them: a
	// person who moves the WM's modifier expects the defaults to move too, and
	// a binding they wrote keeps the modifiers they wrote
	wm->mod_key = config->mod_key;
	for (int i = 0; i < wm->binding_count; i++) {
		if (!wm->bindings[i].from_file) {
			wm->bindings[i].mods = (wm->bindings[i].mods
				& ~WLR_MODIFIER_LOGO) | wm->mod_key;
		}
	}
	// ...and a default the file now names has to go with its key. The file is
	// read before `mod` moves the defaults, so `mod = alt` and
	// `bind alt+Return = spawn foot` are two keys at parse time and one key
	// afterwards; the file's line is the one that means it, and without this
	// pass the default `Return = zoom` is earlier in the table and wins.
	for (int i = 0; i < wm->binding_count; ) {
		if (!wm->bindings[i].from_file && binding_shadowed(wm->bindings,
				wm->binding_count, &wm->bindings[i])) {
			memmove(&wm->bindings[i], &wm->bindings[i + 1],
				(size_t)(wm->binding_count - i - 1) * sizeof(*wm->bindings));
			wm->binding_count--;
			continue;
		}
		i++;
	}
	memcpy(wm->autostart, config->autostart, sizeof(wm->autostart));
	wm->autostart_count = config->autostart_count;
	// The rules are the file's, and a window that maps asks them what to do with
	// it: a reload changes what the next window gets, not the one on screen
	memcpy(wm->rules, config->rules, sizeof(wm->rules));
	wm->rules_count = config->rules_count;
	// The file's `monitor` lines go into the same list the channel writes, so a
	// line and a `monitor off` are one state: the panel stays dark across a
	// replug, and `monitor on` is what takes its name out. A name the file no
	// longer has is left as it is — the file says what to switch off, and coming
	// back on is a command
	for (int i = 0; i < config->monitors_off.count; i++) {
		monitor_off_name_set(wm, config->monitors_off.names[i], true);
	}
	monitors_off_apply(wm);
	// The cache is a node per output, not a value the renderer reads, so turning
	// it on or off is a change to what exists; leaving it alone is not
	if (config->blur_cache != wm->blur_cache) {
		blur_cache_set(wm, config->blur_cache);
	}

	// The backdrop. The colour comes first and stays underneath: an image's alpha
	// is composited over it, and a path that cannot be read is reported and
	// leaves the colour — a reload is not refused because of a picture, but it
	// does not leave the previous one up as if nothing had happened either
	struct wallpaper next = {0};
	wallpaper_solid(&next, config->wallpaper_color);
	if (config->wallpaper_path[0] != '\0') {
		char detail[256];
		// A failed decode leaves the colour it started from: the picture is
		// reported, the screen is not left black
		if (!wallpaper_image(&next, config->wallpaper_path, detail,
				sizeof(detail))) {
			wlr_log(WLR_ERROR, "new-wm: wallpaper_path: %s", detail);
		}
	}
	wallpaper_apply(wm, &next);
	effects_refresh(wm);
	if (relayout) {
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
	struct warnings warnings = {0};
	if (wm->config_path[0] != '\0') {
		char err[256];
		if (config_parse(wm->config_path, &config, err, sizeof(err),
				&warnings)) {
			wlr_log(WLR_INFO, "new-wm: config from %s", wm->config_path);
			// Only a file that is taken, so that a rejected one does not
			// report warnings about a config nobody has
			warnings_log(&warnings);
		} else if (strstr(err, "cannot open") == NULL) {
			// Missing is the normal case; unreadable is worth saying out loud
			wlr_log(WLR_ERROR, "new-wm: %s", err);
			wlr_log(WLR_ERROR, "new-wm: keeping the defaults");
			config_defaults(&config);
		}
	}
	config_apply(wm, &config, true);
}

/* The `exec` lines, run once: here, and not in config_apply(), because a program
 * needs the socket the compositor has not made yet when the file is read, and
 * because `reload` reads the file again but is not a reason to start everything
 * a second time. */
void config_autostart(struct wm *wm) {
	for (int i = 0; i < wm->autostart_count; i++) {
		spawn_command(wm->autostart[i]);
	}
}

/* The file as it is now, for the stamp a read leaves behind and the watcher
 * compares. A file that is not there is a stamp of its own: creating one is an
 * edit, and so is the first save of a config nobody had. */
static void config_stamp_get(const char *path, struct config_stamp *stamp) {
	struct stat st;
	if (path[0] == '\0' || stat(path, &st) != 0) {
		stamp->present = false;
		return;
	}
	stamp->present = true;
	stamp->mtime = st.st_mtim;
	stamp->size = (long long)st.st_size;
}

static bool config_stamp_same(const struct config_stamp *a,
		const struct config_stamp *b) {

	if (a->present != b->present) {
		return false;
	}
	if (!a->present) {
		return true;
	}
	return a->mtime.tv_sec == b->mtime.tv_sec
		&& a->mtime.tv_nsec == b->mtime.tv_nsec
		&& a->size == b->size;
}

/* `reload`: the same file, read again. Nothing is applied unless all of it
 * parses, and the error says which line is wrong. The stamp is taken either way:
 * a file caught half-written is reported once, not once per tick until the next
 * save. */
bool config_reload(struct wm *wm, char *err, size_t errlen) {
	if (wm->config_path[0] == '\0') {
		snprintf(err, errlen, "no config file: $NEW_WM_CONFIG and "
			"$XDG_CONFIG_HOME are empty");
		return false;
	}
	config_stamp_get(wm->config_path, &wm->config_stamp);
	struct config config;
	config_defaults(&config);
	struct warnings warnings = {0};
	if (!config_parse(wm->config_path, &config, err, errlen, &warnings)) {
		return false;
	}
	warnings_log(&warnings);
	config_apply(wm, &config, false);
	return true;
}

/* The file once a second, and its stamp compared with the one the last read
 * left: a `stat` and not an inotify watch, because an editor that saves by
 * writing another file and renaming it over this one keeps the path and loses
 * the inode, and a tick has nothing to lose. A second is also the debounce — a
 * file that is still being written does not parse, so what is on screen stays as
 * it was until it does. */
#define CONFIG_WATCH_MS 1000

static int config_watch_tick(void *data) {
	struct wm *wm = data;
	struct config_stamp now;

	// A wayland timer is one shot: the next tick is armed here, and not at the
	// end, so that a changed file and an unchanged one both keep the watch
	wl_event_source_timer_update(wm->config_watch, CONFIG_WATCH_MS);
	config_stamp_get(wm->config_path, &now);
	if (config_stamp_same(&now, &wm->config_stamp)) {
		return 0;
	}
	char err[256] = "";
	if (!config_reload(wm, err, sizeof(err))) {
		wlr_log(WLR_ERROR, "new-wm: config changed, keeping what is on "
			"screen: %s", err);
	}
	return 0;
}

void config_watch_start(struct wm *wm) {
	config_stamp_get(wm->config_path, &wm->config_stamp);
	struct wl_event_loop *loop = wl_display_get_event_loop(wm->display);
	wm->config_watch = wl_event_loop_add_timer(loop, config_watch_tick, wm);
	if (wm->config_watch == NULL) {
		wlr_log(WLR_ERROR, "new-wm: cannot watch %s, `reload` still works",
			wm->config_path);
		return;
	}
	wl_event_source_timer_update(wm->config_watch, CONFIG_WATCH_MS);
}
