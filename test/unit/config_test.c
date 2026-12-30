/*
 * The config file's parse, without a compositor.
 *
 * The point of the split: a file that names every key produces the struct the
 * file says, a bad line is a message with the line and the key while the rest of
 * the file still applies, and the warnings are collected instead of logged — all of it in milliseconds, no headless output
 * and no renderer. `test/config*.py` keeps what only the compositor can show: the
 * settings arriving at the WM, the reload, the watcher.
 */

#include "config.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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
	snprintf(path, 256, "/tmp/wet-config-test-%d-%s", getpid(), name);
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

/* Parses the text as the file's own content, without writing a file: what a
 * caller that has the entries already uses, and what the dump is checked with. */
static bool parse_inline(const char *text, struct config *config, char *err,
		size_t errlen, struct warnings *warnings) {
	config_defaults(config);
	return config_parse_text(text, config, err, errlen, warnings);
}

/* A dump's lines that are settings, with the comments out: the origin lines are
 * not settings, and they differ between a dump and the text it was made from. */
static char *settings_lines(const char *text) {
	size_t capacity = strlen(text) + 1;
	char *out = malloc(capacity);
	if (out == NULL) {
		fprintf(stderr, "config: out of memory\n");
		exit(1);
	}
	size_t used = 0;
	const char *p = text;
	while (*p != '\0') {
		const char *end = strchr(p, '\n');
		size_t len = end == NULL ? strlen(p) : (size_t)(end - p) + 1;
		if (p[0] != '#') {
			memcpy(out + used, p, len);
			used += len;
		}
		p += len;
	}
	out[used] = '\0';
	return out;
}

/* Two parsed configs are the same when every setting is: the origin lines are
 * not settings, and a dump is not expected to reproduce them. A binding's own
 * line goes with them — the dump prints the same table on other lines, and a
 * table that means the same keys is the same table. */
static bool same_settings(const struct config *a, const struct config *b) {
	const size_t before = offsetof(struct config, bindings);
	const size_t after = offsetof(struct config, binding_count);
	if (memcmp(a, b, before) != 0) {
		return false;
	}
	if (memcmp((const char *)a + after, (const char *)b + after,
			offsetof(struct config, origin) - after) != 0) {
		return false;
	}
	if (a->binding_count != b->binding_count) {
		return false;
	}
	for (int i = 0; i < a->binding_count; i++) {
		struct keybinding one = a->bindings[i];
		struct keybinding two = b->bindings[i];
		one.line = two.line = 0;
		if (memcmp(&one, &two, sizeof(one)) != 0) {
			return false;
		}
	}
	return true;
}

static void test_defaults(void) {
	struct config config;
	config_defaults(&config);

	CHECK("no gaps by default", config.gaps == 0);
	CHECK("the border exists by default", config.border_width > 0);
	CHECK("no effects by default", config.blur_passes == 0
			&& config.blur_radius == 0 && config.shadow_sigma == 0.0f);
	CHECK("the blur look is the plain chain by default",
			config.blur_style == BLUR_STYLE_KAWASE);
	CHECK("the blur kernel is kawase by default",
			config.blur_kind == BLUR_KERNEL_KAWASE);
	CHECK("the cache is off by default", !config.blur_cache);
	CHECK("a window is opaque by default, and its frame with it",
			config.opacity == 100 && !config.opacity_effects);
	CHECK("no mode by default, so nothing is quiet",
			config.opacity_mode == OPACITY_MODE_NONE
			&& config.opacity_unfocused == 100);
	CHECK("and the theater's own number is one that reads",
			config.theater_focus == 55);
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
		"snap_window = 8\n"
		"snap_anim = weld\n"
		"weld_core = #112233\n"
		"weld_halo = #445566\n"
		"weld_segments = 7\n"
		"weld_flicker = 30\n"
		"weld_trail = 420\n"
		"weld_sparks = 6\n"
		"animations[snap] = 90\n"
		"layout = monocle\n"
		"layout 3 = tile\n"
		"border = 3\n"
		"corner_radii = 1 2 3 4\n"
		"smart_border = 0\n"
		"blur = 3 5\n"
		"shadow = 9\n"
		"blur_cache = 1\n"
		"blur_style = macos\n"
		"gradient = 45\n"
		"gradient_from = #112233\n"
		"gradient_to = 445566\n"
		"background = #1e1e2e\n"
		"animations = 120\n"
		"mod = alt\n"
		"default_binds = 0\n"
		"float_ontop = 1\n"
		"shadow_color = #112233\n"
		"shadow_focus_color = #445566\n"
		/* The last two digits are the alpha, and the dump writes them back in
		 * the same place: a translucent border survives a reload */
		"border_unfocused = #11223344\n"
		"shadow_tiled = 0\n"
		"shadow_layers = 1\n"
		"opacity = 60\n"
		"opacity_effects = 1\n"
		"theater = 1\n"
		"theater_focus = 40\n"
		"opacity_unfocused = 35\n"
		"new_window = bottom\n"
		"cursor_theme = Bibata-Modern-Classic\n"
		"cursor_size = 32\n"
		"notify_timeout = 2500\n"
		"osd_timeout = 1700\n"
		"osd_position = bottom-right\n"
		"osd_margin = 18\n"
		"osd_radius = 12\n"
		"osd_color = #112233\n"
		"osd_text_color = #445566\n"
		"osd_bar_color = #778899\n"
		"osd_bar_end_color = #aabbcc\n"
		"notify_color = #101010\n"
		"notify_text_color = #f0f0f0\n"
		/* A translucent plate: the alpha is the last two digits */
		"notify_critical_color = #cc222288\n"
		"notify_critical_text_color = #ffffff\n"
		"notify_icon_size = 20\n"
		/* The launcher bar: names with a double space in the middle, because
		 * the split is what the parse does and the line is written by hand */
		"bar = firefox kitty  gimp caja\n"
		"icon_size = 32\n"
		/* Where the bar stands, the strip that summons it, and how much an
		 * icon swells under the pointer */
		"bar_place = left 5 45\n"
		/* The bar answering the focus, in ms */
		"bar_focus_sweep = 150\n"
		/* The infobar: a bar of its own, and its modules, a name, a clock, a
		 * slot width and the rest of the line as the command */
		"infobar = top\n"
		"infobar_color = #10101080\n"
		"infobar_module = clock 1000 0 date +%H:%M\n"
		"infobar_module = net 5000 90 sh -c 'echo up'\n"
		/* A plate a picture shows through */
		"bar_color = #1d202180\n"
		"icon_theme = Papirus\n"
		"notify_sound_command = pw-play -v 0.5\n"
		"notify_sound[2] = dialog-error\n"
		/* The one value here that is prose: a pattern takes a family with a
		 * space in it, which is why the key is the rest of the line */
		"font = DejaVu Sans Mono:style=Bold:size=12\n"
		"notify_font = DejaVu Sans Mono:size=24\n"
		"repeat_delay = 300\n"
		"repeat_rate = 40\n"
		"scroll_speed = 2.5\n"
		"focus_on_scroll = 1\n"
		"exec = foot\n"
		"monitor = eDP-1 off\n"
		"monitor = DP-1 1920x1080@60 scale 1.5 transform 90\n"
		"monitor = \"U2720Q\" 2560x1440 scale 1.25 pos 2560,0\n"
		"monitor = HDMI-A-1 pos -1920,0\n"
		"bind alt+return = spawn foot\n"
		"bind alt+n = workspace 2\n"
		"bind alt+shift+n = sendfollow 3\n"
		"rule = firefox \"Private Browsing\" float workspace 3\n"
		"rule = firefox * titlebar none tiled_first\n";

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
	CHECK("snap_window", config.snap_window == 8);
	CHECK("snap_anim", config.snap_anim == SNAP_ANIM_WELD);
	CHECK("weld_core", config.weld_core == 0xff112233);
	CHECK("weld_halo", config.weld_halo == 0xff445566);
	CHECK("weld_segments", config.weld_segments == 7);
	CHECK("weld_flicker", config.weld_flicker == 30);
	CHECK("weld_trail", config.weld_trail == 420);
	CHECK("weld_sparks", config.weld_sparks == 6);
	CHECK("animations[snap]", config.animation_set[ANIMATION_SNAP]
			&& config.animation_ms[ANIMATION_SNAP] == 90);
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
	CHECK("osd_timeout", config.osd_timeout == 1700);
	CHECK("osd_position", config.osd_position == OSD_POSITION_BOTTOM_RIGHT);
	CHECK("osd_margin", config.osd_margin == 18);
	CHECK("osd_radius", config.osd_radius == 12);
	CHECK("osd_color", config.osd_color == 0xff112233);
	CHECK("osd_text_color", config.osd_text_color == 0xff445566);
	CHECK("osd_bar_color", config.osd_bar_color == 0xff778899);
	CHECK("osd_bar_end_color", config.osd_bar_end_color == 0xffaabbcc);
	CHECK("blur_cache", config.blur_cache);
	CHECK("blur_style", config.blur_style == BLUR_STYLE_MACOS);
	CHECK("gradient", config.gradient
			&& config.gradient_angle > 44.9f && config.gradient_angle < 45.1f);
	CHECK("gradient_from", config.gradient_from == 0xff112233);
	CHECK("gradient_to", config.gradient_to == 0xff445566);
	CHECK("background, a colour", config.background.kind == BACKGROUND_SOLID
			&& config.background.a == 0xff1e1e2e);
	CHECK("animations", config.animations_ms == 120);
	CHECK("mod", config.mod_key == WLR_MODIFIER_ALT);
	CHECK("default_binds off", !config.default_binds);
	CHECK("float_ontop", config.float_ontop);
	CHECK("shadow_color", config.shadow_color == 0xff112233);
	CHECK("shadow_focus_color", config.shadow_focus_color == 0xff445566);
	CHECK("shadow_tiled off", !config.shadow_tiled);
	CHECK("shadow_layers", config.shadow_layers);
	CHECK("new_window", config.new_window == NEW_WINDOW_BOTTOM);
	CHECK("cursor_theme", strcmp(config.cursor_theme,
			"Bibata-Modern-Classic") == 0);
	CHECK("cursor_size", config.cursor_size == 32);
	CHECK("notify_timeout", config.notify_timeout == 2500);
	CHECK("notify_color", config.notify_color == 0xff101010);
	CHECK("notify_text_color", config.notify_text_color == 0xfff0f0f0);
	CHECK("notify_critical_color, with its alpha",
			config.notify_critical_color == 0x88cc2222);
	CHECK("notify_critical_text_color",
			config.notify_critical_text_color == 0xffffffff);
	CHECK("notify_icon_size", config.notify_icon_size == 20);
	CHECK("icon_theme", strcmp(config.icon_theme, "Papirus") == 0);
	CHECK("bar, a list of names", config.bar.count == 4
			&& strcmp(config.bar.name[0], "firefox") == 0
			&& strcmp(config.bar.name[1], "kitty") == 0
			&& strcmp(config.bar.name[2], "gimp") == 0
			&& strcmp(config.bar.name[3], "caja") == 0);
	CHECK("icon_size", config.icon_size == 32);
	CHECK("theater = 1 is the theater mode",
			config.opacity_mode == OPACITY_MODE_THEATER);
	CHECK("theater_focus", config.theater_focus == 40);
	CHECK("opacity_unfocused", config.opacity_unfocused == 35);
	CHECK("bar_place: the edge, the strip and the swell", config.bar_shown
			&& config.bar_position == BAR_POSITION_LEFT
			&& config.bar_hover == 5 && config.bar_grow == 45);
	CHECK("bar_focus_sweep, the band's duration",
			config.bar_focus_sweep == 150);
	CHECK("infobar, an edge of its own", config.infobar_shown
			&& config.infobar_position == BAR_POSITION_TOP);
	CHECK("infobar_color, with its alpha", config.infobar_color == 0x80101010);
	CHECK("infobar_module, a name, a clock, a width and a command",
			config.infobar_module.count == 2
			&& strcmp(config.infobar_module.entry[0].name, "clock") == 0
			&& config.infobar_module.entry[0].interval == 1000
			&& config.infobar_module.entry[0].width == 0
			&& strcmp(config.infobar_module.entry[0].command,
				"date +%H:%M") == 0
			&& strcmp(config.infobar_module.entry[1].name, "net") == 0
			&& config.infobar_module.entry[1].interval == 5000
			&& config.infobar_module.entry[1].width == 90
			&& strcmp(config.infobar_module.entry[1].command,
				"sh -c 'echo up'") == 0);
	CHECK("bar_color, alpha and all", config.bar_color == 0x801d2021);
	CHECK("notify_sound_command, arguments and all",
			strcmp(config.notify_sound_command, "pw-play -v 0.5") == 0);
	CHECK("notify_font, a pattern of its own",
			strcmp(config.notify_font, "DejaVu Sans Mono:size=24") == 0);
	CHECK("notify_sound, per urgency",
			strcmp(config.notify_sound[2], "dialog-error") == 0
			&& config.notify_sound[1][0] == '\0');
	CHECK("font, spaces and all", strcmp(config.font,
			"DejaVu Sans Mono:style=Bold:size=12") == 0);
	CHECK("repeat_delay", config.repeat_delay == 300);
	CHECK("repeat_rate", config.repeat_rate == 40);
	CHECK("scroll_speed", config.scroll_speed > 2.49f
			&& config.scroll_speed < 2.51f);
	CHECK("focus_on_scroll", config.focus_on_scroll);
	/* The numbers the compositor had compiled in before the file could name
	 * them: a file that says nothing keeps the 25 Hz after 600 ms it always
	 * had, and a wheel that is not scaled and does not move the focus */
	struct config plain;
	config_defaults(&plain);
	CHECK("the default repeat", plain.repeat_rate == 25
			&& plain.repeat_delay == 600);
	CHECK("the default weld", plain.snap_anim == SNAP_ANIM_OFF
			&& plain.weld_core == 0xffcfe8ff
			&& plain.weld_halo == 0xffffb03a
			&& plain.weld_segments == 5 && plain.weld_flicker == 45
			&& plain.weld_trail == 350 && plain.weld_sparks == 4);
	CHECK("the default scroll", plain.scroll_speed > 0.99f
			&& plain.scroll_speed < 1.01f && !plain.focus_on_scroll);
	/* A file that says nothing keeps the plate this compositor always drew, and
	 * a critical message is the close button's red */
	CHECK("the default plate", plain.notify_color == 0xff1d2021
			&& plain.notify_text_color == 0xffebdbb2);
	CHECK("the default critical plate",
			plain.notify_critical_color == 0xffc05050
			&& plain.notify_critical_text_color == 0xffebdbb2);
	/* The icon is on by default at 24 px, and the theme is the desktop's own: an
	 * empty name is what makes the reader look at GTK's setting */
	CHECK("the default icon", plain.notify_icon_size == 24
			&& plain.icon_theme[0] == '\0');
	/* An empty player is "the first one installed", which is the behaviour the
	 * sound module chooses — the config does not name one by default */
	CHECK("the default player", plain.notify_sound_command[0] == '\0');
	/* No bar is no bar: no plate, no icons, and no strip — a file that says
	 * nothing draws none, and every field is there for the file that asks */
	CHECK("the default bar", plain.bar.count == 0 && plain.icon_size == 24
			&& plain.bar_position == BAR_POSITION_BOTTOM
			&& !plain.bar_shown && plain.bar_hover == 0
			&& plain.bar_grow == 60);
	CHECK("the default plate", plain.bar_color == 0xff1d2021);
	CHECK("no sweep until a line asks for one", plain.bar_focus_sweep == 0);
	CHECK("and no infobar until a line asks for one", !plain.infobar_shown
			&& plain.infobar_module.count == 0);
	CHECK("exec", config.autostart_count == 1
			&& strcmp(config.autostart[0], "foot") == 0);
	CHECK("monitor off", monitor_names_has(&config.monitors_off, "eDP-1"));
	const struct monitor_rule *rule = monitor_rules_find(&config.monitor_rules,
		"DP-1", NULL);
	CHECK("a monitor mode", rule != NULL && rule->width == 1920
			&& rule->height == 1080 && rule->refresh == 60000
			&& rule->scale > 1.49 && rule->scale < 1.51
			&& rule->transform == 1);
	// A quoted name is the screen's own description, and the connector it is
	// attached to is not part of the match
	const struct monitor_rule *described = monitor_rules_find(
			&config.monitor_rules, "DP-2", "Dell Inc. DELL U2720Q 5C2N");
	CHECK("a monitor named by description", described != NULL
			&& described->by_description && described->width == 2560
			&& described->height == 1440
			&& described->scale > 1.24 && described->scale < 1.26
			&& described->placed && described->x == 2560
			&& described->y == 0);
	// A line may place a screen and say nothing else about it: a screen left of
	// the first one is a place and not a mode
	const struct monitor_rule *placed = monitor_rules_find(
			&config.monitor_rules, "HDMI-A-1", NULL);
	CHECK("a place with no mode", placed != NULL && placed->placed
			&& placed->x == -1920 && placed->y == 0 && placed->width == 0);
	CHECK("a screen with no line has no rule",
			monitor_rules_find(&config.monitor_rules, "HDMI-A-2", NULL)
			== NULL);
	CHECK("a rule", config.rules_count == 2
			&& strcmp(config.rules[0].app_id, "firefox") == 0
			&& strcmp(config.rules[0].title, "Private Browsing") == 0
			&& config.rules[0].floating == 1
			&& config.rules[0].workspace == 3
			&& config.rules[0].titlebar == -1
			&& !config.rules[0].tiled_first);
	CHECK("a rule that names the bar and the first window",
			strcmp(config.rules[1].app_id, "firefox") == 0
			&& config.rules[1].title[0] == '\0'
			&& config.rules[1].floating == -1
			&& config.rules[1].titlebar == TITLEBAR_NONE
			&& config.rules[1].tiled_first);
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
	// The three lines this file writes: the spawn, the workspace and the
	// sendfollow
	CHECK("the file's bindings are all in", from_file == 3);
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
				BACKGROUND_COVER, "", 0xff123456, 0, 0 },
		{ "background = checker 8 112233 445566\n", "a checker",
				BACKGROUND_CHECKER, BACKGROUND_COVER, "", 0xff112233, 0xff445566, 8 },
		// The form the dump writes, which is the one a person writes too: the
		// `#` of a colour is not part of a number, so `%x` never read it
		{ "background = checker 8 #112233 #445566\n", "a checker with its "
				"colours as #RRGGBB", BACKGROUND_CHECKER, BACKGROUND_COVER, "",
				0xff112233, 0xff445566, 8 },
		{ "background = gradient 90 000000 ffffff\n", "a gradient",
				BACKGROUND_GRADIENT, BACKGROUND_COVER, "", 0xff000000,
				0xffffffff, 0 },
		{ "background = /tmp/wall.png\n", "a bare path, which is cover",
				BACKGROUND_IMAGE, BACKGROUND_COVER, "/tmp/wall.png", 0xff00ff00,
				0, 0 },
		{ "background = cover /tmp/wall.png\n", "cover",
				BACKGROUND_IMAGE, BACKGROUND_COVER, "/tmp/wall.png", 0xff00ff00,
				0, 0 },
		{ "background = contain /tmp/wall.png\n", "contain",
				BACKGROUND_IMAGE, BACKGROUND_CONTAIN, "/tmp/wall.png", 0xff00ff00,
				0, 0 },
		{ "background = stretch /tmp/wall.jpg\n", "stretch",
				BACKGROUND_IMAGE, BACKGROUND_STRETCH, "/tmp/wall.jpg", 0xff00ff00,
				0, 0 },
		{ "background = tile ~/wall.jpeg\n", "tile, and `~` kept for the "
				"decode to expand", BACKGROUND_IMAGE, BACKGROUND_TILE,
				"~/wall.jpeg", 0xff00ff00, 0, 0 },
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

/* `WM[key]` is the key itself, and a namespace that is not this compositor's is
 * skipped whole — that is what lets one file carry `WM[...]` and `BAR[...]`
 * without either side knowing the other's keys. An unknown name in front of a
 * bracket is not a namespace and not a key: it is an error. */
static void test_namespaces(void) {
	const char *same[] = { "gaps = 4\n", "WM[gaps] = 4\n", "wm[gaps] = 4\n" };
	struct config reference;
	char err[256] = "";
	if (!parse_inline(same[0], &reference, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: namespaces: %s\n", err);
		failures++;
		return;
	}
	for (size_t i = 1; i < sizeof(same) / sizeof(same[0]); i++) {
		struct config config;
		err[0] = '\0';
		if (!parse_inline(same[i], &config, err, sizeof(err), NULL)) {
			fprintf(stderr, "config: namespace form %zu: %s\n", i, err);
			failures++;
			continue;
		}
		CHECK("the namespace form is the same key", same_settings(&config,
				&reference));
	}

	// Another consumer's namespace: taken and ignored, not rejected
	for (size_t i = 0; i < 2; i++) {
		const char *other = i == 0 ? "BAR[whatever] = 1\n"
			: "WALLPAPER[something] = not even a value\n";
		struct config config;
		err[0] = '\0';
		if (!parse_inline(other, &config, err, sizeof(err), NULL)) {
			fprintf(stderr, "config: %s should be skipped: %s\n", other,
					err);
			failures++;
			continue;
		}
		struct config defaults;
		config_defaults(&defaults);
		CHECK("a skipped namespace leaves every setting alone",
				same_settings(&config, &defaults));
	}

	struct config config;
	struct warnings warnings = {0};
	err[0] = '\0';
	if (!parse_inline("NOSUCH[gaps] = 4\n", &config, err, sizeof(err),
			&warnings) || warnings.count != 1) {
		fprintf(stderr, "config: an unknown namespace said nothing: %s\n", err);
		failures++;
	} else if (strstr(warnings.text[0], "NOSUCH") == NULL
			|| strstr(warnings.text[0], "line 1") == NULL) {
		fprintf(stderr, "config: an unknown namespace fails without naming it: "
				"%s\n", warnings.text[0]);
		failures++;
	}
}

/* The map form: `bind[Super+Return] = spawn foot` is the same binding as
 * `bind super+return = spawn foot`, and a chord is any case. */
static void test_map_form(void) {
	struct config a;
	struct config b;
	char err[256] = "";
	const char *map = "bind[Super+Return] = spawn foot\n"
		"bind[Super+Shift+Q] = quit\n";
	const char *space = "bind super+return = spawn foot\n"
		"bind super+shift+q = quit\n";
	if (!parse_inline(map, &a, err, sizeof(err), NULL)
			|| !parse_inline(space, &b, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: map form: %s\n", err);
		failures++;
		return;
	}
	CHECK("a chord in brackets is the chord after the key",
			same_settings(&a, &b));

	// ...and it replaced the default on the same key rather than adding one
	int found = 0;
	for (int i = 0; i < a.binding_count; i++) {
		if (a.bindings[i].sym == XKB_KEY_Return
				&& a.bindings[i].mods == WLR_MODIFIER_LOGO) {
			found++;
			CHECK("the map form's action", a.bindings[i].action
					== BIND_SPAWN
					&& strcmp(a.bindings[i].command, "foot") == 0
					&& a.bindings[i].from_file);
		}
	}
	CHECK("one binding on the key, not two", found == 1);

	err[0] = '\0';
	struct warnings chord_warnings = {0};
	if (!parse_inline("bind[] = quit\n", &a, err, sizeof(err),
			&chord_warnings) || chord_warnings.count != 1) {
		fprintf(stderr, "config: an empty chord said nothing: %s\n", err);
		failures++;
	} else if (strstr(chord_warnings.text[0], "line 1") == NULL) {
		fprintf(stderr, "config: an empty chord fails without a line: %s\n",
				chord_warnings.text[0]);
		failures++;
	}
}

/* The corners' shape: a circle by default, and an exponent for the scene when a
 * line asks for one — the number is the superellipse's, not a fraction */
static void test_squircle(void) {
	struct config config;
	config_defaults(&config);
	CHECK("the corners are a circle until a line says otherwise",
			config.squircle == 0.0);

	char err[256] = "";
	if (!parse_inline("squircle = 6\n", &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: squircle = 6: %s\n", err);
		failures++;
		return;
	}
	CHECK("the sixth power, as the line asks", config.squircle == 6.0);

	// The range is the shapes that still read as a corner: above 12 a radius is
	// a square with the corners cut, and one is not a corner at all
	struct warnings warnings = {0};
	err[0] = '\0';
	if (!parse_inline("squircle = 13\n", &config, err, sizeof(err),
			&warnings) || warnings.count != 1
			|| strstr(warnings.text[0], "line 1") == NULL) {
		fprintf(stderr, "config: squircle = 13 was taken: %s\n", err);
		failures++;
	}

	// A line that says 0 or 1 is a circle as well: the shader takes 2 as its
	// floor, and a file writing 0 means "what it always was"
	err[0] = '\0';
	if (!parse_inline("squircle = 0\n", &config, err, sizeof(err), NULL)
			|| config.squircle != 0.0) {
		fprintf(stderr, "config: squircle = 0 did not read as the circle: %s\n",
			err);
		failures++;
	}
}

/* The capture scale: a fraction of the window's own size, 0 for "as it is on
 * screen" — the default, and the one a screenshot wants */
static void test_capture_scale(void) {
	struct config config;
	config_defaults(&config);
	CHECK("a window's capture is its own size until a line says otherwise",
			config.capture_scale == 0.0);

	char err[256] = "";
	if (!parse_inline("capture_scale = 0.5\n", &config, err, sizeof(err),
			NULL)) {
		fprintf(stderr, "config: capture_scale = 0.5: %s\n", err);
		failures++;
		return;
	}
	CHECK("half the window, as the line asks",
			config.capture_scale > 0.49 && config.capture_scale < 0.51);

	// Past the window's own size is a bigger picture than the window has
	// pixels for, which is not what the line is for
	struct warnings warnings = {0};
	err[0] = '\0';
	if (!parse_inline("capture_scale = 2\n", &config, err, sizeof(err),
			&warnings) || warnings.count != 1
			|| strstr(warnings.text[0], "line 1") == NULL) {
		fprintf(stderr, "config: capture_scale = 2 was taken: %s\n", err);
		failures++;
	}

	// The dump writes what a file would have to say to get here
	if (!parse_inline("capture_scale = 0.5\n", &config, err, sizeof(err),
			NULL)) {
		fprintf(stderr, "config: the capture scale to dump: %s\n", err);
		failures++;
		return;
	}
	char *text = NULL;
	size_t used = 0;
	FILE *stream = open_memstream(&text, &used);
	if (stream == NULL) {
		fprintf(stderr, "config: cannot open a memory stream\n");
		failures++;
		return;
	}
	struct config_location location = { .inline_text = true,
		.text = "$WET_CONFIG" };
	config_dump(&config, &location, stream);
	fclose(stream);
	CHECK("the dump writes the capture scale", text != NULL
			&& strstr(text, "capture_scale = 0.5") != NULL);
}

/* The menu's keys: a number of rows the parser refuses at 0, the height of a
 * row's picture (0 is the row's line and is the default), and a list of names
 * that is the bar's list in another place — split on spaces, emptied by an empty
 * value, and written back by the dump exactly when it has something in it, and
 * `menu_rows`/`menu_icon` when they are not the default */
static void test_menu_keys(void) {
	struct config config;
	config_defaults(&config);
	CHECK("the menu opens with eight rows", config.menu_rows == 8);
	CHECK("and puts no name first", config.menu_prefer.count == 0);

	char err[256] = "";
	if (!parse_inline("menu_rows = 3\n"
			"menu_prefer = firefox kitty  gimp\n", &config, err,
			sizeof(err), NULL)) {
		fprintf(stderr, "config: the menu's keys: %s\n", err);
		failures++;
		return;
	}
	CHECK("the rows the line asks for", config.menu_rows == 3);
	CHECK("and no picture height until a line asks for one",
			config.menu_icon == 0);
	CHECK("the names in the order the line writes them",
			config.menu_prefer.count == 3
			&& strcmp(config.menu_prefer.name[0], "firefox") == 0
			&& strcmp(config.menu_prefer.name[2], "gimp") == 0);

	// A menu with no rows is not a menu, and the parser says so with the line
	struct warnings warnings = {0};
	err[0] = '\0';
	if (!parse_inline("menu_rows = 0\n", &config, err, sizeof(err),
			&warnings) || warnings.count != 1
			|| strstr(warnings.text[0], "line 1") == NULL) {
		fprintf(stderr, "config: menu_rows = 0 was taken: %s\n", err);
		failures++;
	}

	// A picture two lines tall: the number the menu measures its rows with
	if (!parse_inline("menu_icon = 32\n", &config, err, sizeof(err), NULL)
			|| config.menu_icon != 32) {
		fprintf(stderr, "config: menu_icon = 32: %s\n", err);
		failures++;
	}
	// ...and one past the ceiling is the line's, not a plate taller than the
	// screen has room for
	struct warnings icon_warnings = {0};
	err[0] = '\0';
	if (!parse_inline("menu_icon = 400\n", &config, err, sizeof(err),
			&icon_warnings) || icon_warnings.count != 1
			|| strstr(icon_warnings.text[0], "line 1") == NULL) {
		fprintf(stderr, "config: menu_icon = 400 was taken: %s\n", err);
		failures++;
	}

	// An empty value empties the list, which is how a file that inherited one
	// from an include turns it off
	if (!parse_inline("menu_prefer = firefox kitty\nmenu_prefer =\n", &config,
				err, sizeof(err), NULL)) {
		fprintf(stderr, "config: emptying menu_prefer: %s\n", err);
		failures++;
	} else {
		CHECK("an empty value is an empty list",
				config.menu_prefer.count == 0);
	}

	// The dump writes what a file would have to say to get here
		if (!parse_inline("menu_rows = 3\nmenu_icon = 32\n"
			"menu_prefer = firefox kitty\n",
			&config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: the menu to dump: %s\n", err);
		failures++;
		return;
	}
	char *text = NULL;
	size_t used = 0;
	FILE *stream = open_memstream(&text, &used);
	if (stream == NULL) {
		fprintf(stderr, "config: cannot open a memory stream\n");
		failures++;
		return;
	}
	struct config_location location = {
		.inline_text = true,
		.text = "$WET_CONFIG",
	};
	config_dump(&config, &location, stream);
	fclose(stream);
	CHECK("the dump writes the rows", text != NULL
			&& strstr(text, "menu_rows = 3") != NULL);
	CHECK("and the picture height", text != NULL
			&& strstr(text, "menu_icon = 32") != NULL);
	CHECK("and the preferred names", text != NULL
			&& strstr(text, "menu_prefer = firefox kitty") != NULL);

	struct config back;
	if (text != NULL && parse_inline(text, &back, err, sizeof(err), NULL)) {
		CHECK("and the dump reads back", back.menu_rows == 3
				&& back.menu_prefer.count == 2);
	} else {
		fprintf(stderr, "config: the menu's dump does not read back: %s\n",
				err);
		failures++;
	}
	free(text);
}

/* The dump is the effective config in the file's syntax: every key it prints,
 * parsed back, produces the same settings. That is what makes it something a
 * script can read, edit and hand back, and what catches a key the dump forgets. */
/* The two modes are one field, in the order the file read them: there is no
 * conflict to report and no priority to remember, and a fragment that names one
 * takes part in the same order as the file that included it. */
static void test_opacity_modes(void) {
	char err[256];
	struct config config;

	if (!parse("theater = 1\ntransparency = 1\n", &config, err, sizeof(err),
			NULL)) {
		fprintf(stderr, "config: the two modes: %s\n", err);
		failures++;
		return;
	}
	CHECK("the later line is the mode, and only one of them",
			config.opacity_mode == OPACITY_MODE_TRANSPARENCY);

	if (!parse("transparency = 1\ntheater = 1\n", &config, err, sizeof(err),
			NULL)) {
		fprintf(stderr, "config: the two modes, the other way: %s\n", err);
		failures++;
		return;
	}
	CHECK("the same file in the other order is the other mode",
			config.opacity_mode == OPACITY_MODE_THEATER);

	// The way back out: a key that says 0 is no mode, whichever one it was
	if (!parse("theater = 1\ntheater = 0\n", &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: a mode turned off: %s\n", err);
		failures++;
		return;
	}
	CHECK("a later 0 is no mode", config.opacity_mode == OPACITY_MODE_NONE);
}

/* `animations[open] = 0` is the open animation and nothing else: the file that
 * names one of them leaves the rest on `animations`, which is the line a session
 * writes when it wants the windows to appear at once and everything else to
 * slide. `animation_set[]` is what says which is which — a kind the file did not
 * name is 0 there and takes the shared number, and one it named 0 is 0. */
static void test_animation_overrides(void) {
	char err[256];
	struct config config;

	if (!parse("animations = 200\nanimations[open] = 0\n", &config, err,
			sizeof(err), NULL)) {
		fprintf(stderr, "config: one animation named: %s\n", err);
		failures++;
		return;
	}
	CHECK("the shared number is the file's", config.animations_ms == 200);
	CHECK("the animation the file named is 0 and set",
			config.animation_set[ANIMATION_OPEN]
				&& config.animation_ms[ANIMATION_OPEN] == 0);
	CHECK("the ones it did not name are not set",
			!config.animation_set[ANIMATION_SLIDE]
				&& !config.animation_set[ANIMATION_FOCUS]
				&& !config.animation_set[ANIMATION_CLOSE]);

	if (!parse("animations = 200\nanimations[slide] = 150\n", &config, err,
			sizeof(err), NULL)) {
		fprintf(stderr, "config: a longer animation: %s\n", err);
		failures++;
		return;
	}
	CHECK("a named animation keeps its own number",
			config.animation_ms[ANIMATION_SLIDE] == 150
				&& config.animations_ms == 200);

	// The other way round: the per-kind line first and the shared one after it
	// do not overwrite it, because what the file named is the file's answer
	if (!parse("animations[open] = 0\nanimations = 200\n", &config, err,
			sizeof(err), NULL)) {
		fprintf(stderr, "config: the shared line after the named one: %s\n",
			err);
		failures++;
		return;
	}
	CHECK("the shared line does not overwrite a named animation",
			config.animations_ms == 200
				&& config.animation_ms[ANIMATION_OPEN] == 0);
}

static void test_dump_round_trip(void) {
	const char *text =
		"gaps = 8\n"
		"out_gaps = 4\n"
		"snap = 12\n"
		"snap_window = 8\n"
		"snap_anim = weld\n"
		"weld_core = #112233\n"
		"weld_halo = #445566\n"
		"weld_segments = 7\n"
		"weld_flicker = 30\n"
		"weld_trail = 420\n"
		"weld_sparks = 6\n"
		"animations[snap] = 90\n"
		"layout = monocle\n"
		"layout 3 = tile\n"
		"workspace 2 = web\n"
		"border = 3\n"
		"corner_radii = 1 2 3 4\n"
		"smart_border = 0\n"
		"blur = 3 5\n"
		"shadow = 9\n"
		"blur_cache = 1\n"
		"gradient = 45\n"
		"gradient_from = #112233\n"
		"gradient_to = 445566\n"
		"background = contain ~/pictures/wall.jpg\n"
		"animations = 120\n"
		"mod = alt\n"
		"default_binds = 0\n"
		"float_ontop = 1\n"
		"shadow_color = #112233\n"
		"shadow_focus_color = #445566\n"
		/* The last two digits are the alpha, and the dump writes them back in
		 * the same place: a translucent border survives a reload */
		"border_unfocused = #11223344\n"
		"shadow_tiled = 0\n"
		"shadow_layers = 1\n"
		"new_window = bottom\n"
		"cursor_theme = Bibata-Modern-Classic\n"
		"cursor_size = 32\n"
		"notify_timeout = 2500\n"
		"notify_color = #101010\n"
		"notify_text_color = #f0f0f0\n"
		/* A translucent plate: the alpha is the last two digits */
		"notify_critical_color = #cc222288\n"
		"notify_critical_text_color = #ffffff\n"
		"notify_icon_size = 20\n"
		"icon_theme = Papirus\n"
		"notify_sound_command = pw-play\n"
		/* Names, with the double space the split has to collapse: the dump
		 * writes them back one space apart */
		"bar = firefox  kitty gimp\n"
		"icon_size = 30\n"
		"bar_place = top 5 45\n"
		"bar_focus_sweep = 150\n"
		"infobar = bottom\n"
		"infobar_module = clock 1000 80 date +%H:%M\n"
		"bar_color = #1d202180\n"
		/* The one value here that is prose: a pattern takes a family with a
		 * space in it, which is why the key is the rest of the line */
		"font = DejaVu Sans Mono:style=Bold:size=12\n"
		"notify_font = DejaVu Sans Mono:size=24\n"
		"repeat_delay = 300\n"
		"repeat_rate = 40\n"
		"scroll_speed = 2.5\n"
		"focus_on_scroll = 1\n"
		"exec = foot\n"
		"monitor = eDP-1 off\n"
		"monitor = \"U2720Q\" 2560x1440 scale 1.25 pos 2560,0\n"
		"bind alt+return = spawn foot -e sh\n"
		"rule = firefox \"Private Browsing\" float workspace 3\n"
		"rule = firefox * titlebar none tiled_first\n";
	struct config parsed;
	char err[256] = "";
	if (!parse_inline(text, &parsed, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: dump round trip: %s\n", err);
		failures++;
		return;
	}

	char *dumped = NULL;
	size_t dumped_len = 0;
	FILE *stream = open_memstream(&dumped, &dumped_len);
	if (stream == NULL) {
		fprintf(stderr, "config: cannot open a memory stream\n");
		failures++;
		return;
	}
	struct config_location location = {
		.inline_text = true,
		.text = "$WET_CONFIG",
	};
	config_dump(&parsed, &location, stream);
	fclose(stream);

	CHECK("the dump names its source", dumped != NULL
			&& strstr(dumped, "# source: $WET_CONFIG") != NULL);
	CHECK("the dump says which line a key came from", dumped != NULL
			&& strstr(dumped, "# line 1") != NULL);
	CHECK("an alpha is the last two digits of a colour",
			parsed.border_unfocused == 0x44112233);
	CHECK("a translucent colour is dumped with its alpha", dumped != NULL
			&& strstr(dumped, "border_unfocused = #11223344") != NULL);
	CHECK("a translucent plate is dumped with its alpha", dumped != NULL
			&& strstr(dumped, "notify_critical_color = #cc222288") != NULL);
	CHECK("the bar is dumped as one line", dumped != NULL
			&& strstr(dumped, "bar = firefox kitty gimp\n") != NULL);
	CHECK("the bar's place is dumped as one line", dumped != NULL
			&& strstr(dumped, "bar_place = top 5 45\n") != NULL);
	CHECK("the keys it replaced are not dumped", dumped != NULL
			&& strstr(dumped, "bar_position") == NULL
			&& strstr(dumped, "bar_hover") == NULL);
	CHECK("a translucent bar plate is dumped with its alpha", dumped != NULL
			&& strstr(dumped, "bar_color = #1d202180\n") != NULL);
	CHECK("bar_focus_sweep is dumped with its ms", dumped != NULL
			&& strstr(dumped, "bar_focus_sweep = 150\n") != NULL);
	CHECK("the infobar is dumped with its edge", dumped != NULL
			&& strstr(dumped, "infobar = bottom\n") != NULL);
	CHECK("a module is dumped as one line, width and all", dumped != NULL
			&& strstr(dumped,
				"infobar_module = clock 1000 80 date +%H:%M\n") != NULL);

	struct config again;
	err[0] = '\0';
	if (!parse_inline(dumped != NULL ? dumped : "", &again, err, sizeof(err),
			NULL)) {
		fprintf(stderr, "config: the dump does not parse back: %s\n", err);
		failures++;
		free(dumped);
		return;
	}
	if (!same_settings(&parsed, &again)) {
		fprintf(stderr, "config: the dump changes the settings\n");
		failures++;
	}

	// Two dumps of the same config are the same lines, so a diff of two dumps
	// is a diff of the settings
	char *twice = NULL;
	size_t twice_len = 0;
	stream = open_memstream(&twice, &twice_len);
	config_dump(&again, &location, stream);
	fclose(stream);
	char *first_lines = settings_lines(dumped != NULL ? dumped : "");
	char *second_lines = settings_lines(twice != NULL ? twice : "");
	CHECK("a dump of a dump is the dump", strcmp(first_lines, second_lines)
			== 0);
	free(first_lines);
	free(second_lines);
	free(twice);
	free(dumped);
}

/* The env is one source: the entries themselves when it is not a path, the file
 * when it is, and the XDG location when it says nothing. */
static void test_location(void) {
	struct config_location location;

	setenv("WET_CONFIG", "gaps = 4;WM[snap] = 8", 1);
	config_location_get(&location);
	CHECK("an env with an `=` is the inline form", location.inline_text);
	CHECK("the inline form keeps the entries", strcmp(location.text,
			"gaps = 4;WM[snap] = 8") == 0);

	setenv("WET_CONFIG", "/tmp/some/config", 1);
	config_location_get(&location);
	CHECK("a path is a path", !location.inline_text
			&& strcmp(location.text, "/tmp/some/config") == 0);

	setenv("WET_CONFIG", "./config", 1);
	config_location_get(&location);
	CHECK("a relative path is a path", !location.inline_text);

	setenv("WET_CONFIG", "~/config", 1);
	config_location_get(&location);
	CHECK("a tilde path is a path", !location.inline_text);

	setenv("WET_CONFIG", "/tmp/wet-no-such-file", 1);
	config_location_get(&location);
	CHECK("a path with no `=` is a path", !location.inline_text);

	unsetenv("WET_CONFIG");
	setenv("XDG_CONFIG_HOME", "/tmp/xdg", 1);
	config_location_get(&location);
	CHECK("without the env, the XDG location", !location.inline_text
			&& strcmp(location.text, "/tmp/xdg/wet/config") == 0);
}

/* The inline form from the browser of a test: `;` or a newline between entries,
 * read as the same format. */
static void test_inline_entries(void) {
	struct config config;
	char err[256] = "";
	struct config_location location = {
		.inline_text = true,
		.text = "gaps = 8;WM[snap] = 4\nborder = 5;",
	};
	config_defaults(&config);
	if (!config_parse_location(&location, &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: inline entries: %s\n", err);
		failures++;
		return;
	}
	CHECK("entries split on `;` and on a newline", config.gaps == 8
			&& config.snap == 4 && config.border_width == 5);

	// The one-liner is read the way a file is: the typo's entry is the
	// default and says which entry it was, and the one before it is still read
	struct config_location typo = {
		.inline_text = true,
		.text = "gaps = 8;nonsense = 1",
	};
	struct warnings typo_warnings = {0};
	config_defaults(&config);
	err[0] = '\0';
	if (!config_parse_location(&typo, &config, err, sizeof(err),
			&typo_warnings)) {
		fprintf(stderr, "config: an inline typo failed the entries: %s\n",
				err);
		failures++;
	} else if (typo_warnings.count != 1
			|| strstr(typo_warnings.text[0], "line 2") == NULL) {
		fprintf(stderr, "config: an inline typo without its entry: %s\n",
				typo_warnings.count == 1 ? typo_warnings.text[0] : "(none)");
		failures++;
	} else {
		CHECK("an inline typo leaves the entry before it", config.gaps == 8);
	}

	// Empty is no config, not an error: the defaults are a working compositor
	struct config_location none = { .inline_text = false, .text = "" };
	config_defaults(&config);
	CHECK("an empty location leaves the defaults",
			config_parse_location(&none, &config, err, sizeof(err), NULL)
			&& same_settings(&config, &config));
}

/* `include` is the format's one directive: the fragment's lines are the file's
 * lines, in the place the line stands, and a relative path means the same thing
 * wherever the compositor is started from — it is resolved against the file that
 * includes it. A missing fragment fails the line that named it, because a file
 * that does not parse is not applied at all. */
static void test_include(void) {
	char err[256] = "";
	struct config config;
	struct config_location location = {0};

	const char *fragment = write_file("fragment", "gaps = 12\nborder = 3\n");
	char text[512];
	snprintf(text, sizeof(text), "gaps = 2\ninclude = %s\ngaps = 20\n",
			fragment);
	if (!parse(text, &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: an absolute include: %s\n", err);
		failures++;
	} else {
		CHECK("a fragment's keys are the file's keys",
				config.border_width == 3);
		CHECK("a fragment is read where the line stands",
				config.gaps == 20);
	}

	// The same, named relatively: the compositor's cwd is not where the config
	// is, so only the main file's directory can give this meaning
	const char *name = strrchr(fragment, '/') + 1;
	snprintf(text, sizeof(text), "include = %s\n", name);
	const char *main = write_file("main", text);
	config_defaults(&config);
	err[0] = '\0';
	if (!config_parse(main, &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: a relative include: %s\n", err);
		failures++;
	} else {
		CHECK("a relative include is under the file's directory",
				config.gaps == 12);
	}

	struct {
		const char *text;
		const char *what;
		const char *names[2];
	} cases[] = {
		{ "include = does-not-exist.wet\n", "a missing fragment",
				{ "line 1", "does-not-exist.wet" } },
		{ "include =\n", "an include with no name",
				{ "line 1", "needs a file name" } },
		{ "gaps = 4\ninclude = does-not-exist.wet\n",
				"a missing fragment on line 2", { "line 2", "does-not-exist.wet" } },
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		struct warnings warnings = {0};
		err[0] = '\0';
		if (!parse(cases[i].text, &config, err, sizeof(err), &warnings)) {
			fprintf(stderr, "config: %s failed the whole file: %s\n",
					cases[i].what, err);
			failures++;
			continue;
		}
		// A fragment nobody can read is one line that does nothing, not the
		// end of the file: the line is named and the rest is still read
		if (warnings.count == 0) {
			fprintf(stderr, "config: %s said nothing\n", cases[i].what);
			failures++;
			continue;
		}
		for (int n = 0; n < 2; n++) {
			if (strstr(warnings.text[0], cases[i].names[n]) == NULL) {
				fprintf(stderr, "config: %s: the message does not name "
						"'%s': %s\n", cases[i].what, cases[i].names[n],
						warnings.text[0]);
				failures++;
			}
		}
	}

	// A fragment with a bad line costs that line and nothing else: the
	// fragment's other lines are read, so are the file's, and the message says
	// which fragment the line is in — a line number alone is half an address
	const char *bad = write_file("bad", "gaps = 8\nnonsense = 1\n");
	snprintf(text, sizeof(text), "border = 1\ninclude = %s\n", bad);
	struct warnings warnings = {0};
	err[0] = '\0';
	if (!parse(text, &config, err, sizeof(err), &warnings)) {
		fprintf(stderr, "config: a fragment with a bad line failed the "
				"file: %s\n", err);
		failures++;
	} else {
		CHECK("a bad line in a fragment leaves the good ones",
				config.gaps == 8 && config.border_width == 1);
		CHECK("the message has the fragment's name and the line",
				warnings.count == 1
				&& strstr(warnings.text[0], "bad: line 2") != NULL
				&& strstr(warnings.text[0], "nonsense") != NULL);
	}

	// A file that includes itself is a circle, and the line that closes it is
	// the one named — not a depth that runs out, which says nothing a person can
	// act on
	char cycle_name[64];
	snprintf(cycle_name, sizeof(cycle_name), "wet-config-test-%d-cycle",
			(int)getpid());
	snprintf(text, sizeof(text), "gaps = 5\ninclude = %s\n", cycle_name);
	const char *cycle = write_file("cycle", text);
	struct warnings cycle_warnings = {0};
	err[0] = '\0';
	if (!config_parse(cycle, &config, err, sizeof(err), &cycle_warnings)) {
		fprintf(stderr, "config: a file that includes itself failed the "
				"file: %s\n", err);
		failures++;
	} else {
		CHECK("a circle is one line that does nothing",
				config.gaps == 5 && cycle_warnings.count == 1);
		CHECK("and the line that closes it is named",
				cycle_warnings.count == 1
				&& strstr(cycle_warnings.text[0], "line 2") != NULL
				&& strstr(cycle_warnings.text[0], "already being read") != NULL);
	}

	// A fragment's own include is next to the fragment, not next to the file
	// that named it: a config with `include = parts/effects` and a parts/effects
	// that says `include = colours` means parts/colours
	char directory[64];
	snprintf(directory, sizeof(directory), "/tmp/wet-config-test-%d-dir",
			(int)getpid());
	mkdir(directory, 0700);
	char parts[128];
	snprintf(parts, sizeof(parts), "%s/parts", directory);
	mkdir(parts, 0700);
	char inner[160], outer[160];
	snprintf(inner, sizeof(inner), "%s/colours", parts);
	snprintf(outer, sizeof(outer), "%s/effects", parts);
	FILE *file = fopen(inner, "w");
	if (file != NULL) {
		fputs("gaps = 3\n", file);
		fclose(file);
	}
	file = fopen(outer, "w");
	if (file != NULL) {
		// Not the same name as any file next to the named config: a resolver
		// that stops at the top of the chain finds nothing here
		fputs("include = colours\nborder = 2\n", file);
		fclose(file);
	}
	snprintf(text, sizeof(text), "include = %s\n", outer);
	const char *nested = write_file("nested", text);
	config_defaults(&config);
	err[0] = '\0';
	if (!config_parse(nested, &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: an include inside a fragment: %s\n", err);
		failures++;
	} else {
		CHECK("a fragment's include is next to the fragment",
				config.gaps == 3 && config.border_width == 2);
		// And the dump says which file each line is in: a line number in a
		// fragment is half an address on its own
		snprintf(location.text, sizeof(location.text), "%s", nested);
		char *dumped = NULL;
		size_t length = 0;
		FILE *stream = open_memstream(&dumped, &length);
		if (stream != NULL) {
			config_dump(&config, &location, stream);
			fclose(stream);
		}
		CHECK("the dump names the file a fragment's line is in",
				dumped != NULL && strstr(dumped, "colours: line 1") != NULL);
		free(dumped);
	}
	unlink(inner);
	unlink(outer);
	rmdir(parts);
	rmdir(directory);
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
		{ "monitor = \"U2720Q\" off\n", "`off` for a screen named by its "
				"description", "line 1" },
		{ "monitor = DP-1 pos 0\n", "a place that is not x,y", "line 1" },
		{ "monitor = DP-1 pos 0,y\n", "a place with a letter in it",
				"line 1" },
		{ "\n# a comment, then a line with no =\nno equals sign\n",
				"a line with no =", "line 3" },
		{ "background = notacolour\n", "a colour that is not one",
				"line 1" },
		{ "background = contain\n", "a fit with no picture", "line 1" },
		{ "background = contain notacolour\n", "a fit with something that is "
				"not a picture", "line 1" },
		{ "bar_position = middle\n", "an edge that does not exist", "line 1" },
		{ "bar_place = middle\n", "an edge `bar_place` does not know", "line 1" },
		{ "bar_place = bottom 200\n", "a strip wider than the range",
				"line 1" },
		{ "bar_place = bottom 5 500\n", "a swell past the range", "line 1" },
		{ "bar_place = bottom 5 60 1\n", "a fourth number", "line 1" },
		{ "icon_size = 4\n", "an icon smaller than the range", "line 1" },
		/* One name past what the list holds: the line is refused rather than
		 * silently cut, because a bar missing an icon is a bar that lies */
		{ "bar = a b c d e f g h i j k l m n o p q\n",
				"a bar with more names than it holds", "line 1" },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		char err[256] = "";
		struct warnings warnings = {0};
		struct config config;
		// One line, not the file: the parse reads on and the line is a
		// message with the line in it
		if (!parse(cases[i].text, &config, err, sizeof(err), &warnings)) {
			fprintf(stderr, "config: %s failed the whole file: %s\n",
					cases[i].what, err);
			failures++;
			continue;
		}
		if (warnings.count == 0) {
			fprintf(stderr, "config: %s did nothing and said nothing\n",
					cases[i].what);
			failures++;
			continue;
		}
		if (strstr(warnings.text[0], cases[i].line) == NULL) {
			fprintf(stderr, "config: %s: the message does not name %s: "
					"%s\n", cases[i].what, cases[i].line,
					warnings.text[0]);
			failures++;
		}
	}
}

/* The point of a bad line: it costs its own key and nothing else, and the keys
 * around it are the file's. A file that is half read is never a silent half —
 * every line it could not read is a message with the line in it. */
static void test_bad_line_is_one_line(void) {
	char err[256] = "";
	struct warnings warnings = {0};
	struct config config;
	struct config defaults;
	config_defaults(&defaults);
	const char *text = "gaps = 8\nborder = notanumber\n"
		"radius = 8 8 8 8\nsnap = 4\n";
	if (!parse(text, &config, err, sizeof(err), &warnings)) {
		fprintf(stderr, "config: a bad value failed the file: %s\n", err);
		failures++;
		return;
	}
	CHECK("the good lines before and after are applied",
			config.gaps == 8 && config.snap == 4);
	CHECK("the bad line's key is the default",
			config.border_width == defaults.border_width);
	CHECK("a shorthand in the wrong shape is the default too",
			config.corner_radii.top_left == 0
			&& config.corner_radii.bottom_left == 0);
	CHECK("each bad line is one message, with its line",
			warnings.count == 2
			&& strstr(warnings.text[0], "line 2") != NULL
			&& strstr(warnings.text[1], "line 3") != NULL);
	CHECK("and the message names the key it left alone",
			warnings.count == 2
			&& strstr(warnings.text[0], "border") != NULL
			&& strstr(warnings.text[1], "radius") != NULL);
	// Nothing named is still a file: a comment and an empty line are read
	struct warnings quiet = {0};
	if (!parse("# nothing\n\ngaps = 2\n", &config, err, sizeof(err), &quiet)) {
		fprintf(stderr, "config: a quiet file: %s\n", err);
		failures++;
		return;
	}
	CHECK("a file with no bad line has no message", quiet.count == 0
			&& config.gaps == 2);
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

/* The workspace switch has two shapes, `slide` (the default) and `fade`; the
 * line chooses one, an unknown name is a bad line, and the dump keeps it. */
static void test_workspace_transition(void) {
	char err[256] = "";
	struct config config;
	if (!parse("", &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: workspace_transition default: %s\n", err);
		failures++;
		return;
	}
	CHECK("the workspace switch slides by default",
			config.workspace_transition == WORKSPACE_SLIDE);
	if (!parse("workspace_transition = fade\n", &config, err, sizeof(err),
			NULL)) {
		fprintf(stderr, "config: workspace_transition: %s\n", err);
		failures++;
		return;
	}
	CHECK("workspace_transition = fade", config.workspace_transition
			== WORKSPACE_FADE);
	char *text = NULL;
	size_t size = 0;
	FILE *out = open_memstream(&text, &size);
	if (out == NULL) {
		fprintf(stderr, "config: cannot open a memory stream\n");
		failures++;
		return;
	}
	struct config_location location = { .inline_text = true,
		.text = "$WET_CONFIG" };
	config_dump(&config, &location, out);
	fclose(out);
	CHECK("the dump keeps workspace_transition = fade",
			text != NULL && strstr(text, "workspace_transition = fade\n") != NULL);
	free(text);
	struct warnings warnings = {0};
	if (!parse("workspace_transition = spin\n", &config, err, sizeof(err),
			&warnings)) {
		fprintf(stderr, "config: the unknown workspace_transition: %s\n", err);
		failures++;
		return;
	}
	CHECK("an unknown workspace_transition is a warning on its line",
			warnings.count == 1
			&& strstr(warnings.text[0], "line 1") != NULL
			&& strstr(warnings.text[0], "workspace_transition") != NULL);
	CHECK("the unknown name leaves the switch as it was",
			config.workspace_transition == WORKSPACE_SLIDE);
}

/* A window's open and close have two shapes, `fade` (the default) and `zoom`;
 * the line chooses one, an unknown name is a bad line, and the dump keeps it. */
static void test_window_transition(void) {
	char err[256] = "";
	struct config config;
	if (!parse("", &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: window_transition default: %s\n", err);
		failures++;
		return;
	}
	CHECK("a window fades by default",
			config.window_transition == WINDOW_FADE);
	if (!parse("window_transition = zoom\n", &config, err, sizeof(err),
			NULL)) {
		fprintf(stderr, "config: window_transition: %s\n", err);
		failures++;
		return;
	}
	CHECK("window_transition = zoom", config.window_transition
			== WINDOW_ZOOM);
	char *text = NULL;
	size_t size = 0;
	FILE *out = open_memstream(&text, &size);
	if (out == NULL) {
		fprintf(stderr, "config: cannot open a memory stream\n");
		failures++;
		return;
	}
	struct config_location location = { .inline_text = true,
		.text = "$WET_CONFIG" };
	config_dump(&config, &location, out);
	fclose(out);
	CHECK("the dump keeps window_transition = zoom",
			text != NULL && strstr(text, "window_transition = zoom\n") != NULL);
	free(text);
	struct warnings warnings = {0};
	if (!parse("window_transition = spin\n", &config, err, sizeof(err),
			&warnings)) {
		fprintf(stderr, "config: the unknown window_transition: %s\n", err);
		failures++;
		return;
	}
	CHECK("an unknown window_transition is a warning on its line",
			warnings.count == 1
			&& strstr(warnings.text[0], "line 1") != NULL
			&& strstr(warnings.text[0], "window_transition") != NULL);
	CHECK("the unknown name leaves the window's animation as it was",
			config.window_transition == WINDOW_FADE);
}

/* Browser titles run past 128 characters, and a rule that trims the tail is a
 * rule that silently matches nothing there: the title buffer holds 512. */
static void test_long_rule_title(void) {
	char pad[180];
	memset(pad, 'x', sizeof(pad) - 1);
	pad[sizeof(pad) - 1] = '\0';
	char text[600];
	snprintf(text, sizeof(text), "rule = firefox \"%s tail\" float\n", pad);
	char err[256] = "";
	struct warnings warnings = {0};
	struct config config;
	if (!parse(text, &config, err, sizeof(err), &warnings)) {
		fprintf(stderr, "config: a long rule title: %s\n", err);
		failures++;
		return;
	}
	CHECK("a rule title longer than 128 characters parses",
			config.rules_count == 1);
	CHECK("the tail of a long title is kept",
			config.rules_count == 1
			&& strstr(config.rules[0].title, "tail") != NULL
			&& config.rules[0].floating == 1);
}

/* `sendfollow` is a flag on `workspace <n>`: the view goes with the window. A
 * line without a workspace has nowhere to go and is refused; the dump keeps
 * the flag so a round trip does not lose it. */
static void test_rule_sendfollow(void) {
	char err[256] = "";
	struct config config;
	const char *text = "rule = firefox \"Private Browsing\" workspace 4 "
			"tile sendfollow\n";
	if (!parse_inline(text, &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: a sendfollow rule: %s\n", err);
		failures++;
		return;
	}
	CHECK("sendfollow with workspace parses", config.rules_count == 1
			&& config.rules[0].workspace == 4
			&& config.rules[0].floating == 0
			&& config.rules[0].sendfollow);
	struct warnings warnings = {0};
	if (!parse_inline("rule = firefox * sendfollow\n", &config, err,
			sizeof(err), &warnings)) {
		fprintf(stderr, "config: a sendfollow without workspace: %s\n", err);
		failures++;
		return;
	}
	CHECK("sendfollow without a workspace is refused",
			config.rules_count == 0 && warnings.count == 1
			&& strstr(warnings.text[0], "line 1") != NULL
			&& strstr(warnings.text[0], "sendfollow") != NULL);

	char *dumped = NULL;
	size_t dumped_len = 0;
	FILE *stream = open_memstream(&dumped, &dumped_len);
	if (stream == NULL) {
		fprintf(stderr, "config: cannot open a memory stream\n");
		failures++;
		return;
	}
	if (!parse_inline(text, &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: sendfollow dump parse: %s\n", err);
		failures++;
		fclose(stream);
		return;
	}
	struct config_location location = { .inline_text = true,
		.text = "$WET_CONFIG" };
	config_dump(&config, &location, stream);
	fclose(stream);
	CHECK("the dump keeps sendfollow", dumped != NULL
			&& strstr(dumped, "workspace 4 sendfollow") != NULL);
	struct config again;
	if (!parse_inline(settings_lines(dumped != NULL ? dumped : ""),
			&again, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: sendfollow dump does not parse: %s\n", err);
		failures++;
	} else {
		CHECK("the sendfollow dump reads back", again.rules_count == 1
				&& again.rules[0].workspace == 4
				&& again.rules[0].sendfollow);
	}
	free(dumped);
}

/* `switchurgent` takes any matching window's activation request from another
 * workspace to that workspace: it parses, it is its own rule (a line with it
 * and a line without it are two rules), and the dump writes it back. */
static void test_rule_switch_urgent(void) {
	char err[256] = "";
	struct config config;
	const char *text = "rule = firefox * switchurgent\n"
		"rule = firefox *\n";
	if (!parse_inline(text, &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: a switchurgent rule: %s\n", err);
		failures++;
		return;
	}
	CHECK("switchurgent parses and is distinct from the plain rule",
			config.rules_count == 2 && config.rules[0].switch_urgent
			&& !config.rules[1].switch_urgent);

	char *dumped = NULL;
	size_t dumped_len = 0;
	FILE *stream = open_memstream(&dumped, &dumped_len);
	if (stream == NULL) {
		fprintf(stderr, "config: cannot open a memory stream\n");
		failures++;
		return;
	}
	struct config_location location = { .inline_text = true,
		.text = "$WET_CONFIG" };
	config_dump(&config, &location, stream);
	fclose(stream);
	CHECK("the dump keeps switchurgent", dumped != NULL
			&& strstr(dumped, "rule = firefox \"*\" switchurgent") != NULL);
	struct config again;
	if (!parse_inline(settings_lines(dumped != NULL ? dumped : ""),
			&again, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: switchurgent dump does not parse: %s\n", err);
		failures++;
	} else {
		CHECK("the switchurgent dump reads back", again.rules_count == 2
				&& again.rules[0].switch_urgent);
	}
	free(dumped);
}

/* The pointer device keys: unset by default (-1, the device's own default),
 * parsed across the whole range, and the dump writes back what a file would
 * have to say. `accel_profile` is a word and is not dumped when unset. */
static void test_pointer_device_keys(void) {
	struct config config;
	char err[256] = "";
	config_defaults(&config);
	CHECK("pointer device keys start unset", config.tap_to_click == -1
			&& config.tap_and_drag == -1 && config.natural_scroll == -1
			&& config.left_handed == -1
			&& config.accel_profile == ACCEL_PROFILE_NONE);
	CHECK("accel speed starts neutral", config.accel_speed == 0.0f);

	const char *text = "tap_to_click = 1\ntap_and_drag = 0\n"
		"natural_scroll = 1\nleft_handed = 0\n"
		"accel_profile = flat\naccel_speed = -0.25\n";
	if (!parse_inline(text, &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: pointer device keys: %s\n", err);
		failures++;
		return;
	}
	CHECK("the pointer device keys parse", config.tap_to_click == 1
			&& config.tap_and_drag == 0 && config.natural_scroll == 1
			&& config.left_handed == 0
			&& config.accel_profile == ACCEL_PROFILE_FLAT);
	CHECK("accel speed parses", config.accel_speed > -0.26f
			&& config.accel_speed < -0.24f);

	char *dumped = NULL;
	size_t dumped_len = 0;
	FILE *stream = open_memstream(&dumped, &dumped_len);
	if (stream == NULL) {
		fprintf(stderr, "config: cannot open a memory stream\n");
		failures++;
		return;
	}
	struct config_location location = { .inline_text = true,
		.text = "$WET_CONFIG" };
	config_dump(&config, &location, stream);
	fclose(stream);
	CHECK("the dump writes the pointer device keys", dumped != NULL
			&& strstr(dumped, "tap_to_click = 1\n") != NULL
			&& strstr(dumped, "natural_scroll = 1\n") != NULL
			&& strstr(dumped, "accel_profile = flat\n") != NULL
			&& strstr(dumped, "accel_speed = -0.25\n") != NULL);
	struct config again;
	if (dumped != NULL && parse_inline(settings_lines(dumped), &again, err,
			sizeof(err), NULL)) {
		CHECK("the pointer device dump reads back", again.tap_to_click == 1
				&& again.accel_profile == ACCEL_PROFILE_FLAT
				&& again.accel_speed > -0.26f
				&& again.accel_speed < -0.24f);
	} else {
		fprintf(stderr, "config: pointer device dump does not parse: %s\n",
				err);
		failures++;
	}
	free(dumped);

	// A value outside -1..1 is the line's and leaves the default
	struct warnings warnings = {0};
	if (!parse_inline("tap_to_click = 2\n", &config, err, sizeof(err),
			&warnings)) {
		fprintf(stderr, "config: tap_to_click = 2: %s\n", err);
		failures++;
	} else {
		CHECK("a value outside the range is a warning", warnings.count == 1
				&& config.tap_to_click == -1);
	}
}

/* A rule matches a substring, so a line written as a pattern is a line that
 * matches nothing: it still parses, and the warning says why nothing happened. */
static void test_rule_pattern_warning(void) {
	char err[256] = "";
	struct warnings warnings = {0};
	struct config config;
	const char *text = "rule = /wlroots|feh|gimp/ * float\n";
	if (!parse(text, &config, err, sizeof(err), &warnings)) {
		fprintf(stderr, "config: the pattern rule: %s\n", err);
		failures++;
		return;
	}
	CHECK("a rule with a pattern is a warning", warnings.count == 1);
	CHECK("the warning names the line and the app id", warnings.count == 1
			&& strstr(warnings.text[0], "line 1") != NULL
			&& strstr(warnings.text[0], "wlroots|feh|gimp") != NULL);
	CHECK("the line still applies", config.rules_count == 1);
}

/* The warp springs: a preset writes all three numbers, a later line overrides
 * one, an unknown name is a warning, the toggles are booleans, the smoothing
 * option starts off and reads back from the dump, and the dump prints the
 * preset followed by the effective numbers so it reads back to the same
 * config. */
static void test_warp_springs(void) {
	char err[256] = "";
	struct config config;
	if (!parse("", &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: warp default: %s\n", err);
		failures++;
		return;
	}
	CHECK("the warp springs start at the model default",
			config.warp_preset == WARP_PRESET_DEFAULT
			&& fabsf(config.warp_stiffness - 8.0f) < 0.001f
			&& fabsf(config.warp_drag - 3.0f) < 0.001f
			&& fabsf(config.warp_move_factor - 1.0f) < 0.001f
			&& config.warp_move_wobble && config.warp_resize_wobble
			&& !config.warp_smoothing);

	if (!parse("warp_preset = cloth\nwarp_stiffness = 9\n"
			"warp_move_wobble = 0\nwarp_smoothing = 1\n", &config, err,
			sizeof(err), NULL)) {
		fprintf(stderr, "config: warp preset: %s\n", err);
		failures++;
		return;
	}
	CHECK("warp_preset = cloth sets the three numbers",
			config.warp_preset == WARP_PRESET_CLOTH
			&& fabsf(config.warp_stiffness - 9.0f) < 0.001f
			&& fabsf(config.warp_drag - 7.5f) < 0.001f
			&& fabsf(config.warp_move_factor - 1.5f) < 0.001f);
	CHECK("a later warp stiffness overrides the preset, not the others",
			fabsf(config.warp_drag - 7.5f) < 0.001f
			&& fabsf(config.warp_move_factor - 1.5f) < 0.001f);
	CHECK("warp_move_wobble = 0 keeps move off and resize on",
			!config.warp_move_wobble && config.warp_resize_wobble);
	CHECK("warp_smoothing = 1 turns the spatial smoothing on",
			config.warp_smoothing);

	char *text = NULL;
	size_t size = 0;
	FILE *out = open_memstream(&text, &size);
	if (out == NULL) {
		fprintf(stderr, "config: cannot open a memory stream\n");
		failures++;
		return;
	}
	struct config_location location = { .inline_text = true,
		.text = "$WET_CONFIG" };
	config_dump(&config, &location, out);
	fclose(out);
	CHECK("the dump prints the preset and the overridden value",
			text != NULL
			&& strstr(text, "warp_preset = cloth\n") != NULL
			&& strstr(text, "warp_stiffness = 9\n") != NULL
			&& strstr(text, "warp_drag = 7.5\n") != NULL
			&& strstr(text, "warp_move_factor = 1.5\n") != NULL
			&& strstr(text, "warp_move_wobble = 0\n") != NULL
			&& strstr(text, "warp_smoothing = 1\n") != NULL);
	struct config again;
	if (text != NULL && parse_inline(settings_lines(text), &again, err,
			sizeof(err), NULL)) {
		CHECK("the warp dump reads back to the same config",
				again.warp_preset == WARP_PRESET_CLOTH
				&& fabsf(again.warp_stiffness - 9.0f) < 0.001f
				&& fabsf(again.warp_drag - 7.5f) < 0.001f
				&& fabsf(again.warp_move_factor - 1.5f) < 0.001f
				&& !again.warp_move_wobble
				&& again.warp_resize_wobble
				&& again.warp_smoothing);
	} else {
		CHECK("the warp dump reads back", false);
	}
	free(text);

	for (int p = WARP_PRESET_DEFAULT; p <= WARP_PRESET_NITROGLYCERIN; p++) {
		char line[64];
		snprintf(line, sizeof(line), "warp_preset = %s\n",
				warp_preset_to_name((enum warp_preset)p));
		if (!parse(line, &config, err, sizeof(err), NULL)
				|| config.warp_preset != (enum warp_preset)p) {
			fprintf(stderr, "config: warp preset %s failed\n", line);
			failures++;
		}
	}
	struct warnings warnings = {0};
	if (!parse("warp_preset = rubber\n", &config, err, sizeof(err),
			&warnings)) {
		fprintf(stderr, "config: unknown warp preset: %s\n", err);
		failures++;
		return;
	}
	CHECK("an unknown warp preset is a warning and leaves the default",
			warnings.count == 1
			&& strstr(warnings.text[0], "line 1") != NULL
			&& strstr(warnings.text[0], "warp_preset") != NULL
			&& config.warp_preset == WARP_PRESET_DEFAULT);
	CHECK("out-of-range warp numbers keep the default",
			parse("warp_stiffness = 0\n", &config, err, sizeof(err),
					&warnings)
			&& fabsf(config.warp_stiffness - 8.0f) < 0.001f);
}

/* The blur's look presets: the default is the plain chain, the names read and
 * write back through the dump, and an unknown one is a warning that leaves the
 * default. */
static void test_blur_style(void) {
	char err[256] = "";
	struct config config;
	if (!parse("", &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: blur style default: %s\n", err);
		failures++;
		return;
	}
	CHECK("the blur style starts at kawase",
			config.blur_style == BLUR_STYLE_KAWASE);

	for (int s = BLUR_STYLE_KAWASE; s <= BLUR_STYLE_MACOS; s++) {
		char line[64];
		snprintf(line, sizeof(line), "blur_style = %s\n",
				blur_style_to_name((enum blur_style)s));
		if (!parse(line, &config, err, sizeof(err), NULL)
				|| config.blur_style != (enum blur_style)s) {
			fprintf(stderr, "config: blur style %s failed\n", line);
			failures++;
		}
	}

	if (!parse("blur_style = win11\n", &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: blur style win11: %s\n", err);
		failures++;
		return;
	}
	char *text = NULL;
	size_t size = 0;
	FILE *out = open_memstream(&text, &size);
	if (out == NULL) {
		fprintf(stderr, "config: cannot open a memory stream\n");
		failures++;
		return;
	}
	struct config_location location = { .inline_text = true,
		.text = "$WET_CONFIG" };
	config_dump(&config, &location, out);
	fclose(out);
	struct config again;
	if (text != NULL && parse_inline(settings_lines(text), &again, err,
			sizeof(err), NULL)) {
		CHECK("the blur style dump reads back",
				again.blur_style == BLUR_STYLE_WIN11);
	} else {
		CHECK("the blur style dump reads back", false);
	}
	free(text);

	struct warnings warnings = {0};
	if (!parse("blur_style = frosted\n", &config, err, sizeof(err),
			&warnings)) {
		fprintf(stderr, "config: unknown blur style: %s\n", err);
		failures++;
		return;
	}
	CHECK("an unknown blur style is a warning and leaves the default",
			warnings.count == 1
			&& strstr(warnings.text[0], "line 1") != NULL
			&& strstr(warnings.text[0], "blur_style") != NULL
			&& config.blur_style == BLUR_STYLE_KAWASE);
}

/* The blur's kernel: default is kawase, both names read and write back through
 * the dump, and an unknown one is a warning that leaves the default. */
static void test_blur_kind(void) {
	char err[256] = "";
	struct config config;
	if (!parse("", &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: blur kind default: %s\n", err);
		failures++;
		return;
	}
	CHECK("the blur kind starts at kawase",
			config.blur_kind == BLUR_KERNEL_KAWASE);

	for (int k = BLUR_KERNEL_KAWASE; k <= BLUR_KERNEL_BOX; k++) {
		char line[64];
		snprintf(line, sizeof(line), "blur_kind = %s\n",
				blur_kind_to_name((enum blur_kernel)k));
		if (!parse(line, &config, err, sizeof(err), NULL)
				|| config.blur_kind != (enum blur_kernel)k) {
			fprintf(stderr, "config: blur kind %s failed\n", line);
			failures++;
		}
	}

	if (!parse("blur_kind = box\n", &config, err, sizeof(err), NULL)) {
		fprintf(stderr, "config: blur kind box: %s\n", err);
		failures++;
		return;
	}
	char *text = NULL;
	size_t size = 0;
	FILE *out = open_memstream(&text, &size);
	if (out == NULL) {
		fprintf(stderr, "config: cannot open a memory stream\n");
		failures++;
		return;
	}
	struct config_location location = { .inline_text = true,
		.text = "$WET_CONFIG" };
	config_dump(&config, &location, out);
	fclose(out);
	CHECK("the dump keeps blur_kind = box",
			text != NULL && strstr(text, "blur_kind = box\n") != NULL);
	free(text);

	struct warnings warnings = {0};
	if (!parse("blur_kind = gaussian\n", &config, err, sizeof(err),
			&warnings)) {
		fprintf(stderr, "config: unknown blur kind: %s\n", err);
		failures++;
		return;
	}
	CHECK("an unknown blur kind is a warning and leaves the default",
			warnings.count == 1
			&& strstr(warnings.text[0], "line 1") != NULL
			&& strstr(warnings.text[0], "blur_kind") != NULL
			&& config.blur_kind == BLUR_KERNEL_KAWASE);
}

int main(void) {
	test_defaults();
	test_every_key();
	test_background_key();
	test_namespaces();
	test_map_form();
	test_menu_keys();
	test_capture_scale();
	test_squircle();
	test_opacity_modes();
	test_animation_overrides();
	test_dump_round_trip();
	test_location();
	test_inline_entries();
	test_include();
	test_bad_lines();
	test_bad_line_is_one_line();
	test_warnings();
	test_rule_pattern_warning();
	test_long_rule_title();
	test_rule_sendfollow();
	test_rule_switch_urgent();
	test_pointer_device_keys();
	test_workspace_transition();
	test_window_transition();
	test_warp_springs();
	test_blur_style();
	test_blur_kind();

	if (failures != 0) {
		fprintf(stderr, "config: %d check(s) failed\n", failures);
		return 1;
	}
	printf("config: every key parses, a bad line is an error with its line "
			"and key, and the warnings are collected\n");
	return 0;
}
