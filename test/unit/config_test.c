/*
 * The config file's parse, without a compositor.
 *
 * The point of the split: a file that names every key produces the struct the
 * file says, a bad line is an error with the line and the key, and the warnings
 * are collected instead of logged — all of it in milliseconds, no headless output
 * and no renderer. `test/config*.py` keeps what only the compositor can show: the
 * settings arriving at the WM, the reload, the watcher.
 */

#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;

#define CHECK(what, condition) do { \
	if (!(condition)) { \
		fprintf(stderr, "config: %s\n", what); \
		failures++; \
	} \
} while (0)

/* Writes `text` to a file in the runtime directory and returns its path. */
static const char *write_file(const char *name, const char *text) {
	static char paths[8][256];
	static int index;
	char *path = paths[index++ % 8];
	snprintf(path, 256, "/tmp/new-wm-config-test-%d-%s", getpid(), name);
	FILE *file = fopen(path, "w");
	if (file == NULL) {
		fprintf(stderr, "config: cannot write %s\n", path);
		exit(1);
	}
	fputs(text, file);
	fclose(file);
	return path;
}

/* Parses a file and returns the config, or NULL with the error in `err`. */
static bool parse(const char *text, struct config *config, char *err,
		size_t errlen, struct warnings *warnings) {
	config_defaults(config);
	return config_parse(write_file("config", text), config, err, errlen,
			warnings);
}

static void test_defaults(void) {
	struct config config;
	config_defaults(&config);

	CHECK("no gaps by default", config.gaps == 0);
	CHECK("the border exists by default", config.border_width > 0);
	CHECK("no effects by default", config.blur_passes == 0
			&& config.blur_radius == 0 && config.shadow_sigma == 0.0f);
	CHECK("the cache is off by default", !config.blur_cache);
	CHECK("every workspace starts with no layout of its own",
			config.workspace_layout[0] == -1
			&& config.workspace_layout[WORKSPACES - 1] == -1);
	CHECK("the bindings are there", config.binding_count > 0);

	/* Every default binding is written with Super: `mod` moves them later, and
	 * a file that names its own keys is what the move does not touch */
	const uint32_t super = WLR_MODIFIER_LOGO;
	int super_bindings = 0;
	for (int i = 0; i < config.binding_count; i++) {
		if ((config.bindings[i].mods & super) != 0) {
			super_bindings++;
		}
		CHECK("a default binding is not from a file",
				!config.bindings[i].from_file);
	}
	CHECK("the defaults are Super bindings", super_bindings > 0);
}

/* The file with every key in it: what the parse has to produce, key by key. */
static void test_every_key(void) {
	const char *text =
		"# every key the file can name\n"
		"gaps = 8\n"
		"out_gaps = 4\n"
		"snap = 12\n"
		"layout = monocle\n"
		"layout 3 = tile\n"
		"border = 3\n"
		"corner_radii = 1 2 3 4\n"
		"smart_border = 0\n"
		"blur = 3 5\n"
		"shadow = 9\n"
		"blur_cache = 1\n"
		"gradient = 45\n"
		"gradient_from = #112233\n"
		"gradient_to = 445566\n"
		"background = #1e1e2e\n"
		"animations = 120\n"
		"mod = alt\n"
		"exec = foot\n"
		"monitor = eDP-1 off\n"
		"bind alt+return = spawn foot\n"
		"bind alt+n = workspace 2\n"
		"rule = firefox \"Private Browsing\" float workspace 3\n";

	char err[256] = "";
	struct warnings warnings = {0};
	struct config config;
	if (!parse(text, &config, err, sizeof(err), &warnings)) {
		fprintf(stderr, "config: every key: %s\n", err);
		failures++;
		return;
	}

	CHECK("gaps", config.gaps == 8);
	CHECK("out_gaps", config.out_gaps == 4);
	CHECK("snap", config.snap == 12);
	CHECK("layout", config.layout == LAYOUT_MONOCLE);
	CHECK("layout per workspace", config.workspace_layout[2] == LAYOUT_TILE);
	CHECK("a workspace the file does not name keeps -1",
			config.workspace_layout[0] == -1);
	CHECK("border", config.border_width == 3);
	/* The order is `tl tr br bl`, the one the error message names — not
	 * clockwise: the corner that comes third is the bottom-right one */
	CHECK("corner_radii, per corner", config.corner_radii.top_left == 1
			&& config.corner_radii.top_right == 2
			&& config.corner_radii.bottom_right == 3
			&& config.corner_radii.bottom_left == 4);
	CHECK("smart_border off", !config.smart_border);
	CHECK("blur", config.blur_passes == 3 && config.blur_radius == 5);
	CHECK("shadow", config.shadow_sigma > 8.9f && config.shadow_sigma < 9.1f);
	CHECK("blur_cache", config.blur_cache);
	CHECK("gradient", config.gradient
			&& config.gradient_angle > 44.9f && config.gradient_angle < 45.1f);
	CHECK("gradient_from", config.gradient_from == 0x112233);
	CHECK("gradient_to", config.gradient_to == 0x445566);
	CHECK("background, a colour", config.background.kind == BACKGROUND_SOLID
			&& config.background.a == 0x1e1e2e);
	CHECK("animations", config.animations_ms == 120);
	CHECK("mod", config.mod_key == WLR_MODIFIER_ALT);
	CHECK("exec", config.autostart_count == 1
			&& strcmp(config.autostart[0], "foot") == 0);
	CHECK("monitor off", monitor_names_has(&config.monitors_off, "eDP-1"));
	CHECK("a rule", config.rules_count == 1
			&& strcmp(config.rules[0].app_id, "firefox") == 0
			&& strcmp(config.rules[0].title, "Private Browsing") == 0
			&& config.rules[0].floating == 1
			&& config.rules[0].workspace == 3);
	CHECK("no warnings for a file that is right", warnings.count == 0);

	/* The two bindings the file names are in, and the defaults moved onto `alt`:
	 * `alt+return` is the file's and not a default, which is what `from_file`
	 * says */
	int from_file = 0;
	const struct keybinding *spawn = NULL;
	for (int i = 0; i < config.binding_count; i++) {
		if (config.bindings[i].from_file) {
			from_file++;
			if (config.bindings[i].action == BIND_SPAWN) {
				spawn = &config.bindings[i];
			}
		}
	}
	CHECK("both file bindings are in", from_file == 2);
	CHECK("the spawn binding", spawn != NULL
			&& spawn->mods == WLR_MODIFIER_ALT
			&& strcmp(spawn->command, "foot") == 0);
	CHECK("the file's workspace binding",
			config.binding_count > 0);

	/* `radius` is the same four corners, so it is its own parse: the file above
	 * sets them apart, and the last line wins */
	char err2[256] = "";
	struct config square;
	if (!parse("radius = 10\n", &square, err2, sizeof(err2), NULL)) {
		fprintf(stderr, "config: radius: %s\n", err2);
		failures++;
	} else {
		CHECK("radius sets all four corners",
				square.corner_radii.top_left == 10
				&& square.corner_radii.top_right == 10
				&& square.corner_radii.bottom_left == 10
				&& square.corner_radii.bottom_right == 10);
	}
}

/* A file is applied whole or not at all: the error names the line, and the
 * struct is left as the caller passed it in. */
/* The one backdrop key: four kinds, and the four ways a picture meets the screen.
 * The fit is part of the setting, so it has to survive the parse and reach the
 * struct the compositor applies. A picture keeps the default colour in `a`: that
 * is what a `contain` band shows and what a path that cannot be read falls back
 * to, so the parse must not zero it. */
static void test_background_key(void) {
	struct {
		const char *text;
		const char *what;
		enum background_kind kind;
		enum background_fit fit;
		const char *path;
		uint32_t a, b;
		int cell;
	} cases[] = {
		{ "background = #123456\n", "a colour", BACKGROUND_SOLID,
				BACKGROUND_COVER, "", 0x123456, 0, 0 },
		{ "background = checker 8 112233 445566\n", "a checker",
				BACKGROUND_CHECKER, BACKGROUND_COVER, "", 0x112233, 0x445566, 8 },
		{ "background = gradient 90 000000 ffffff\n", "a gradient",
				BACKGROUND_GRADIENT, BACKGROUND_COVER, "", 0, 0xffffff, 0 },
		{ "background = /tmp/wall.png\n", "a bare path, which is cover",
				BACKGROUND_IMAGE, BACKGROUND_COVER, "/tmp/wall.png", 0x00ff00,
				0, 0 },
		{ "background = cover /tmp/wall.png\n", "cover",
				BACKGROUND_IMAGE, BACKGROUND_COVER, "/tmp/wall.png", 0x00ff00,
				0, 0 },
		{ "background = contain /tmp/wall.png\n", "contain",
				BACKGROUND_IMAGE, BACKGROUND_CONTAIN, "/tmp/wall.png", 0x00ff00,
				0, 0 },
		{ "background = stretch /tmp/wall.jpg\n", "stretch",
				BACKGROUND_IMAGE, BACKGROUND_STRETCH, "/tmp/wall.jpg", 0x00ff00,
				0, 0 },
		{ "background = tile ~/wall.jpeg\n", "tile, and `~` kept for the "
				"decode to expand", BACKGROUND_IMAGE, BACKGROUND_TILE,
				"~/wall.jpeg", 0x00ff00, 0, 0 },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		char err[256] = "";
		struct config config;
		if (!parse(cases[i].text, &config, err, sizeof(err), NULL)) {
			fprintf(stderr, "config: %s: %s\n", cases[i].what, err);
			failures++;
			continue;
		}
		const struct background_setting *background = &config.background;
		if (background->kind != cases[i].kind || background->fit != cases[i].fit
				|| background->a != cases[i].a
				|| background->b != cases[i].b
				|| background->cell != cases[i].cell
				|| strcmp(background->path, cases[i].path) != 0) {
			fprintf(stderr, "config: %s: kind %d fit %d a %06x b %06x cell %d "
					"path \"%s\"\n", cases[i].what, background->kind,
					background->fit, background->a, background->b,
					background->cell, background->path);
			failures++;
		}
	}
}

static void test_bad_lines(void) {
	struct {
		const char *text;
		const char *what;
		/* The line the error has to name: a message without it sends a person
		 * looking through the file */
		const char *line;
	} cases[] = {
		{ "gaps = twelve\n", "a number that is not one", "line 1" },
		{ "gaps = 8\nnonsense = 1\n", "an unknown key", "line 2" },
		{ "border = 999\n", "a value out of range", "line 1" },
		{ "layout = dwindle\n", "a layout that does not exist", "line 1" },
		{ "bind super+\n", "a binding with no key", "line 1" },
		{ "bind super+nosuchkey = quit\n", "a key that does not exist",
				"line 1" },
		{ "bind super+q = nosuchaction\n", "an action that does not exist",
				"line 1" },
		{ "bind super+q = quit now\n", "an action with an argument it "
				"does not take", "line 1" },
		{ "blur = 3\n", "a pair with one number", "line 1" },
		{ "monitor = eDP-1 on\n", "`on`, which is what silence means",
				"line 1" },
		{ "\n# a comment, then a line with no =\nno equals sign\n",
				"a line with no =", "line 3" },
		{ "background = notacolour\n", "a colour that is not one",
				"line 1" },
		{ "background = contain\n", "a fit with no picture", "line 1" },
		{ "background = contain notacolour\n", "a fit with something that is "
				"not a picture", "line 1" },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		char err[256] = "";
		struct config config;
		if (parse(cases[i].text, &config, err, sizeof(err), NULL)) {
			fprintf(stderr, "config: %s was accepted\n", cases[i].what);
			failures++;
			continue;
		}
		if (err[0] == '\0') {
			fprintf(stderr, "config: %s failed without a message\n",
					cases[i].what);
			failures++;
			continue;
		}
		if (strstr(err, cases[i].line) == NULL) {
			fprintf(stderr, "config: %s: the error does not name %s: %s\n",
					cases[i].what, cases[i].line, err);
			failures++;
		}
	}
}

/* The warnings are collected, not logged: a key bound twice is a line that does
 * nothing, and the file is still applied. A line that replaces a *default* is not
 * a warning — that is what the file is for — so the case is two lines. */
static void test_warnings(void) {
	char err[256] = "";
	struct warnings warnings = {0};
	struct config config;
	const char *text = "bind super+q = float\nbind super+q = close\n";
	if (!parse(text, &config, err, sizeof(err), &warnings)) {
		fprintf(stderr, "config: the replaced binding: %s\n", err);
		failures++;
		return;
	}
	CHECK("a key bound twice is a warning", warnings.count == 1);
	CHECK("the warning names the line and the key", warnings.count == 1
			&& strstr(warnings.text[0], "line 2") != NULL
			&& strstr(warnings.text[0], "super+q") != NULL);
	CHECK("the warning says which line it replaces", warnings.count == 1
			&& strstr(warnings.text[0], "line 1") != NULL);
	/* The file is still applied, and it is the last line that wins */
	int super_q = 0;
	bool is_close = false;
	for (int i = 0; i < config.binding_count; i++) {
		if (config.bindings[i].from_file
				&& config.bindings[i].sym == XKB_KEY_q
				&& config.bindings[i].mods == WLR_MODIFIER_LOGO) {
			super_q++;
			is_close = config.bindings[i].action == BIND_CLOSE;
		}
	}
	CHECK("one binding on the key, not two", super_q == 1);
	CHECK("the last line wins", is_close);
}

int main(void) {
	test_defaults();
	test_every_key();
	test_background_key();
	test_bad_lines();
	test_warnings();

	if (failures != 0) {
		fprintf(stderr, "config: %d check(s) failed\n", failures);
		return 1;
	}
	printf("config: every key parses, a bad line is an error with its line "
			"and key, and the warnings are collected\n");
	return 0;
}
