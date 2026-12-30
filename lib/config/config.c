/*
 * The config file, parsed: the text in, `struct config` out.
 *
 * This is the half of `src/config.c` that does not know what a compositor is.
 * The other half — applying the struct to a running WM, reading the file again on
 * `reload`, watching it for edits, and logging the warnings — stayed there,
 * because it needs `struct wm`. The split is the same one as `lib/monitor`: a
 * decision with a unit test here, the side effects next to the state they change
 * there. `test/unit/config_test.c` links only this library.
 *
 * The format is a flat list of `key = value` lines, parsed by hand: it is small
 * enough that it does not need a dependency, and strict enough that a typo is a
 * message with a line number rather than a setting that quietly did nothing.
 *
 * The syntax — lines, comments, the first `=`, `key[subkey]`, the error that
 * names the line — is `lib/conf`, which knows no key name. What is here is the
 * table and the values: every key's type, what a value means, the defaults, the
 * dump, and the callback the syntax hands its entries to.
 */

/* `realpath`, so the path this file pins as the config's own is the one the
 * syntax engine reports for its lines: the two have to be the same string */
#define _DEFAULT_SOURCE 1

#include "config.h"

#include "conf.h"

#include <ctype.h>
#include <stdarg.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ------------------------------------------------------------------------ *
 * The key table
 *
 * One row per setting: the name the file writes, the type its value has, where
 * the value goes, its range, its default, and the words an error about it uses.
 * `config_defaults()`, the parser's lookup and `config_dump()` all read this
 * table, so a new setting is one row — and forgetting that row is what the
 * every-key test catches.
 *
 * The map and indexed keys (`bind[chord]`, `layout 2`, `workspace 3`) are rows
 * too: they take a subkey, which is the chord or the number, and the type says
 * what the value is.
 * ------------------------------------------------------------------------ */

enum key_type {
	KEY_INT,
	KEY_FLOAT,
	KEY_BOOL,
	KEY_COLOR,
	KEY_LAYOUT,
	KEY_MODIFIERS,
	// Two cells: the blur's passes and its radius
	KEY_BLUR,
	// `corner_radii`: four ints, in the struct at `offset`
	KEY_RADII,
	// `vignette`: three floats in the struct at `offset` — strength, and where
	// the falloff starts and ends
	KEY_VIGNETTE,
	// `filter_unfocused`: three floats in the struct at `offset` — the
	// saturation, brightness and contrast of a window without the focus
	KEY_COLOR_FILTER,
	// `radius`: one int for all four corners. A shorthand for `corner_radii`,
	// so the dump writes the general key and never this one
	KEY_RADIUS,
	// `animations`, and `animations[<open|close|slide|minimize|focus|bar>]`:
	// the duration every animation runs at, or the one for a single effect
	KEY_ANIMATIONS,
	// `off`, or an angle in degrees in the second cell
	KEY_GRADIENT,
	KEY_BACKGROUND,
	// `master`, `top` or `bottom`: where a window that maps joins the layout
	KEY_NEW_WINDOW,
	// `cascade`, `cursor`, `center` or `automatic`: where a floating window goes
	KEY_PLACEMENT,
	// `top-center`, `bottom-right`, ...: where the OSD plate sits
	KEY_OSD_POSITION,
	// `default`, `cloth`, ...: a named set of warp springs, which also writes
	// the three numeric warp fields
	KEY_WARP_PRESET,
	KEY_BLUR_STYLE,
	KEY_BLUR_KIND,
	// `float`, `all` or `none`: where a title bar of the WM's own is drawn
	KEY_TITLEBAR,
	// `bar` and `menu_prefer`: the names a launcher shows, separated by spaces.
	// The names are files, and resolving them is the WM's job at startup — the
	// parse only splits the line
	KEY_BAR_LIST,
	KEY_MENU_LIST,
	// `infobar`: the second bar, at an edge of its own
	KEY_INFOBAR,
	// `infobar_module`: a name, an interval in ms, a slot width in px and the
	// command the infobar runs on that clock — the command is the rest of the
	// line, because it is a shell line
	KEY_INFO_MODULE,
	// `bottom`, `top`, `left` or `right`: the edge the bar is drawn on
	KEY_BAR_EDGE,
	// `bar_place`: the edge, the px of screen edge that summon it, and how much
	// an icon swells, in one line. `off` is no bar at all
	KEY_BAR_PLACE,
	// The margin the bar used to have, on its own: it still sets the field and
	// still says the bar is there, and `bar_place` is the line that reads it
	KEY_BAR_HOVER,
	// `extents` or `geometry`: what the ring around a window goes around
	KEY_FRAME,
	// `adaptive` or `flat`: a pointer device's acceleration profile
	KEY_ACCEL_PROFILE,
	// `mix` or `sweep`: how the ring's colour moves to the window that has the
	// focus, over `animations[focus]`
	KEY_FOCUS_TRANSITION,
	// `slide` or `fade`: how a workspace switch moves, over `animations[slide]`
	KEY_WORKSPACE_TRANSITION,
	// `fade` or `zoom`: what a window's open and close do, over
	// `animations[open]` / `animations[close]`
	KEY_WINDOW_TRANSITION,
	// `off` or `weld`: what a window that sticks to another draws on the seam
	KEY_SNAP_ANIM,
	// A path, `~` and `$HOME` expanded by the reader: the rest of the line, so a
	// directory with a space in it is a directory
	KEY_PATH,
	// A word or a name with no spaces in it: the cursor's theme
	KEY_STRING,
	// The rest of the line, as written and with no expansion: a font pattern
	// takes a family with a space in it (`DejaVu Sans Mono:size=12`)
	KEY_FONT,
	KEY_BIND,
	KEY_EXEC,
	KEY_MONITOR,
	KEY_RULE,
	// `workspace <n> = <name>`
	KEY_NAMES,
	// `theater` and `transparency`: the two keys write one field, and the value
	// a true writes is the key's own, in `offset2` — one field parsed in order
	// is what "the last line wins" is, with no comparison of line numbers and no
	// special case for a fragment
	KEY_OPACITY_MODE,
	// The rest of the line as written, spaces and all, for something that is
	// run rather than a name: `notify_sound_command`
	KEY_COMMAND,
	// `notify_sound[<0|1|2>] = <name>`: the fallback sound per urgency
	KEY_SOUND,
	// `idle`: a timeout and the command it runs, one line each
	KEY_IDLE,
};

struct key {
	const char *name;
	enum key_type type;
	size_t offset;
	size_t offset2;
	// The range of the numeric kinds, and the default written into the first
	// cell and — where the type has two — the second
	double min, max;
	double def_a, def_b;
	// What an error about this key says the line should look like
	const char *usage;
	// Takes a number after the name: `layout 2 = monocle`
	bool indexed;
	// Printed by the dump; the shorthands are not, so every value has one
	// spelling in a dump
	bool dumped;
};

static const struct key keys[] = {
	{ "gaps", KEY_INT, offsetof(struct config, gaps), 0, 0, 1000, 0, 0,
			"gaps = <px 0..1000>", false, true },
	{ "out_gaps", KEY_INT, offsetof(struct config, out_gaps), 0, 0, 1000,
			0, 0, "out_gaps = <px 0..1000>", false, true },
	{ "snap", KEY_INT, offsetof(struct config, snap), 0, 0, 1000, 0, 0,
			"snap = <px 0..1000>", false, true },
	{ "snap_window", KEY_INT, offsetof(struct config, snap_window), 0, 0,
			1000, 0, 0, "snap_window = <px 0..1000>", false, true },
	// The seam drawn when a dragged window sticks to another window. `off` is
	// no animation and no nodes; `animations[snap]` is its duration, and 0 is
	// the same as `off`.
	{ "snap_anim", KEY_SNAP_ANIM, offsetof(struct config, snap_anim), 0, 0, 0,
			SNAP_ANIM_OFF, 0, "snap_anim = <off|weld>", false, true },
	// The weld's hot core and its halo, in the file's #RRGGBB[AA] order
	{ "weld_core", KEY_COLOR, offsetof(struct config, weld_core), 0, 0, 0,
			0xffcfe8ff, 0, "weld_core = <#RRGGBB[AA]>", false, true },
	{ "weld_halo", KEY_COLOR, offsetof(struct config, weld_halo), 0, 0, 0,
			0xffffb03a, 0, "weld_halo = <#RRGGBB[AA]>", false, true },
	// The number of jumps of the front along the seam: one is a single run,
	// more than one is the stepped weld. The front holds at a segment and then
	// jumps to the next, never a smooth curve.
	{ "weld_segments", KEY_INT, offsetof(struct config, weld_segments), 0, 1,
			64, 5, 0, "weld_segments = <1..64>", false, true },
	// How much the brightness flickers, in percent: 0 is steady
	{ "weld_flicker", KEY_INT, offsetof(struct config, weld_flicker), 0, 0,
			100, 45, 0, "weld_flicker = <0..100>", false, true },
	// How long the glowing trail stays behind the front, in ms
	{ "weld_trail", KEY_INT, offsetof(struct config, weld_trail), 0, 0,
			10000, 350, 0, "weld_trail = <ms 0..10000>", false, true },
	// How many sparks each jump throws off the seam perpendicular to it
	{ "weld_sparks", KEY_INT, offsetof(struct config, weld_sparks), 0, 0, 32,
			4, 0, "weld_sparks = <0..32>", false, true },
	// How long the WM's own messages stay on screen: `notify_timeout = 0` is
	// the effect off, as every other 0 is
	{ "notify_timeout", KEY_INT, offsetof(struct config, notify_timeout), 0, 0,
			60000, 4000, 0, "notify_timeout = <ms 0..60000>", false, true },
	// The OSD's own clock (`osd` on the channel): a value plate that is not a
	// notification, so it does not take the toast's time. 0 is off
	{ "osd_timeout", KEY_INT, offsetof(struct config, osd_timeout), 0, 0,
			60000, 1500, 0, "osd_timeout = <ms 0..60000>", false, true },
	// Where the OSD sits on the pointer's output and how far from its edges:
	// the middle of the top edge and 24 px are what it always was
	{ "osd_position", KEY_OSD_POSITION, offsetof(struct config, osd_position), 0,
			0, 0, OSD_POSITION_TOP_CENTER, 0,
			"osd_position = <top-center|top-left|top-right|bottom-left|"
			"bottom-center|bottom-right>", false, true },
	{ "osd_margin", KEY_INT, offsetof(struct config, osd_margin), 0, 0, 256, 24, 0,
			"osd_margin = <px 0..256>", false, true },
	// The OSD's corners: -1 is the windows' `corner_radii` (what it always
	// used), 0 is square and a positive number is the OSD's own radius
	{ "osd_radius", KEY_INT, offsetof(struct config, osd_radius), 0, -1, 200, -1,
			0, "osd_radius = <px -1..200, -1 = corner_radii>", false, true },
	// The OSD's own plate, letters and bar stops: the bar is a gradient from
	// `osd_bar_color` to `osd_bar_end_color`, and the same colour for both is
	// the solid bar it always was
	{ "osd_color", KEY_COLOR, offsetof(struct config, osd_color), 0, 0, 0,
			0xff1d2021, 0, "osd_color = <#RRGGBB[AA]>", false, true },
	{ "osd_text_color", KEY_COLOR, offsetof(struct config, osd_text_color), 0, 0,
			0, 0xffebdbb2, 0, "osd_text_color = <#RRGGBB[AA]>", false, true },
	{ "osd_bar_color", KEY_COLOR, offsetof(struct config, osd_bar_color), 0, 0, 0,
			0xffebdbb2, 0, "osd_bar_color = <#RRGGBB[AA]>", false, true },
	{ "osd_bar_end_color", KEY_COLOR, offsetof(struct config, osd_bar_end_color),
			0, 0, 0, 0xffebdbb2, 0,
			"osd_bar_end_color = <#RRGGBB[AA]>", false, true },
	// The idle inhibitor the bar's dot and `inhibit_idle` put on: a screen that
	// stays awake is one somebody may forget, so it goes out on its own unless
	// the file says it may stay. 0 is a switch that stays where it was put
	{ "idle_inhibit", KEY_INT, offsetof(struct config, idle_inhibit), 0, 0,
			86400000, 1800000, 0, "idle_inhibit = <ms 0..86400000>", false,
			true },
	// The plate a message is drawn on, and its letters — a dark plate and light
	// letters are what every toast looks like, so the file that says nothing
	// keeps them. `urgency = 2` on the bus is the one a person must not miss:
	// the same plate in the close button's red, by default, so a critical
	// message is red without a line of config
	{ "notify_color", KEY_COLOR, offsetof(struct config, notify_color), 0, 0,
			0, 0xff1d2021, 0, "notify_color = <#RRGGBB[AA]>", false, true },
	{ "notify_text_color", KEY_COLOR,
			offsetof(struct config, notify_text_color), 0, 0, 0,
			0xffebdbb2, 0, "notify_text_color = <#RRGGBB[AA]>", false, true },
	{ "notify_critical_color", KEY_COLOR,
			offsetof(struct config, notify_critical_color), 0, 0, 0,
			0xffc05050, 0, "notify_critical_color = <#RRGGBB[AA]>", false, true },
	{ "notify_critical_text_color", KEY_COLOR,
			offsetof(struct config, notify_critical_text_color), 0, 0, 0,
			0xffebdbb2, 0, "notify_critical_text_color = <#RRGGBB[AA]>", false,
			true },
	// The icon a message carries, in device pixels, from the `desktop-entry` the
	// client sent: 0 is off, and the plate is text alone
	{ "notify_icon_size", KEY_INT, offsetof(struct config, notify_icon_size), 0,
			0, 128, 24, 0, "notify_icon_size = <px 0..128>", false, true },
	// The program a notification's sound is played with, arguments and all. No
	// line is the first player that is installed: a sound is a process the
	// compositor starts and forgets, not an audio client it becomes
	{ "notify_sound_command", KEY_COMMAND,
			offsetof(struct config, notify_sound_command),
			sizeof(((struct config *)0)->notify_sound_command), 0, 0, 0, 0,
			"notify_sound_command = <command line>", false, true },
	// The sound a message plays when the client sent no `sound-name` of its
	// own, per urgency: 0 is `low`, 1 `normal`, 2 `critical`. A name in the
	// sound theme, or a path with a `/` in it. No line is silence, which is
	// what a message with no sound asked for
	{ "notify_sound", KEY_SOUND, offsetof(struct config, notify_sound), 0, 0,
			0, 0, 0, "notify_sound[<0|1|2>] = <theme name or path>", true, true },
	// The theme those icons come from. No line is the desktop's own choice — the
	// name GTK is set to, then `hicolor`
	{ "icon_theme", KEY_STRING, offsetof(struct config, icon_theme),
			sizeof(((struct config *)0)->icon_theme), 0, 0, 0, 0,
			"icon_theme = <name, a word>", false, true },
	// The font the toast is drawn with, as fontconfig reads it (`fc-match`
	// prints the same string, resolved). No line is the one compiled in, which
	// is why this stays empty rather than naming it here
	{ "font", KEY_FONT, offsetof(struct config, font),
			sizeof(((struct config *)0)->font), 0, 0, 0, 0,
			"font = <pattern, e.g. DejaVu Sans Mono:size=12>", false, true },
	// The toast's own, when a message should read at a different size from the
	// title bars. No line is `font`, which is the one font the session has had
	{ "notify_font", KEY_FONT, offsetof(struct config, notify_font),
			sizeof(((struct config *)0)->notify_font), 0, 0, 0, 0,
			"notify_font = <pattern, empty is `font`>", false, true },
	// The border is the one effect that exists by default: it is what says
	// who has the focus
	{ "border", KEY_INT, offsetof(struct config, border_width), 0, 0, 64,
			BORDER_WIDTH, 0, "border = <px 0..64>", false, true },
	// ...and the floating window's, which a float may go without entirely: with
	// a title bar there is something else to drag it by. -1 is `border`'s width
	{ "float_border", KEY_INT, offsetof(struct config, float_border), 0, -1, 64,
			-1, 0, "float_border = <px 0..64, -1 for border>", false, true },
	// dwl's default, and the reason the option exists: the only tiled window
	// on an output is the desktop, and a frame around the desktop is a frame
	// around the screen. `smart_border = 0` keeps the border there
	{ "smart_border", KEY_BOOL, offsetof(struct config, smart_border), 0, 0,
			1, 1, 0, "smart_border = <0|1>", false, true },
	// The layout the file starts in; a workspace without a line of its own
	// follows it (see -1 in config_defaults), and `layout 2 = monocle` gives
	// one workspace its own
	{ "layout", KEY_LAYOUT, offsetof(struct config, layout), 0, 0, 0,
			LAYOUT_FLOAT, 0, "layout = <tile|float|monocle|grid|deck>", true,
			true },
	// Where a window that maps joins the tiling order: at the head of the list,
	// which is the master column (what this WM has always done), after the master
	// column, or at the end
	{ "new_window", KEY_NEW_WINDOW, offsetof(struct config, new_window), 0, 0, 0,
			NEW_WINDOW_MASTER, 0, "new_window = <master|top|bottom>", false,
			true },
	// Where a floating window appears. `cascade` is what this WM has always done
	// (dwl's placement), so a file that says nothing keeps it; the others are
	// about a screen with a window already on it
	{ "placement", KEY_PLACEMENT, offsetof(struct config, placement), 0, 0, 0,
			PLACEMENT_CASCADE, 0,
			"placement = <cascade|cursor|center|automatic>", false, true },
	// The pointer's theme and its size. No line is the system's theme (wlroots
	// asks XCURSOR_THEME), and 24 is dwl's size
	// A title bar of the WM's own, on the floating windows by default: it is what
	// makes a float movable without a key, and a tiled window has no pixel to
	// spare. `all` draws it on the tiled ones too; `none` is the border alone,
	// which is what this compositor had before it drew a title
	{ "titlebar", KEY_TITLEBAR, offsetof(struct config, titlebar), 0, 0, 0,
			TITLEBAR_FLOAT, 0, "titlebar = <float|all|none>", false, true },
	// The bar's height, 0 being the font's line plus the padding above and
	// below it: a file that sets a height does not have to know the font's
	// A bar shorter than `radius` is the one shape the frame cannot draw as two
	// nodes: the outer arc starts at the top of the bar and ends on the body
	// below it, so the bar's corner square does not hold it and neither does the
	// body's (see `docs/wet-wm.md`, the title bar section)
	{ "titlebar_height", KEY_INT, offsetof(struct config, titlebar_height), 0,
			0, 512, 0, 0, "titlebar_height = <px 0..512, 0 for the font's>",
			false, true },
	// The three buttons at the bar's right end, coloured rather than drawn: an
	// icon set is a decision not taken, and three colours read at a glance
	{ "titlebar_close_color", KEY_COLOR,
			offsetof(struct config, titlebar_close_color), 0, 0, 0,
			0xffc05050, 0, "titlebar_close_color = <#RRGGBB[AA]>", false,
			true },
	{ "titlebar_max_color", KEY_COLOR,
			offsetof(struct config, titlebar_max_color), 0, 0, 0,
			0xff4f9d5a, 0, "titlebar_max_color = <#RRGGBB[AA]>", false, true },
	{ "titlebar_minimize_color", KEY_COLOR,
			offsetof(struct config, titlebar_minimize_color), 0, 0, 0,
			0xffc0a050, 0, "titlebar_minimize_color = <#RRGGBB[AA]>", false,
			true },
	// The bar answering the focus, in the bar's own terms: one band of light
	// running from one end of it to the other, which is what says the window
	// arrived or took the keyboard without a height to animate. One rect per
	// window, disabled between sweeps, so a bar at rest draws nothing for it.
	// 0 is a bar that says it with its colour alone, which is what it did
	{ "titlebar_sweep", KEY_INT, offsetof(struct config, titlebar_sweep), 0, 0,
			1000, 0, 0, "titlebar_sweep = <ms 0..1000>", false, true },
	// The launcher bar: the names it shows (no line is no bar), the size of a
	// resting icon, and the edge it stands on. The names are `.desktop` ids, so a
	// bar is `bar = firefox kitty gimp caja`, and the pictures come from the theme
	// the entries name
	{ "bar", KEY_BAR_LIST, offsetof(struct config, bar), 0, 0, 0, 0, 0,
			"bar = <name> [<name> ...]", false, true },
	// The launcher's menu: the rows its list shows, the height of their pictures
	// (0: the row's line), and the names it puts at the top while the field is
	// empty — the bar's kind of name, in the bar's order, so a session that fixed
	// a bar has the same list in the menu without repeating which programs it
	// uses
	// The resolution a window's capture source renders at, as a fraction of the
	// window's size: the session's answer to a recorder that takes many windows
	// at once. 0 is the window's own size
	{ "capture_scale", KEY_FLOAT, offsetof(struct config, capture_scale), 0, 0,
			1, 0, 0, "capture_scale = <factor 0..1>", false, true },
	{ "menu_rows", KEY_INT, offsetof(struct config, menu_rows), 0, MENU_ROWS_MIN,
			MENU_ROWS_MAX, MENU_ROWS_DEFAULT, 0,
			"menu_rows = <rows 1..64>", false, true },
	{ "menu_icon", KEY_INT, offsetof(struct config, menu_icon), 0, MENU_ICON_MIN,
			MENU_ICON_MAX, MENU_ICON_DEFAULT, 0,
			"menu_icon = <px 0..96>", false, true },
	{ "menu_prefer", KEY_MENU_LIST, offsetof(struct config, menu_prefer), 0, 0, 0,
			0, 0, "menu_prefer = <name> [<name> ...]", false, true },
	{ "icon_size", KEY_INT, offsetof(struct config, icon_size), 0, 8, 96, 24, 0,
			"icon_size = <px 8..96>", false, true },
	{ "bar_place", KEY_BAR_PLACE, 0, 0, 0, 64, BAR_POSITION_BOTTOM, 60,
			"bar_place = <bottom|top|left|right|off> [<px 0..64> [<% 0..200>]]",
			false, true },
	// The two keys `bar_place` replaced. They still work — a file that has one
	// has a bar — and neither is written by the dump, so every value has one
	// spelling when the config is read back
	{ "bar_position", KEY_BAR_EDGE, offsetof(struct config, bar_position), 0, 0,
			0, BAR_POSITION_BOTTOM, 0,
			"bar_position = <bottom|top|left|right>", false, false },
	// The plate the icons are drawn on. Dark and nearly opaque, because a
	// launcher sits over a window; the alpha is the way to a plate that is only
	// a tint, and `00000020` is "the icons, and nothing around them"
	{ "bar_color", KEY_COLOR, offsetof(struct config, bar_color), 0, 0, 0,
			0xff1d2021, 0, "bar_color = <#RRGGBB[AA]>", false, true },
	// The margin around the plate that counts as the bar: the pointer in it is
	// on the bar, the window over it is a window over the bar. The plate is the
	// bar without it, so 0 is a bar a person has to hit exactly
	{ "bar_hover", KEY_BAR_HOVER, offsetof(struct config, bar_hover), 0, 0, 64,
			0, 0, "bar_hover = <px 0..64 around the plate>", false, false },
	// The bar answering the focus: one band of light across the plate, from one
	// end to the other, when the window with the focus changes. It is a scene
	// rect of the bar's own, so it costs no node and no layout — the plate and
	// the icons are where they were. 0 is a bar that says nothing about the
	// focus, which is what it said before this line existed
	{ "bar_focus_sweep", KEY_INT, offsetof(struct config, bar_focus_sweep), 0, 0,
			1000, 0, 0, "bar_focus_sweep = <ms 0..1000>", false, true },
	// The bar answering a press: the icon's picture drawn over itself, bigger
	// and fading, so the press is answered before the program has a window.
	// One node per icon, disabled between presses, so a bar nobody presses
	// draws nothing for it. 0 is a press that starts the program and says
	// nothing else, which is what it did before this line existed
	{ "bar_glow", KEY_INT, offsetof(struct config, bar_glow), 0, 0, 1000, 0, 0,
			"bar_glow = <ms 0..1000>", false, true },
	// The infobar: the second bar, at the top or the bottom, with the
	// workspace dots and the modules. A line of its own turns it on, `off` and
	// no line are the same answer, and it is independent of the launchbar
	{ "infobar", KEY_INFOBAR, offsetof(struct config, infobar_position), 0, 0,
			64, BAR_POSITION_TOP, 0,
			"infobar = <top|bottom|off> [<px 0..64 around the edge>]", false, true },
	// Whether the plate takes its own thickness off the area the windows get:
	// `icon_size` plus padding, from the edge the plate is on, so a tiled window
	// stops beside the bar instead of under it. A bar with a strip is not one of
	// these — it comes and goes, and a tiling that moves with the pointer is not
	// an option — so the line reserves nothing there
	{ "infobar_space", KEY_BOOL, offsetof(struct config, infobar_space), 0, 0, 1,
			0, 0, "infobar_space = <0|1>", false, true },
	{ "infobar_color", KEY_COLOR, offsetof(struct config, infobar_color), 0, 0, 0,
			0xff1d2021, 0, "infobar_color = <#RRGGBB[AA]>", false, true },
	// The infobar's modules: a command run on a clock, its last line of output
	// drawn in a slot. The line is a shell line and not a program plus
	// arguments — a module that needs a pipeline is the same kind of line a
	// binding is — and the slot's width is its own, because a clock whose
	// numbers change width must not move the rest of the bar
	{ "infobar_module", KEY_INFO_MODULE, offsetof(struct config, infobar_module),
			0, 0, 0, 0, 0,
			"infobar_module = <name> <ms 100..600000> <px 0..1000, 0 for the line> <command>",
			false, true },
	// The module a press opens the calendar from: the name an `infobar_module`
	// line already has. A clock is a command, so which slot answers a press is
	// a line of the file rather than a kind of module
	{ "infobar_calendar", KEY_STRING, offsetof(struct config, infobar_calendar),
			sizeof(((struct config *)0)->infobar_calendar), 0, 0, 0, 0,
			"infobar_calendar = <module name>", false, true },
	{ "cursor_theme", KEY_STRING, offsetof(struct config, cursor_theme),
			sizeof(((struct config *)0)->cursor_theme), 0, 0, 0, 0,
			"cursor_theme = <name, a word>", false, true },
	{ "cursor_size", KEY_INT, offsetof(struct config, cursor_size), 0, 0, 256,
			24, 0, "cursor_size = <px 8..256>", false, true },
	// Autorepeat: the delay before the first repeat, and the rate after it. 25 Hz
	// after 600 ms is what this compositor has always done — the two numbers
	// were in `keyboard_create()` — and `repeat_rate = 0` is a keyboard that
	// repeats nothing
	{ "repeat_delay", KEY_INT, offsetof(struct config, repeat_delay), 0, 0,
			5000, 600, 0, "repeat_delay = <ms 0..5000>", false, true },
	{ "repeat_rate", KEY_INT, offsetof(struct config, repeat_rate), 0, 0, 1000,
			25, 0, "repeat_rate = <Hz 0..1000, 0 repeats nothing>", false, true },
	// The pointer's scroll, scaled: a wheel that scrolls too far, or a touchpad
	// that scrolls too little, is one number, and 1 is what libinput sent
	{ "scroll_speed", KEY_FLOAT, offsetof(struct config, scroll_speed), 0, 0, 20,
			1, 0, "scroll_speed = <factor 0..20>", false, true },
	// A scroll over a window takes it, the way a click does. Off: a wheel turned
	// over a window is a wheel turned *in* that window, and the keyboard moving
	// with it is a session that changes what it types into without a click
	{ "focus_on_scroll", KEY_BOOL, offsetof(struct config, focus_on_scroll), 0, 0,
			1, 0, 0, "focus_on_scroll = <0|1>", false, true },
	// Sloppy focus: the pointer entering a window gives it the keyboard, without
	// a click and without raising it. Off: a window moving under a pointer that
	// is passing over it is the session changing what it types into
	{ "sloppy_focus", KEY_BOOL, offsetof(struct config, sloppy_focus), 0, 0, 1, 0,
			0, "sloppy_focus = <0|1>", false, true },
	// The pointer device's own settings, through libinput: -1 is unset, which
	// keeps the device's default; tap-to-click and tap-and-drag apply only to
	// a touchpad (libinput refuses them on a mouse). `accel_speed` is -1..1,
	// 0 is libinput's neutral speed
	{ "tap_to_click", KEY_INT, offsetof(struct config, tap_to_click), 0, -1, 1,
			-1, 0, "tap_to_click = <0|1, -1 unset>", false, true },
	{ "tap_and_drag", KEY_INT, offsetof(struct config, tap_and_drag), 0, -1, 1,
			-1, 0, "tap_and_drag = <0|1, -1 unset>", false, true },
	{ "natural_scroll", KEY_INT, offsetof(struct config, natural_scroll), 0, -1,
			1, -1, 0, "natural_scroll = <0|1, -1 unset>", false, true },
	{ "left_handed", KEY_INT, offsetof(struct config, left_handed), 0, -1, 1,
			-1, 0, "left_handed = <0|1, -1 unset>", false, true },
	{ "accel_profile", KEY_ACCEL_PROFILE, offsetof(struct config, accel_profile),
			0, 0, 0, ACCEL_PROFILE_NONE, 0,
			"accel_profile = <adaptive|flat>", false, true },
	{ "accel_speed", KEY_FLOAT, offsetof(struct config, accel_speed), 0, -1, 1,
			0, 0, "accel_speed = <-1..1>", false, true },
	// How many workspaces the session has: the digits that show one and the
	// dots the infobar draws. `WORKSPACES` is the ceiling the arrays are sized
	// for and what a file that says nothing gets, which is dwl's row of digits.
	// A reload that lowers it takes the windows of the workspaces it drops with
	// it — `config_apply()` in src/config.c — and the names and layouts of those
	// workspaces keep their entries, so raising the number again gives them back
	{ "workspaces", KEY_INT, offsetof(struct config, workspaces), 0, 1,
			WORKSPACES, WORKSPACES, 0, "workspaces = <count 1..9>", false, true },
	{ "workspace", KEY_NAMES, offsetof(struct config, names), 0, 0, 0, 0, 0,
			"workspace <1..9> = <name>", true, true },
	{ "mod", KEY_MODIFIERS, offsetof(struct config, mod_key), 0, 0, 0,
			WLR_MODIFIER_LOGO, 0,
			"mod = <super|alt|ctrl|shift>, one or more", false, true },
	// The other drag, a chord of its own: this one moves or resizes a floating
	// window (and takes a tile out of the layout). No line is `mod` and Shift,
	// which is what keeps the two apart without a file having to say so
	{ "drag_float_mod", KEY_MODIFIERS,
			offsetof(struct config, drag_float_mod), 0, 0, 0, 0, 0,
			"drag_float_mod = <super|alt|ctrl|shift>, one or more; no line is "
			"`mod` and Shift", false, true },
	{ "bind", KEY_BIND, 0, 0, 0, 0, 0, 0, "bind[<chord>] = <action>", false,
			true },
	// The compiled keys are what a file that says nothing about keys gets. A
	// person who writes their own table says `default_binds = 0` and the keys
	// are the lines of the file: `alt+f` does nothing unless a line gives it a
	// meaning, which is what makes a table that can be read whole
	{ "default_binds", KEY_BOOL, offsetof(struct config, default_binds), 0, 0,
			1, 1, 0, "default_binds = <0|1>", false, true },
	// A floating window above the tiled ones without the focus: off, because the
	// focus is what the stack follows and a dialog that covers the window you
	// just clicked into is a dialog you have to move
	{ "float_ontop", KEY_BOOL, offsetof(struct config, float_ontop), 0, 0, 1,
			0, 0, "float_ontop = <0|1>", false, true },
	{ "blur", KEY_BLUR, offsetof(struct config, blur_passes),
			offsetof(struct config, blur_radius), 0, 8, 0, 0,
			"blur = <passes 0..8> <radius 0..64>", false, true },
	// The blur's post-processing, not its thickness: `kawase` (the default) is
	// the chain alone, `win11` adds saturation, a tint and light noise (Acrylic;
	// with `blur_cache = 1` the cached wallpaper is Mica), `macos` adds more
	// saturation and a tint and no noise. Each preset's values live next to
	// effects_refresh() in src/effects.c
	{ "blur_style", KEY_BLUR_STYLE, offsetof(struct config, blur_style), 0,
			0, 0, BLUR_STYLE_KAWASE, 0,
			"blur_style = <kawase|win11|macos>", false, true },
	// The blur's kernel, not its thickness or its look: `kawase` (the default)
	// is the dual-Kawase chain, `box` resamples down and up plain and takes a
	// mean over three boxes each way at the deepest level, with the same reach
	{ "blur_kind", KEY_BLUR_KIND, offsetof(struct config, blur_kind), 0,
			0, 0, BLUR_KERNEL_KAWASE, 0,
			"blur_kind = <kawase|box>", false, true },
	{ "shadow", KEY_FLOAT, offsetof(struct config, shadow_sigma), 0, 0, 200,
			0, 0, "shadow = <sigma 0..200>", false, true },
	// The wobble of a dragged window: how far it may trail behind the pointer,
	// in px. Off (0) by default — a model that is never made costs nothing, and
	// the window is drawn as its box (see warp_begin() in src/effects.c)
	{ "warp", KEY_FLOAT, offsetof(struct config, warp_amplitude), 0, 0, 64,
			0, 0, "warp = <amplitude 0..64>", false, true },
	// The named spring sets and the three numbers they write. The preset row is
	// before the numeric rows so a dump reads back in the same order: the preset
	// writes the three numbers first, then a later line overrides them
	{ "warp_preset", KEY_WARP_PRESET,
			offsetof(struct config, warp_preset), 0, 0, 0,
			WARP_PRESET_DEFAULT, 0,
			"warp_preset = <default|cloth|gelatin|water|pudding|molasses|nitroglycerin>",
			false, true },
	{ "warp_stiffness", KEY_FLOAT,
			offsetof(struct config, warp_stiffness), 0, 0.1, 10, 8.0, 0,
			"warp_stiffness = <0.1..10>", false, true },
	{ "warp_drag", KEY_FLOAT, offsetof(struct config, warp_drag), 0, 0.1,
			10, 3.0, 0, "warp_drag = <0.1..10>", false, true },
	{ "warp_move_factor", KEY_FLOAT,
			offsetof(struct config, warp_move_factor), 0, 0.1, 4, 1.0, 0,
			"warp_move_factor = <0.1..4>", false, true },
	{ "warp_move_wobble", KEY_BOOL,
			offsetof(struct config, warp_move_wobble), 0, 0, 1, 1, 0,
			"warp_move_wobble = <0|1>", false, true },
	{ "warp_resize_wobble", KEY_BOOL,
			offsetof(struct config, warp_resize_wobble), 0, 0, 1, 1, 0,
			"warp_resize_wobble = <0|1>", false, true },
	// KWin averages each point's force and velocity with its 3x3 neighbours
	// before the step; off by default so the springs alone are the old feel
	{ "warp_smoothing", KEY_BOOL,
			offsetof(struct config, warp_smoothing), 0, 0, 1, 0, 0,
			"warp_smoothing = <0|1>", false, true },
	// The blur of a dragged window cannot follow the mesh that bends its box,
	// so it is painted away while the window is bent. 0 is the frame the motion
	// lands; anything else fades it, which is also what makes the edge of the
	// window a ramp instead of a cut
	{ "drag_fade", KEY_INT, offsetof(struct config, drag_fade), 0, 0, 1000, 0,
			0, "drag_fade = <ms 0..1000>", false, true },
	// While a window is dragged its blur is painted away and a translucent
	// window shows the sharp backdrop through it. With this on, the dragged
	// window's own alpha is lifted toward opaque at the same time (see
	// warp_opaque_set() in src/effects.c); off by default, so a translucent
	// window keeps its look
	{ "drag_opaque", KEY_BOOL, offsetof(struct config, drag_opaque), 0, 0, 1,
			0, 0, "drag_opaque = <0|1>", false, true },
	// With this on, the blurred backdrop is drawn through the drag's warp mesh
	// instead of being painted away: the blur bends with the window. Off by
	// default, so the blur keeps being painted away over drag_fade ms
	{ "drag_blur_mesh", KEY_BOOL, offsetof(struct config, drag_blur_mesh), 0, 0, 1,
			0, 0, "drag_blur_mesh = <0|1>", false, true },
	// A glow around the window: `glow` is its strength in percent (0 is off),
	// `glow_range` how far it reaches, `glow_power` the falloff exponent and
	// `glow_color` its colour. It is drawn in the shadow's ring pass
	{ "glow", KEY_INT, offsetof(struct config, glow), 0, 0, 100, 0, 0,
			"glow = <percent 0..100>", false, true },
	{ "glow_range", KEY_FLOAT, offsetof(struct config, glow_range), 0, 0, 200,
			0, 24, "glow_range = <px 0..200>", false, true },
	{ "glow_power", KEY_FLOAT, offsetof(struct config, glow_power), 0, 0, 16,
			0, 2, "glow_power = <exponent 0..16>", false, true },
	{ "glow_color", KEY_COLOR, offsetof(struct config, glow_color), 0, 0,
			0, 0xffffffff, 0, "glow_color = <#RRGGBB[AA]>", false, true },
	// The colour of the shadow, and the one it takes while its window has the
	// focus; blue is what this compositor has always drawn, and the pair is what
	// makes the focus readable without looking at the border
	{ "shadow_color", KEY_COLOR, offsetof(struct config, shadow_color), 0, 0,
			0, 0xff0000ff, 0, "shadow_color = <#RRGGBB[AA]>", false, true },
	{ "shadow_focus_color", KEY_COLOR,
			offsetof(struct config, shadow_focus_color), 0, 0, 0, 0xff0000ff, 0,
			"shadow_focus_color = <#RRGGBB[AA]>", false, true },
	// A shadow under a tiled window: on, because the ring and the shadow are what
	// say a window is a window and not a hole in the tiling. Off, the grid is
	// flat and only what floats has a shadow
	{ "shadow_tiled", KEY_BOOL, offsetof(struct config, shadow_tiled), 0, 0,
			1, 1, 0, "shadow_tiled = <0|1>", false, true },
	// ...and under a layer surface (a panel, a notification). Off: a bar is part
	// of the screen, and a shadow under it is a line of dirt along the edge
	{ "shadow_layers", KEY_BOOL, offsetof(struct config, shadow_layers), 0, 0,
			1, 0, 0, "shadow_layers = <0|1>", false, true },
	// A window at less than full strength: blended with whatever is under the
	// scene there, which is the wallpaper and not the window below it, because
	// nothing keeps a copy of the layers underneath
	{ "opacity", KEY_INT, offsetof(struct config, opacity), 0, 0, 100, 100, 0,
			"opacity = <percent 0..100, 100 is opaque>", false, true },
	// ...and whether the ring, the bar and the shadow go down with it. Off: a
	// bar at 40% is a bar that cannot be read, and a faint ring does not say
	// which window has the focus
	{ "opacity_effects", KEY_BOOL, offsetof(struct config, opacity_effects), 0, 0,
			1, 0, 0, "opacity_effects = <0|1>", false, true },
	// The theater mode: the windows without the focus are folded towards black,
	// so the one in use is the one that reads. The key bound to `theater`
	// toggles it; the file only says which way the session starts
	{ .name = "theater", .type = KEY_OPACITY_MODE,
		.offset = offsetof(struct config, opacity_mode),
		.offset2 = OPACITY_MODE_THEATER,
		.usage = "theater = <0|1>", .dumped = true },
	// ...or the other way of drawing them: see-through, blended with what is
	// under the scene. A line of both is read in order and the later one is the
	// mode — the same field, so there is nothing to resolve afterwards
	{ .name = "transparency", .type = KEY_OPACITY_MODE,
		.offset = offsetof(struct config, opacity_mode),
		.offset2 = OPACITY_MODE_TRANSPARENCY,
		.usage = "transparency = <0|1>", .dumped = true },
	// ...and how much of its own colour a window keeps in `theater`, in
	// percent: the rest goes to black. 100 is the mode doing nothing
	{ "theater_focus", KEY_INT, offsetof(struct config, theater_focus),
			0, 0, 100, 55, 0, "theater_focus = <percent 0..100>", false, true },
	// ...and how strong an unfocused window is drawn in `transparency`. 100,
	// the default, is the same as `opacity` and the mode does nothing
	{ "opacity_unfocused", KEY_INT, offsetof(struct config, opacity_unfocused),
			0, 0, 100, 100, 0, "opacity_unfocused = <percent 0..100>", false,
			true },
	{ "radius", KEY_RADIUS, offsetof(struct config, corner_radii), 0, 0, 200,
			0, 0, "radius = <px 0..200>", false, false },
	// The shape of those corners: a circle (the default), or a superellipse for
	// the corners a display has. It is a scene-wide parameter, like the blur's,
	// and the range stops at 12 because above it the shape is a square with the
	// corners cut — what the radius already looks like.
	{ "squircle", KEY_FLOAT, offsetof(struct config, squircle), 0, 0, 12, 0, 0,
			"squircle = <exponent 2..12, 0 = circle>", false, true },
	{ "corner_radii", KEY_RADII, offsetof(struct config, corner_radii), 0, 0,
			200, 0, 0,
			"corner_radii = <tl> <tr> <br> <bl>, each 0..200", false, true },
	// The vignette over the whole screen, drawn above the windows and below the
	// bars: the strength of the darkening, and the distances (in fractions of
	// the screen's half-size from its centre) where it starts and where it is
	// at full strength. 0 is off; `inner` and `outer` equal is a uniform dim,
	// and `outer` below `inner` is the hole of a spotlight.
	{ "vignette", KEY_VIGNETTE, offsetof(struct config, vignette), 0, 0, 1, 0, 0,
			"vignette = <strength 0..1> <inner 0..4> <outer 0..4>", false, true },
	// The colour of a window without the focus: the saturation, the brightness
	// and the contrast, each 1 for untouched (the default), so a session that
	// does not say the line draws the windows it always did.
	{ "filter_unfocused", KEY_COLOR_FILTER,
			offsetof(struct config, filter_unfocused), 0, 0, 4, 0, 0,
			"filter_unfocused = <saturation 0..4> <brightness 0..4> <contrast 0..4>",
			false, true },
	// Invert every window's colours (0 off, the default): the filter's contrast
	// is reflected around the middle grey, so the wallpaper, bars and menus keep
	// their colours and each window's own pixels are inverted. A rule's
	// `invert 0|1` overrides this for one window.
	{ "invert", KEY_BOOL, offsetof(struct config, invert), 0, 0, 1, 0, 0,
			"invert = <0|1>", false, true },
	// No gradient until the file asks for one; the stops under it are the two
	// colours the border already has, so a file that only says `gradient = 45`
	// gets the focus colour running into the resting one
	{ "gradient", KEY_GRADIENT, offsetof(struct config, gradient),
			offsetof(struct config, gradient_angle), 0, 360, 0, 45,
			"gradient = off|<degrees 0..360>", false, true },
	{ "gradient_from", KEY_COLOR, offsetof(struct config, gradient_from), 0,
			0, 0, 0xff005577, 0, "gradient_from = <#RRGGBB[AA]>", false, true },
	{ "focus_transition", KEY_FOCUS_TRANSITION,
			offsetof(struct config, focus_transition), 0, 0, 0, FOCUS_MIX, 0,
			"focus_transition = <mix|sweep>", false, true },
	{ "workspace_transition", KEY_WORKSPACE_TRANSITION,
			offsetof(struct config, workspace_transition), 0, 0, 0,
			WORKSPACE_SLIDE, 0,
			"workspace_transition = <slide|fade>", false, true },
	{ "window_transition", KEY_WINDOW_TRANSITION,
			offsetof(struct config, window_transition), 0, 0, 0,
			WINDOW_FADE, 0,
			"window_transition = <fade|zoom>", false, true },
	{ "gradient_to", KEY_COLOR, offsetof(struct config, gradient_to), 0, 0,
			0, 0xff444444, 0, "gradient_to = <#RRGGBB[AA]>", false, true },
	// The ring on a window that does not have the focus: the same grey the
	// gradient's resting stop has, because it is the colour the border already
	// had, and one colour is all this side of the focus needs
	{ "border_unfocused", KEY_COLOR, offsetof(struct config, border_unfocused), 0,
			0, 0, 0xff444444, 0, "border_unfocused = <#RRGGBB[AA]>", false,
			true },
	// What the ring goes around. `extents` is the default and what this
	// compositor has always done: the client's own CSD frame stays inside the
	// ring. `geometry` is for a client that insets its window inside a surface
	// carrying a shadow (GTK): the ring lands on the window and the shadow
	// spills outside it
	{ "frame", KEY_FRAME, offsetof(struct config, frame), 0, 0, 0,
			FRAME_EXTENTS, 0, "frame = <extents|geometry>", false, true },
	// Where `shot` writes. Empty is $HOME, which is where a screenshot that no
	// one configured lands without a home directory full of files: the name
	// carries the second it was taken
	{ "shot_dir", KEY_PATH, offsetof(struct config, shot_dir),
			sizeof(((struct config *)0)->shot_dir), 0, 0, 0, 0,
			"shot_dir = <path>", false, true },
	// dwl's default for a tiled window but off here: it changes what the
	// renderer samples, not what is drawn, and an effect that is on has to be
	// one the person asked for
	{ "blur_cache", KEY_BOOL, offsetof(struct config, blur_cache), 0, 0, 1,
			0, 0, "blur_cache = <0|1>", false, true },
	// The tile's arc is a spring with its own feel, not a longer or a shorter
	// slide: the animation's duration does not enter it. 0 is the slide of
	// always, 1 the arc of always, and 2..8 bounce that many times with each
	// bounce smaller than the last. `tile_spring_speed` scales the feel without
	// changing the number of bounces.
	{ "tile_spring", KEY_INT, offsetof(struct config, tile_spring), 0, 0, 8,
			0, 0, "tile_spring = <0..8>", false, true },
	{ "tile_spring_speed", KEY_FLOAT,
			offsetof(struct config, tile_spring_speed), 0, 0.1, 4, 1.0, 0,
			"tile_spring_speed = <0.1..4>", false, true },
	// A scene with nothing under the windows is black, and a shadow cannot be
	// measured on black: the default is the colour this compositor has always
	// had, and a file that names another colour, a checker, a gradient or a
	// picture is what a person wants instead
	{ "background", KEY_BACKGROUND, offsetof(struct config, background), 0, 0,
			0, 0xff00ff00, 0,
			"background = <#RRGGBB[AA]> | checker <cell 1..512> "
			"<#RRGGBB[AA]> <#RRGGBB[AA]> | gradient <degrees 0..360> "
			"<#RRGGBB[AA]> <#RRGGBB[AA]> | "
			"<cover|contain|stretch|tile> <picture>", false, true },
	{ "animations", KEY_ANIMATIONS, offsetof(struct config, animations_ms), 0, 0,
			10000, 0, 0, "animations = <ms 0..10000>, or animations[<open|close|"
			"slide|minimize|focus|bar>] = <ms>", true, true },
	// The first moments of the session: the windows that map before this many
	// milliseconds have passed appear at once, so the batch a session starts
	// does not fade in each one over the whole screen; 0 is no inhibit
	{ "startup_inhibit", KEY_INT, offsetof(struct config, startup_inhibit), 0, 0,
			5000, 400, 0, "startup_inhibit = <ms 0..5000>", false, true },
	{ "exec", KEY_EXEC, 0, 0, 0, 0, 0, 0,
			"exec = <command of at most 127 characters>", false, true },
	// The session's own clock: a command after N ms without a keystroke or a
	// click, and the screens off after N ms — the two things a person asks a
	// daemon like `swayidle` for, without the daemon and without a second
	// program to keep in step with the compositor's idea of activity
	{ "idle", KEY_IDLE, 0, 0, 0, 0, 0, 0,
			"idle = <ms 1..86400000> <command of at most 127 characters>",
			false, true },
	{ "idle_dpms", KEY_INT, offsetof(struct config, idle_dpms), 0, 0,
			86400000, 0, 0, "idle_dpms = <ms 0..86400000>", false, true },
	{ "monitor", KEY_MONITOR, 0, 0, 0, 0, 0, 0,
			"monitor = <output name> off, or <output name|\"<description>\"> "
			"<WxH>[@<Hz>] [scale <0.5..4>] "
			"[transform <normal|90|180|270|flipped...>] [pos <x>,<y>]", false,
			true },
	{ "rule", KEY_RULE, 0, 0, 0, 0, 0, 0,
			"rule = <app_id|*> \"<title|*>\" [float|tile] "
			"[workspace <n>] [sendfollow] [switchurgent] [titlebar <none|float|all>] "
			"[tiled_first] [inhibit_idle <visible|focus|always>] [follow] "
			"[exact] [size <WxH>] [pos <x> <y>|center] [blur <0|1>] "
			"[shadow <0|1>] [opacity <0..100>] [invert <0|1>] [sticky] "
			"[maximize|fullscreen] [spawn <command>]",
			false, true },
};

_Static_assert(sizeof(keys) / sizeof(keys[0]) <= CONFIG_KEY_MAX,
		"CONFIG_KEY_MAX is smaller than the key table: the dump's origin array "
		"would lose the last keys");

static int key_index(const struct key *key) {
	return (int)(key - keys);
}

static const struct key *key_find(const char *name) {
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (strcmp(keys[i].name, name) == 0) {
			return &keys[i];
		}
	}
	return NULL;
}

int config_key_line(const struct config *config, const char *name) {
	const struct key *key = key_find(name);
	if (key == NULL) {
		return 0;
	}
	return config->origin.line[key_index(key)];
}

/* The one value that is not a literal: a file with no `drag_float_mod` gets
 * `mod` and Shift, so that the two drags stay two wherever `mod` moves to. It
 * is written into the config and not resolved where the config is used,
 * because the dump writes the config back: a key written as nothing is a file
 * it could not be read from again. Read after the last line, so `mod` has
 * arrived. */
static void config_resolve(struct config *config) {
	if (config->drag_float_mod == 0) {
		config->drag_float_mod = config->mod_key | WLR_MODIFIER_SHIFT;
	}
}

void config_defaults(struct config *config) {
	// No `monitor` lines, no `exec`, no rules and no bindings of the file's:
	// every output draws, nothing starts, and every key is the compiled one
	memset(config, 0, sizeof(*config));

	// The defaults are the table's: a value is declared once, next to the range
	// that goes with it, and this loop is the only place they are written
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		const struct key *key = &keys[i];
		char *base = (char *)config;
		switch (key->type) {
		case KEY_INT:
			*(int *)(base + key->offset) = (int)key->def_a;
			break;
		case KEY_FLOAT:
			*(float *)(base + key->offset) = (float)key->def_a;
			break;
		case KEY_BOOL:
			*(bool *)(base + key->offset) = key->def_a != 0;
			break;
		case KEY_OPACITY_MODE:
			// Both keys name the one field, and neither is a mode on its own:
			// the file says which one, and the default is neither
			*(enum opacity_mode *)(base + key->offset) = OPACITY_MODE_NONE;
			break;
		case KEY_COLOR:
			*(uint32_t *)(base + key->offset) = (uint32_t)key->def_a;
			break;
		case KEY_MODIFIERS:
			*(uint32_t *)(base + key->offset) = (uint32_t)key->def_a;
			break;
		case KEY_NEW_WINDOW:
			*(enum new_window *)(base + key->offset) =
				(enum new_window)key->def_a;
			break;
		case KEY_PLACEMENT:
			*(enum placement *)(base + key->offset) =
				(enum placement)key->def_a;
			break;
		case KEY_OSD_POSITION:
			*(enum osd_position *)(base + key->offset) =
				(enum osd_position)key->def_a;
			break;
		case KEY_WARP_PRESET:
			*(enum warp_preset *)(base + key->offset) =
				(enum warp_preset)key->def_a;
			break;
		case KEY_BLUR_STYLE:
			*(enum blur_style *)(base + key->offset) =
				(enum blur_style)key->def_a;
			break;
		case KEY_BLUR_KIND:
			*(enum blur_kernel *)(base + key->offset) =
				(enum blur_kernel)key->def_a;
			break;
		case KEY_TITLEBAR:
			*(enum titlebar *)(base + key->offset) =
				(enum titlebar)key->def_a;
			break;
		case KEY_BAR_EDGE:
			*(enum bar_position *)(base + key->offset) =
				(enum bar_position)key->def_a;
			break;
		case KEY_BAR_PLACE:
			// No bar until a line says where it stands. The numbers are the
			// defaults a line that gives only the edge would get, so a dump of
			// the result reads the same as the file that produced it
			config->bar_shown = false;
			config->bar_hover = 0;
			config->bar_grow = (int)key->def_b;
			break;
		case KEY_BAR_HOVER:
			*(int *)(base + key->offset) = (int)key->def_a;
			break;
		case KEY_FRAME:
			*(enum frame_box *)(base + key->offset) =
				(enum frame_box)key->def_a;
			break;
		case KEY_ACCEL_PROFILE:
			*(enum accel_profile *)(base + key->offset) =
				(enum accel_profile)key->def_a;
			break;
		case KEY_FOCUS_TRANSITION:
			*(enum focus_transition *)(base + key->offset) =
				(enum focus_transition)key->def_a;
			break;
		case KEY_WORKSPACE_TRANSITION:
			*(enum workspace_transition *)(base + key->offset) =
				(enum workspace_transition)key->def_a;
			break;
		case KEY_WINDOW_TRANSITION:
			*(enum window_transition *)(base + key->offset) =
				(enum window_transition)key->def_a;
			break;
		case KEY_SNAP_ANIM:
			*(enum snap_anim *)(base + key->offset) =
				(enum snap_anim)key->def_a;
			break;
		case KEY_STRING:
		case KEY_FONT:
		case KEY_COMMAND:
		case KEY_SOUND:
			// Nothing: a string starts empty, and empty is "the file said
			// nothing", which is what the default is
			break;
		case KEY_LAYOUT:
			*(enum layout *)(base + key->offset) =
				(enum layout)key->def_a;
			// Every workspace starts where `layout` says: -1 is "this one has
			// no line of its own"
			for (int w = 0; w < WORKSPACES; w++) {
				config->workspace_layout[w] = -1;
			}
			break;
		case KEY_BLUR:
			*(int *)(base + key->offset) = (int)key->def_a;
			*(int *)(base + key->offset2) = (int)key->def_b;
			break;
		case KEY_RADII:
			*(struct fx_corner_radii *)(base + key->offset) =
				corner_radii_all((int)key->def_a);
			break;
		case KEY_VIGNETTE:
			// Zero is off: the rectangle is not drawn at all, so a frame with
			// this line at its default is the frame without the line
			*(struct fx_vignette *)(base + key->offset) = FX_VIGNETTE_NONE;
			break;
		case KEY_COLOR_FILTER:
			// All three at 1: the shader is told it has nothing to do
			*(struct fx_color_filter *)(base + key->offset) =
				FX_COLOR_FILTER_NONE;
			break;
		case KEY_GRADIENT:
			*(bool *)(base + key->offset) = key->def_a != 0;
			*(float *)(base + key->offset2) = (float)key->def_b;
			break;
		case KEY_BACKGROUND:
			config->background.kind = BACKGROUND_SOLID;
			config->background.a = (uint32_t)key->def_a;
			break;
		case KEY_RADIUS:
		case KEY_ANIMATIONS:
		case KEY_BAR_LIST:
		case KEY_MENU_LIST:
		case KEY_INFOBAR:
		case KEY_INFO_MODULE:
		case KEY_BIND:
		case KEY_EXEC:
		case KEY_IDLE:
		case KEY_MONITOR:
		case KEY_RULE:
		case KEY_NAMES:
		case KEY_PATH:
			// Nothing to write: the array starts empty, or the row is a
			// shorthand for a cell another row already set
			break;
		}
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
	// The window in use goes to a cell of the bar, and the key is the one left
	// of `m` for the maximize beside it
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod, .sym = XKB_KEY_n, .action = BIND_MINIMIZE };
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
	// The screenshot keys, on Print under `mod` like every other default: the
	// screen, and the window in front of it with the shift. A file that wants
	// them on other keys writes the lines — `bind shift+print = shot window` —
	// which is why the target is part of the action's vocabulary and not baked
	// into the keys
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod, .sym = XKB_KEY_Print, .action = BIND_SHOT,
		.arg = SHOT_SCREEN };
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod | WLR_MODIFIER_SHIFT, .sym = XKB_KEY_Print,
		.action = BIND_SHOT, .arg = SHOT_WINDOW };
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
	// The theater mode: Super+Shift+t, beside the three layouts on `t` and `m`
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod | WLR_MODIFIER_SHIFT, .sym = XKB_KEY_t,
		.action = BIND_THEATER };
	// ...and its other way on `o`, the key `opacity` would be on
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod | WLR_MODIFIER_SHIFT, .sym = XKB_KEY_o,
		.action = BIND_TRANSPARENCY };
	// The launcher's menu: `mod+d` counts the master windows, and the menu is the
	// one key that gets a person to a program in a session that has no bar and
	// nothing else of its own
	config->bindings[config->binding_count++] = (struct keybinding){
		.mods = mod | WLR_MODIFIER_SHIFT, .sym = XKB_KEY_d,
		.action = BIND_MENU };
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

	// The chord that is not in the table: `mod` and Shift, which is the pair
	// that leaves the layout's drag on `mod` alone
	config_resolve(config);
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
bool binding_shadowed(const struct keybinding *bindings, int count,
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
		{ "sendfollow", BIND_SEND_FOLLOW, 1 },
		{ "spawn", BIND_SPAWN, 2 },
		{ "fullscreen", BIND_FULLSCREEN, 0 },
		{ "maximize", BIND_MAXIMIZE, 0 },
		{ "minimize", BIND_MINIMIZE, 0 },
		{ "inhibit_idle", BIND_INHIBIT_IDLE, 0 },
		{ "zoom", BIND_ZOOM, 0 },
		{ "setmfact", BIND_SETMFACT, 3 },
		{ "incnmaster", BIND_INCNMASTER, 3 },
		{ "layout", BIND_LAYOUT, 4 },
	{ "shot", BIND_SHOT, 5 },		{ "theater", BIND_THEATER, 0 },
		{ "transparency", BIND_TRANSPARENCY, 0 },
		{ "menu", BIND_MENU, 0 },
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
		if (actions[i].argument == 5) {
			enum shot_target target;
			if (!shot_target_from_name(rest, &target)) {
				snprintf(err, errlen, "a shot is 'window' or 'screen'");
				return false;
			}
			binding->action = actions[i].action;
			binding->arg = (int)target;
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

/* "tile", "float", "monocle", "grid", "deck": the layout a name means. One
 * copy, because the config file, the `layout` action and the channel's command
 * all name it — and a table rather than a chain of comparisons because the
 * warning about a replaced `layout` binding needs the name that goes with the
 * number. A name missing here is a line the parser refuses as a whole. */
static const char *layout_names[] = {
	[LAYOUT_TILE] = "tile",
	[LAYOUT_FLOAT] = "float",
	[LAYOUT_MONOCLE] = "monocle",
	[LAYOUT_GRID] = "grid",
	[LAYOUT_DECK] = "deck",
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

static const char *const new_window_names[] = {
	[NEW_WINDOW_MASTER] = "master",
	[NEW_WINDOW_TOP] = "top",
	[NEW_WINDOW_BOTTOM] = "bottom",
};

static const char *const placement_names[] = {
	[PLACEMENT_CASCADE] = "cascade",
	[PLACEMENT_CURSOR] = "cursor",
	[PLACEMENT_CENTER] = "center",
	[PLACEMENT_AUTOMATIC] = "automatic",
};

static const char *const osd_position_names[] = {
	[OSD_POSITION_TOP_CENTER] = "top-center",
	[OSD_POSITION_TOP_LEFT] = "top-left",
	[OSD_POSITION_TOP_RIGHT] = "top-right",
	[OSD_POSITION_BOTTOM_LEFT] = "bottom-left",
	[OSD_POSITION_BOTTOM_CENTER] = "bottom-center",
	[OSD_POSITION_BOTTOM_RIGHT] = "bottom-right",
};

static const char *const warp_preset_names[] = {
	[WARP_PRESET_DEFAULT] = "default",
	[WARP_PRESET_CLOTH] = "cloth",
	[WARP_PRESET_GELATIN] = "gelatin",
	[WARP_PRESET_WATER] = "water",
	[WARP_PRESET_PUDDING] = "pudding",
	[WARP_PRESET_MOLASSES] = "molasses",
	[WARP_PRESET_NITROGLYCERIN] = "nitroglycerin",
};

/* The numbers a preset writes, in the model's units: the default is
 * (stiffness 8, drag 3, move 1), which is the model's own resting place. The
 * others are the KWin presets mapped onto the same ranges and checked to stay
 * stable in this model's 15 ms step. */
void warp_preset_values(enum warp_preset preset, float *stiffness,
		float *drag, float *move_factor) {
	switch (preset) {
	case WARP_PRESET_CLOTH:
		*stiffness = 8.5f;
		*drag = 7.5f;
		*move_factor = 1.5f;
		break;
	case WARP_PRESET_GELATIN:
		*stiffness = 9.5f;
		*drag = 1.5f;
		*move_factor = 1.4f;
		break;
	case WARP_PRESET_WATER:
		*stiffness = 1.1f;
		*drag = 1.65f;
		*move_factor = 1.5f;
		break;
	case WARP_PRESET_PUDDING:
		*stiffness = 5.3f;
		*drag = 1.0f;
		*move_factor = 0.8f;
		break;
	case WARP_PRESET_MOLASSES:
		*stiffness = 2.1f;
		*drag = 4.35f;
		*move_factor = 1.3f;
		break;
	case WARP_PRESET_NITROGLYCERIN:
		*stiffness = 10.0f;
		*drag = 0.6f;
		*move_factor = 1.4f;
		break;
	case WARP_PRESET_DEFAULT:
	default:
		*stiffness = 8.0f;
		*drag = 3.0f;
		*move_factor = 1.0f;
		break;
	}
}

static const char *const blur_style_names[] = {
	[BLUR_STYLE_KAWASE] = "kawase",
	[BLUR_STYLE_WIN11] = "win11",
	[BLUR_STYLE_MACOS] = "macos",
};

bool blur_style_from_name(const char *name, enum blur_style *style) {
	for (size_t i = 0; i < sizeof(blur_style_names)
			/ sizeof(blur_style_names[0]); i++) {
		if (strcmp(name, blur_style_names[i]) == 0) {
			*style = (enum blur_style)i;
			return true;
		}
	}
	return false;
}

const char *blur_style_to_name(enum blur_style style) {
	if (style < 0 || (size_t)style >= sizeof(blur_style_names)
			/ sizeof(blur_style_names[0])) {
		return "?";
	}
	return blur_style_names[style];
}

static const char *const blur_kind_names[] = {
	[BLUR_KERNEL_KAWASE] = "kawase",
	[BLUR_KERNEL_BOX] = "box",
};

bool blur_kind_from_name(const char *name, enum blur_kernel *kind) {
	for (size_t i = 0; i < sizeof(blur_kind_names)
			/ sizeof(blur_kind_names[0]); i++) {
		if (strcmp(name, blur_kind_names[i]) == 0) {
			*kind = (enum blur_kernel)i;
			return true;
		}
	}
	return false;
}

const char *blur_kind_to_name(enum blur_kernel kind) {
	if (kind < 0 || (size_t)kind >= sizeof(blur_kind_names)
			/ sizeof(blur_kind_names[0])) {
		return "?";
	}
	return blur_kind_names[kind];
}

static const char *const titlebar_names[] = {
	[TITLEBAR_FLOAT] = "float",
	[TITLEBAR_ALL] = "all",
	[TITLEBAR_NONE] = "none",
};

static const char *const rule_inhibit_names[] = {
	[RULE_INHIBIT_VISIBLE] = "visible",
	[RULE_INHIBIT_FOCUS] = "focus",
	[RULE_INHIBIT_ALWAYS] = "always",
};

/* The edge the launcher bar stands on. `bottom` is the default because a bar
 * that appears at the pointer's edge is the one a tiling session wants: the
 * tiled windows grow downwards, and the bar is over their last row */
static const char *const bar_position_names[] = {
	[BAR_POSITION_BOTTOM] = "bottom",
	[BAR_POSITION_TOP] = "top",
	[BAR_POSITION_LEFT] = "left",
	[BAR_POSITION_RIGHT] = "right",
};

static const char *const focus_transition_names[] = {
	[FOCUS_MIX] = "mix",
	[FOCUS_SWEEP] = "sweep",
};

static const char *const workspace_transition_names[] = {
	[WORKSPACE_SLIDE] = "slide",
	[WORKSPACE_FADE] = "fade",
};

static const char *const window_transition_names[] = {
	[WINDOW_FADE] = "fade",
	[WINDOW_ZOOM] = "zoom",
};

static const char *const frame_names[] = {
	[FRAME_EXTENTS] = "extents",
	[FRAME_GEOMETRY] = "geometry",
};

static const char *const snap_anim_names[] = {
	[SNAP_ANIM_OFF] = "off",
	[SNAP_ANIM_WELD] = "weld",
};

static bool snap_anim_from_name(const char *name, enum snap_anim *anim) {
	for (size_t i = 0; i < sizeof(snap_anim_names)
			/ sizeof(snap_anim_names[0]); i++) {
		if (strcmp(name, snap_anim_names[i]) == 0) {
			*anim = (enum snap_anim)i;
			return true;
		}
	}
	return false;
}

static const char *snap_anim_to_name(enum snap_anim anim) {
	if (anim < 0 || (size_t)anim >= sizeof(snap_anim_names)
			/ sizeof(snap_anim_names[0])) {
		return "?";
	}
	return snap_anim_names[anim];
}

static const char *const shot_target_names[] = {
	[SHOT_SCREEN] = "screen",
	[SHOT_WINDOW] = "window",
};

bool shot_target_from_name(const char *name, enum shot_target *target) {
	for (size_t i = 0;
			i < sizeof(shot_target_names) / sizeof(shot_target_names[0]); i++) {
		if (strcmp(name, shot_target_names[i]) == 0) {
			*target = (enum shot_target)i;
			return true;
		}
	}
	return false;
}

const char *shot_target_to_name(enum shot_target target) {
	if (target < 0
			|| (size_t)target >= sizeof(shot_target_names)
				/ sizeof(shot_target_names[0])) {
		return "?";
	}
	return shot_target_names[target];
}

bool focus_transition_from_name(const char *name,
		enum focus_transition *transition) {
	for (size_t i = 0; i < sizeof(focus_transition_names)
			/ sizeof(focus_transition_names[0]); i++) {
		if (strcmp(name, focus_transition_names[i]) == 0) {
			*transition = (enum focus_transition)i;
			return true;
		}
	}
	return false;
}

const char *focus_transition_to_name(enum focus_transition transition) {
	if (transition < 0 || (size_t)transition >= sizeof(focus_transition_names)
			/ sizeof(focus_transition_names[0])) {
		return "?";
	}
	return focus_transition_names[transition];
}

bool workspace_transition_from_name(const char *name,
		enum workspace_transition *transition) {
	for (size_t i = 0; i < sizeof(workspace_transition_names)
			/ sizeof(workspace_transition_names[0]); i++) {
		if (strcmp(name, workspace_transition_names[i]) == 0) {
			*transition = (enum workspace_transition)i;
			return true;
		}
	}
	return false;
}

const char *workspace_transition_to_name(enum workspace_transition transition) {
	if (transition < 0 || (size_t)transition >= sizeof(workspace_transition_names)
			/ sizeof(workspace_transition_names[0])) {
		return "?";
	}
	return workspace_transition_names[transition];
}

bool window_transition_from_name(const char *name,
		enum window_transition *transition) {
	for (size_t i = 0; i < sizeof(window_transition_names)
			/ sizeof(window_transition_names[0]); i++) {
		if (strcmp(name, window_transition_names[i]) == 0) {
			*transition = (enum window_transition)i;
			return true;
		}
	}
	return false;
}

const char *window_transition_to_name(enum window_transition transition) {
	if (transition < 0 || (size_t)transition >= sizeof(window_transition_names)
			/ sizeof(window_transition_names[0])) {
		return "?";
	}
	return window_transition_names[transition];
}

bool frame_from_name(const char *name, enum frame_box *frame) {
	for (size_t i = 0; i < sizeof(frame_names) / sizeof(frame_names[0]); i++) {
		if (strcmp(name, frame_names[i]) == 0) {
			*frame = (enum frame_box)i;
			return true;
		}
	}
	return false;
}

const char *frame_to_name(enum frame_box frame) {
	if (frame < 0
			|| (size_t)frame >= sizeof(frame_names) / sizeof(frame_names[0])) {
		return "?";
	}
	return frame_names[frame];
}

static const char *const accel_profile_names[] = {
	[ACCEL_PROFILE_NONE] = "default",
	[ACCEL_PROFILE_ADAPTIVE] = "adaptive",
	[ACCEL_PROFILE_FLAT] = "flat",
};

bool accel_profile_from_name(const char *name, enum accel_profile *profile) {
	for (size_t i = 0;
			i < sizeof(accel_profile_names) / sizeof(accel_profile_names[0]);
			i++) {
		if (accel_profile_names[i] != NULL
				&& strcmp(name, accel_profile_names[i]) == 0) {
			*profile = (enum accel_profile)i;
			return true;
		}
	}
	return false;
}

const char *accel_profile_to_name(enum accel_profile profile) {
	if (profile < 0
			|| (size_t)profile >= sizeof(accel_profile_names)
				/ sizeof(accel_profile_names[0])) {
		return "?";
	}
	return accel_profile_names[profile];
}

bool new_window_from_name(const char *name, enum new_window *place) {
	for (size_t i = 0;
			i < sizeof(new_window_names) / sizeof(new_window_names[0]); i++) {
		if (strcmp(name, new_window_names[i]) == 0) {
			*place = (enum new_window)i;
			return true;
		}
	}
	return false;
}

const char *new_window_to_name(enum new_window place) {
	if (place < 0
			|| (size_t)place >= sizeof(new_window_names)
				/ sizeof(new_window_names[0])) {
		return "?";
	}
	return new_window_names[place];
}

bool titlebar_from_name(const char *name, enum titlebar *titlebar) {
	for (size_t i = 0;
			i < sizeof(titlebar_names) / sizeof(titlebar_names[0]); i++) {
		if (titlebar_names[i] != NULL && strcmp(name, titlebar_names[i]) == 0) {
			*titlebar = (enum titlebar)i;
			return true;
		}
	}
	return false;
}

const char *titlebar_to_name(enum titlebar titlebar) {
	if (titlebar < 0
			|| (size_t)titlebar >= sizeof(titlebar_names)
				/ sizeof(titlebar_names[0])) {
		return "?";
	}
	return titlebar_names[titlebar];
}

bool rule_inhibit_from_name(const char *name, enum rule_inhibit *inhibit) {
	for (size_t i = 0;
			i < sizeof(rule_inhibit_names) / sizeof(rule_inhibit_names[0]);
			i++) {
		if (strcmp(name, rule_inhibit_names[i]) == 0) {
			*inhibit = (enum rule_inhibit)i;
			return true;
		}
	}
	return false;
}

const char *rule_inhibit_to_name(enum rule_inhibit inhibit) {
	if (inhibit < 0
			|| (size_t)inhibit >= sizeof(rule_inhibit_names)
				/ sizeof(rule_inhibit_names[0])) {
		return "?";
	}
	return rule_inhibit_names[inhibit];
}

bool bar_position_from_name(const char *name, enum bar_position *position) {
	for (size_t i = 0;
			i < sizeof(bar_position_names) / sizeof(bar_position_names[0]); i++) {
		if (strcmp(name, bar_position_names[i]) == 0) {
			*position = (enum bar_position)i;
			return true;
		}
	}
	return false;
}

const char *bar_position_to_name(enum bar_position position) {
	if (position < 0
			|| (size_t)position >= sizeof(bar_position_names)
				/ sizeof(bar_position_names[0])) {
		return "?";
	}
	return bar_position_names[position];
}

bool placement_from_name(const char *name, enum placement *placement) {
	for (size_t i = 0;
			i < sizeof(placement_names) / sizeof(placement_names[0]); i++) {
		if (strcmp(name, placement_names[i]) == 0) {
			*placement = (enum placement)i;
			return true;
		}
	}
	return false;
}

bool warp_preset_from_name(const char *name, enum warp_preset *preset) {
	for (size_t i = 0;
			i < sizeof(warp_preset_names) / sizeof(warp_preset_names[0]); i++) {
		if (strcmp(name, warp_preset_names[i]) == 0) {
			*preset = (enum warp_preset)i;
			return true;
		}
	}
	return false;
}

const char *warp_preset_to_name(enum warp_preset preset) {
	if (preset < 0
			|| (size_t)preset >= sizeof(warp_preset_names)
				/ sizeof(warp_preset_names[0])) {
		return "?";
	}
	return warp_preset_names[preset];
}

bool osd_position_from_name(const char *name, enum osd_position *position) {
	for (size_t i = 0; i < sizeof(osd_position_names)
			/ sizeof(osd_position_names[0]); i++) {
		if (strcmp(name, osd_position_names[i]) == 0) {
			*position = (enum osd_position)i;
			return true;
		}
	}
	return false;
}

const char *osd_position_to_name(enum osd_position position) {
	if (position < 0 || (size_t)position >= sizeof(osd_position_names)
			/ sizeof(osd_position_names[0])) {
		return "?";
	}
	return osd_position_names[position];
}

const char *placement_to_name(enum placement placement) {
	if (placement < 0
			|| (size_t)placement >= sizeof(placement_names)
				/ sizeof(placement_names[0])) {
		return "?";
	}
	return placement_names[placement];
}

const char *layout_to_name(enum layout layout) {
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
		case 5:
			snprintf(out, outlen, "%s %s", actions[i].name,
				shot_target_to_name((enum shot_target)binding->arg));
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
 * any case — `Super+Return` is how a chord is written in a bracket — and
 * nothing else. Named one by one rather than with a table because the names are
 * what a person types and the error has to repeat the one that was wrong. */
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
		if (strcasecmp(token, "super") == 0
				|| strcasecmp(token, "logo") == 0) {
			bit = WLR_MODIFIER_LOGO;
		} else if (strcasecmp(token, "alt") == 0) {
			bit = WLR_MODIFIER_ALT;
		} else if (strcasecmp(token, "ctrl") == 0
				|| strcasecmp(token, "control") == 0) {
			bit = WLR_MODIFIER_CTRL;
		} else if (strcasecmp(token, "shift") == 0) {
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

/* The four ways a picture meets the output, as the key writes them. `cover` is
 * also the default for a bare path, which is what a file written before this
 * existed means. */
static bool parse_fit(const char *word, enum background_fit *fit) {
	static const struct {
		const char *name;
		enum background_fit fit;
	} fits[] = {
		{ "cover", BACKGROUND_COVER },
		{ "contain", BACKGROUND_CONTAIN },
		{ "stretch", BACKGROUND_STRETCH },
		{ "tile", BACKGROUND_TILE },
	};
	for (size_t i = 0; i < sizeof(fits) / sizeof(fits[0]); i++) {
		if (strcmp(word, fits[i].name) == 0) {
			*fit = fits[i].fit;
			return true;
		}
	}
	return false;
}

/* A value that is a picture and not a typo: a path has a slash, or a picture's
 * extension (the ones the decoders take). Anything else that is not a colour is an
 * error — a mangled colour must not become a file name, and a file name that is
 * neither would be a background nobody can see either way. */
static bool looks_like_path(const char *value) {
	size_t len = strlen(value);
	if (strchr(value, '/') != NULL) {
		return true;
	}
	return (len > 4 && strcasecmp(value + len - 4, ".png") == 0)
		|| (len > 4 && strcasecmp(value + len - 4, ".jpg") == 0)
		|| (len > 5 && strcasecmp(value + len - 5, ".jpeg") == 0);
}

/* A colour as a person writes it, `#RRGGBB`, or `RRGGBB` like the control
 * channel's commands: the one number a backdrop, a gradient's stops and a
 * border's colour are written in. `#RRGGBBAA` — or `RRGGBBAA` — carries an alpha
 * too, and the alpha is the *last* two digits, the way CSS and every other file
 * a person has written says it; the number itself is kept as 0xAARRGGBB, since
 * that is the byte the renderer reads. Six digits are an opaque colour. */
static bool parse_color(const char *text, uint32_t *out) {
	const char *digits = *text == '#' ? text + 1 : text;
	size_t len = strlen(digits);
	if (len != 6 && len != 8) {
		return false;
	}
	char *end = NULL;
	unsigned long color = strtoul(digits, &end, 16);
	if (end == NULL || *end != '\0') {
		return false;
	}
	*out = len == 6 ? (uint32_t)color | 0xff000000
		: (uint32_t)((color & 0xff) << 24 | color >> 8);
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

/* Two rules that say the same thing are one rule: a script that appends its
 * line to the runtime rules file forever is one rule and not a growing list,
 * and a config file that repeats a line costs a slot it does not need. Every
 * field is compared on purpose: padding in the struct is not compared. */
bool rule_same(const struct rule *a, const struct rule *b) {
	return strcmp(a->app_id, b->app_id) == 0
		&& strcmp(a->title, b->title) == 0
		&& strcmp(a->spawn, b->spawn) == 0
		&& a->floating == b->floating
		&& a->workspace == b->workspace
		&& a->titlebar == b->titlebar
		&& a->tiled_first == b->tiled_first
		&& a->follow == b->follow
		&& a->sendfollow == b->sendfollow
		&& a->switch_urgent == b->switch_urgent
		&& a->exact == b->exact
		&& a->width == b->width
		&& a->height == b->height
		&& a->pos == b->pos
		&& a->x == b->x
		&& a->y == b->y
		&& a->blur == b->blur
		&& a->shadow == b->shadow
		&& a->opacity == b->opacity
		&& a->invert == b->invert
		&& a->sticky == b->sticky
		&& a->state == b->state
		&& a->inhibit == b->inhibit;
}

/* What the file says that does not stop it from being applied but is almost
 * certainly a mistake: a key bound on two lines, where the first one has no
 * effect. Collected while parsing and logged only once the whole file is taken,
 * so a file that is rejected does not report warnings about a config nobody has. */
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

/* A `background` value: a colour, a checker, a gradient, or a picture with how
 * it meets the output. One key for the four kinds, the kind written first; a
 * bare colour is the short form and anything else is a picture, because a path is
 * not a colour and the decode — not this parse — is what says whether it can be
 * read, so a file naming a picture the build cannot decode still applies. */
static bool background_setting_parse(const char *value,
		struct background_setting *setting, char *err, size_t errlen) {
	char word[32] = "";
	enum background_fit fit = BACKGROUND_COVER;
	int fields = sscanf(value, "%31s", word);
	if (fields == 1 && strcmp(word, "checker") == 0) {
		int cell = 0;
		uint32_t a = 0, b = 0;
		// The colours come in as words and go through parse_color(), not `%x`:
		// a colour is written `#RRGGBB` in the file and in the dump, and `%x`
		// stops at the `#` — the short form the channel takes was the only one
		// this line ever read
		char from[16] = "", to[16] = "", extra[8] = "";
		if (sscanf(value, "checker %d %15s %15s %7s", &cell, from, to,
				extra) == 3 && cell >= 1 && cell <= 512
				&& parse_color(from, &a) && parse_color(to, &b)) {
			setting->kind = BACKGROUND_CHECKER;
			setting->cell = cell;
			setting->a = a;
			setting->b = b;
			return true;
		}
		snprintf(err, errlen,
				"background = checker <cell 1..512> <#RRGGBB> <#RRGGBB>");
		return false;
	}
	if (fields == 1 && strcmp(word, "gradient") == 0) {
		float angle = 0.0f;
		char from[16] = "", to[16] = "", extra[8] = "";
		uint32_t a = 0, b = 0;
		if (sscanf(value, "gradient %f %15s %15s %7s", &angle, from, to,
				extra) == 3 && angle >= 0.0f && angle <= 360.0f
				&& parse_color(from, &a) && parse_color(to, &b)) {
			setting->kind = BACKGROUND_GRADIENT;
			setting->angle = angle;
			setting->a = a;
			setting->b = b;
			return true;
		}
		snprintf(err, errlen, "background = gradient <degrees 0..360> "
				"<#RRGGBB> <#RRGGBB>");
		return false;
	}
	if (fields == 1 && parse_fit(word, &fit)) {
		// A picture and how it meets the screen. The whole value after the word
		// is the path, so a picture with a space in its name is still a path
		const char *rest = value + strlen(word);
		while (*rest == ' ' || *rest == '\t') {
			rest++;
		}
		if (looks_like_path(rest) && strlen(rest) < PATH_MAX) {
			setting->kind = BACKGROUND_IMAGE;
			setting->fit = fit;
			snprintf(setting->path, sizeof(setting->path), "%s", rest);
			return true;
		}
		snprintf(err, errlen,
				"background = <cover|contain|stretch|tile> <picture>");
		return false;
	}
	uint32_t color = 0;
	if (*value != '\0' && parse_color(value, &color)) {
		setting->kind = BACKGROUND_SOLID;
		setting->a = color;
		return true;
	}
	if (looks_like_path(value) && strlen(value) < PATH_MAX) {
		setting->kind = BACKGROUND_IMAGE;
		setting->fit = BACKGROUND_COVER;
		snprintf(setting->path, sizeof(setting->path), "%s", value);
		return true;
	}
	snprintf(err, errlen, "%s", "background = <#RRGGBB> | checker <cell> "
			"<a> <b> | gradient <angle> <a> <b> | "
			"[cover|contain|stretch|tile] <picture>");
	return false;
}

/* One value into the cell its key names. The subkey is the chord or the number
 * of a map key, NULL for a plain one. False with `err` naming what the line
 * should look like: a map key's own parse (a binding's chord, an action) writes
 * its own message, because those have more ways to be wrong than a range. */
/* `WxH` or `WxH@Hz`, the mode a `monitor` line can start with. A whole number
 * of hertz: 59.94 is a refresh rate no config line here writes, and a size with
 * no rate keeps the rate the panel has for that size. */
static bool monitor_size_parse(const char *word, struct monitor_rule *rule) {
	char *end = NULL;

	rule->width = (int)strtol(word, &end, 10);
	if (end == word || (*end != 'x' && *end != 'X') || rule->width <= 0) {
		return false;
	}
	rule->height = (int)strtol(end + 1, &end, 10);
	if (rule->height <= 0) {
		return false;
	}
	if (*end == '@') {
		int refresh = (int)strtol(end + 1, &end, 10);
		if (refresh <= 0) {
			return false;
		}
		rule->refresh = refresh * 1000;
	}
	return *end == '\0';
}

static const char *const animation_names[ANIMATION_COUNT] = {
	[ANIMATION_OPEN] = "open",
	[ANIMATION_CLOSE] = "close",
	[ANIMATION_SLIDE] = "slide",
	[ANIMATION_MINIMIZE] = "minimize",
	[ANIMATION_FOCUS] = "focus",
	[ANIMATION_BAR] = "bar",
	[ANIMATION_SNAP] = "snap",
};

const char *config_animation_name(enum animation_kind kind) {
	if (kind < 0 || kind >= ANIMATION_COUNT) {
		return NULL;
	}
	return animation_names[kind];
}

int config_animation_kind(const char *name) {
	for (int i = 0; i < ANIMATION_COUNT; i++) {
		if (strcmp(animation_names[i], name) == 0) {
			return i;
		}
	}
	return -1;
}

/* A line of names, split on spaces: `bar` and `menu_prefer` are the same value in
 * two places, so they are the same parse. A list of ids, not a sentence: a space
 * separates two of them, so a name with a space in it cannot be written at all.
 * Empty is an empty list, which is the way a file that inherited one from an
 * include turns it off. A name is not looked up here — the files are the WM's
 * business, and this layer does not read them. `what` is the key's own name, for
 * an error that says which line the person has to look at. */
static bool names_parse(struct name_list *list, const char *value,
		const char *what, char *err, size_t errlen) {
	int count = 0;
	const char *word = value;
	for (;;) {
		while (*word == ' ' || *word == '\t') {
			word++;
		}
		if (*word == '\0') {
			break;
		}
		const char *end = word;
		while (*end != '\0' && *end != ' ' && *end != '\t') {
			end++;
		}
		size_t length = (size_t)(end - word);
		if (length >= BAR_NAME_MAX) {
			snprintf(err, errlen, "a name in `%s` is at most %d characters",
					what, BAR_NAME_MAX - 1);
			return false;
		}
		if (count >= BAR_ENTRIES) {
			snprintf(err, errlen, "`%s` holds at most %d names", what,
					BAR_ENTRIES);
			return false;
		}
		memcpy(list->name[count], word, length);
		list->name[count][length] = '\0';
		count++;
		word = end;
	}
	list->count = count;
	return true;
}

static bool key_set(const struct key *key, const char *subkey, const char *value,
		int line, struct config *config, struct warnings *warnings,
		char *err, size_t errlen) {
	char *base = (char *)config;

	switch (key->type) {
	case KEY_INT:
		if (parse_int(value, (int)key->min, (int)key->max,
				(int *)(base + key->offset))) {
			return true;
		}
		break;
	case KEY_FLOAT:
		if (parse_float(value, (float)key->min, (float)key->max,
				(float *)(base + key->offset))) {
			return true;
		}
		break;
	case KEY_BOOL: {
		int on = 0;
		if (parse_int(value, 0, 1, &on)) {
			*(bool *)(base + key->offset) = on != 0;
			return true;
		}
		break;
	}
	case KEY_OPACITY_MODE: {
		int on = 0;
		if (parse_int(value, 0, 1, &on)) {
			// What the key writes is the mode it names: the field holds the
			// answer, and the last line in the file is the one that wrote it
			*(enum opacity_mode *)(base + key->offset) = on != 0
				? (enum opacity_mode)key->offset2 : OPACITY_MODE_NONE;
			return true;
		}
		break;
	}
	case KEY_COLOR:
		if (parse_color(value, (uint32_t *)(base + key->offset))) {
			return true;
		}
		break;
	case KEY_MODIFIERS: {
		uint32_t mods = 0;
		if (!modifiers_parse(value, &mods, err, errlen)) {
			return false;
		}
		if (mods == 0) {
			break;
		}
		*(uint32_t *)(base + key->offset) = mods;
		return true;
	}
	case KEY_NEW_WINDOW: {
		enum new_window place;
		if (!new_window_from_name(value, &place)) {
			break;
		}
		*(enum new_window *)(base + key->offset) = place;
		return true;
	}
	case KEY_PLACEMENT: {
		enum placement placement;
		if (!placement_from_name(value, &placement)) {
			break;
		}
		*(enum placement *)(base + key->offset) = placement;
		return true;
	}
	case KEY_OSD_POSITION: {
		enum osd_position position;
		if (!osd_position_from_name(value, &position)) {
			break;
		}
		*(enum osd_position *)(base + key->offset) = position;
		return true;
	}
	case KEY_WARP_PRESET: {
		enum warp_preset preset;
		if (!warp_preset_from_name(value, &preset)) {
			break;
		}
		*(enum warp_preset *)(base + key->offset) = preset;
		warp_preset_values(preset, &config->warp_stiffness,
			&config->warp_drag, &config->warp_move_factor);
		return true;
	}
	case KEY_BLUR_STYLE: {
		enum blur_style style;
		if (!blur_style_from_name(value, &style)) {
			break;
		}
		*(enum blur_style *)(base + key->offset) = style;
		return true;
	}
	case KEY_BLUR_KIND: {
		enum blur_kernel kind;
		if (!blur_kind_from_name(value, &kind)) {
			break;
		}
		*(enum blur_kernel *)(base + key->offset) = kind;
		return true;
	}
	case KEY_TITLEBAR: {
		enum titlebar titlebar;
		if (!titlebar_from_name(value, &titlebar)) {
			break;
		}
		*(enum titlebar *)(base + key->offset) = titlebar;
		return true;
	}
	case KEY_BAR_LIST:
		return names_parse((struct name_list *)(base + key->offset), value,
				"bar", err, errlen);
	case KEY_MENU_LIST:
		return names_parse((struct name_list *)(base + key->offset), value,
				"menu_prefer", err, errlen);
	case KEY_INFOBAR: {
		// The edge, and then the strip if it is there: the px of the screen's
		// edge that bring a bar that is away back. `off` is a file that wants
		// no infobar, and names it rather than by omission
		char edge[16] = "", hover_text[16] = "", extra[16] = "";
		int fields = sscanf(value, "%15s %15s %15s", edge, hover_text, extra);
		if (fields < 1 || fields > 2) {
			break;
		}
		if (strcmp(edge, "off") == 0) {
			config->infobar_shown = false;
			return true;
		}
		enum bar_position position;
		if (!bar_position_from_name(edge, &position)) {
			break;
		}
		if (position == BAR_POSITION_LEFT
				|| position == BAR_POSITION_RIGHT) {
			snprintf(err, errlen, "the infobar is on `top` or `bottom`: a line "
					"of text does not fit across a vertical plate");
			return false;
		}
		int hover = 0;
		if (fields >= 2
				&& !parse_int(hover_text, 0, (int)key->max, &hover)) {
			break;
		}
		config->infobar_position = position;
		config->infobar_hover = hover;
		config->infobar_shown = true;
		return true;
	}
	case KEY_INFO_MODULE: {
		struct infobar_module_list *list =
			(struct infobar_module_list *)(base + key->offset);
		// Four parts, and the last is the rest of the line: a name, an
		// interval and a width are words, the command is not. A line with
		// nothing after the `=` is the list cleared, which is how a file that
		// inherited modules from an include has none
		const char *word = value;
		while (*word == ' ' || *word == '\t') {
			word++;
		}
		if (*word == '\0') {
			list->count = 0;
			return true;
		}
		const char *end = word;
		while (*end != '\0' && *end != ' ' && *end != '\t') {
			end++;
		}
		size_t length = (size_t)(end - word);
		if (length >= INFOBAR_MODULE_NAME_MAX) {
			snprintf(err, errlen, "a module name is at most %d characters",
					INFOBAR_MODULE_NAME_MAX - 1);
			return false;
		}
		if (list->count >= INFOBAR_MODULES) {
			snprintf(err, errlen, "the infobar holds at most %d modules",
					INFOBAR_MODULES);
			return false;
		}
		char name[INFOBAR_MODULE_NAME_MAX];
		memcpy(name, word, length);
		name[length] = '\0';
		const char *number = end;
		while (*number == ' ' || *number == '\t') {
			number++;
		}
		char *after = NULL;
		long interval = strtol(number, &after, 10);
		if (after == number || interval < INFOBAR_MODULE_MS_MIN
				|| interval > INFOBAR_MODULE_MS_MAX) {
			snprintf(err, errlen, "module %s: the interval is ms %d..%d",
					name, INFOBAR_MODULE_MS_MIN,
					INFOBAR_MODULE_MS_MAX);
			return false;
		}
		const char *pixels = after;
		while (*pixels == ' ' || *pixels == '\t') {
			pixels++;
		}
		char *after_width = NULL;
		long width = strtol(pixels, &after_width, 10);
		if (after_width == pixels || width < 0
				|| width > INFOBAR_MODULE_WIDTH_MAX) {
			snprintf(err, errlen, "module %s: the slot width is px 0..%d, 0 "
					"for the line's own", name,
					INFOBAR_MODULE_WIDTH_MAX);
			return false;
		}
		const char *command = after_width;
		while (*command == ' ' || *command == '\t') {
			command++;
		}
		if (*command == '\0') {
			snprintf(err, errlen, "module %s: no command after the width",
					name);
			return false;
		}
		if (strlen(command) >= INFOBAR_MODULE_COMMAND_MAX) {
			snprintf(err, errlen, "module %s: the command is at most %d characters",
					name, INFOBAR_MODULE_COMMAND_MAX - 1);
			return false;
		}
		struct infobar_module *module = &list->entry[list->count];
		snprintf(module->name, sizeof(module->name), "%s", name);
		module->interval = (int)interval;
		module->width = (int)width;
		snprintf(module->command, sizeof(module->command), "%s", command);
		list->count++;
		return true;
	}
	case KEY_BAR_EDGE: {
		enum bar_position position;
		if (!bar_position_from_name(value, &position)) {
			break;
		}
		*(enum bar_position *)(base + key->offset) = position;
		// A file that names an edge names a bar: this is the key before
		// `bar_place`, and the last line wins like everywhere else
		config->bar_shown = true;
		return true;
	}
	case KEY_BAR_HOVER: {
		int hover = 0;
		if (!parse_int(value, (int)key->min, (int)key->max, &hover)) {
			break;
		}
		*(int *)(base + key->offset) = hover;
		config->bar_shown = true;
		return true;
	}
	case KEY_BAR_PLACE: {
		// The edge, then the two numbers if they are there: the strip that
		// summons the bar while it is away, and how much an icon swells. `off`
		// is a file that wants no bar, and names it rather than by omission
		char edge[16] = "", hover_text[16] = "", grow_text[16] = "";
		char extra[16] = "";
		int fields = sscanf(value, "%15s %15s %15s %15s", edge, hover_text,
				grow_text, extra);
		if (fields < 1 || fields > 3) {
			break;
		}
		if (strcmp(edge, "off") == 0 || strcmp(edge, "none") == 0
				|| strcmp(edge, "0") == 0) {
			config->bar_shown = false;
			return true;
		}
		enum bar_position position;
		if (!bar_position_from_name(edge, &position)) {
			break;
		}
		int hover = 0;
		int grow = (int)key->def_b;
		if (fields >= 2 && !parse_int(hover_text, 0, (int)key->max, &hover)) {
			break;
		}
		// 200% is an icon three times its rest: past that the swell is the
		// plate and the pointers of two icons fighting
		if (fields >= 3 && !parse_int(grow_text, 0, 200, &grow)) {
			break;
		}
		config->bar_position = position;
		config->bar_hover = hover;
		config->bar_grow = grow;
		config->bar_shown = true;
		return true;
	}
	case KEY_FRAME: {
		enum frame_box frame;
		if (!frame_from_name(value, &frame)) {
			break;
		}
		*(enum frame_box *)(base + key->offset) = frame;
		return true;
	}
	case KEY_ACCEL_PROFILE: {
		enum accel_profile profile;
		if (!accel_profile_from_name(value, &profile)) {
			break;
		}
		*(enum accel_profile *)(base + key->offset) = profile;
		return true;
	}
	case KEY_FOCUS_TRANSITION: {
		enum focus_transition transition;
		if (!focus_transition_from_name(value, &transition)) {
			break;
		}
		*(enum focus_transition *)(base + key->offset) = transition;
		return true;
	}
	case KEY_WORKSPACE_TRANSITION: {
		enum workspace_transition transition;
		if (!workspace_transition_from_name(value, &transition)) {
			break;
		}
		*(enum workspace_transition *)(base + key->offset) = transition;
		return true;
	}
	case KEY_WINDOW_TRANSITION: {
		enum window_transition transition;
		if (!window_transition_from_name(value, &transition)) {
			break;
		}
		*(enum window_transition *)(base + key->offset) = transition;
		return true;
	}
	case KEY_SNAP_ANIM: {
		enum snap_anim anim;
		if (!snap_anim_from_name(value, &anim)) {
			break;
		}
		*(enum snap_anim *)(base + key->offset) = anim;
		return true;
	}
	case KEY_STRING: {
		// A name, not a sentence: the theme is a directory's name in the icon
		// theme's path, and a value with a space in it is a line written wrong
		size_t length = strlen(value);
		if (length == 0 || (size_t)key->offset2 <= length
				|| strchr(value, ' ') != NULL) {
			break;
		}
		snprintf((char *)(base + key->offset), key->offset2, "%s", value);
		return true;
	}
	case KEY_SOUND: {
		int index = 0;
		if (subkey == NULL || !parse_int(subkey, 0, 2, &index)) {
			break;
		}
		if (*value == '\0' || strlen(value) >= NOTIFY_SOUND_NAME) {
			break;
		}
		snprintf(config->notify_sound[index], NOTIFY_SOUND_NAME, "%s",
			value);
		return true;
	}
	case KEY_FONT:
	case KEY_COMMAND:
	case KEY_PATH: {
		// A path, a font pattern and a command line are the rest of the line,
		// spaces and all: `~/Pictures/wet shots` is a directory,
		// `DejaVu Sans Mono:size=12` is a font, and `pw-play -v 0.5` is a
		// program with an argument, not a line written wrong
		size_t length = strlen(value);
		if (length == 0 || (size_t)key->offset2 <= length) {
			break;
		}
		snprintf((char *)(base + key->offset), key->offset2, "%s", value);
		return true;
	}
	case KEY_LAYOUT: {
		enum layout layout;
		if (!layout_from_name(value, &layout)) {
			break;
		}
		if (subkey != NULL) {
			int index = 0;
			if (!parse_int(subkey, 1, WORKSPACES, &index)) {
				snprintf(err, errlen, "a workspace is a number 1..%d",
						WORKSPACES);
				return false;
			}
			config->workspace_layout[index - 1] = (int)layout;
			return true;
		}
		*(enum layout *)(base + key->offset) = layout;
		return true;
	}
	case KEY_NAMES: {
		int index = 0;
		if (subkey == NULL
				|| !parse_int(subkey, 1, WORKSPACES, &index)) {
			break;
		}
		if (*value == '\0' || strlen(value) >= WORKSPACE_NAME) {
			break;
		}
		snprintf(config->names[index - 1], WORKSPACE_NAME, "%s", value);
		return true;
	}
	case KEY_BLUR: {
		int passes = 0;
		int radius = 0;
		char extra[8] = "";
		if (sscanf(value, "%d %d %7s", &passes, &radius, extra) == 2
				&& passes >= (int)key->min && passes <= (int)key->max
				&& radius >= 0 && radius <= 64) {
			*(int *)(base + key->offset) = passes;
			*(int *)(base + key->offset2) = radius;
			return true;
		}
		break;
	}
	case KEY_ANIMATIONS: {
		int ms = 0;
		if (!parse_int(value, (int)key->min, (int)key->max, &ms)) {
			break;
		}
		if (subkey == NULL) {
			config->animations_ms = ms;
			return true;
		}
		int kind = config_animation_kind(subkey);
		if (kind < 0) {
			break;
		}
		config->animation_ms[kind] = ms;
		config->animation_set[kind] = true;
		return true;
	}
	case KEY_COLOR_FILTER: {
		float saturation = 0.0f, brightness = 0.0f, contrast = 0.0f;
		char extra[8] = "";
		if (sscanf(value, "%f %f %f %7s", &saturation, &brightness,
				&contrast, extra) != 3) {
			break;
		}
		if (!(saturation >= 0.0f && saturation <= 4.0f)
				|| !(brightness >= 0.0f && brightness <= 4.0f)
				|| !(contrast >= 0.0f && contrast <= 4.0f)) {
			break;
		}
		*(struct fx_color_filter *)(base + key->offset) =
			(struct fx_color_filter) {
				.saturation = saturation,
				.brightness = brightness,
				.contrast = contrast,
			};
		return true;
	}
	case KEY_VIGNETTE: {
		float strength = 0.0f, inner = 0.0f, outer = 0.0f;
		char extra[8] = "";
		if (sscanf(value, "%f %f %f %7s", &strength, &inner, &outer,
				extra) != 3) {
			break;
		}
		if (!(strength >= 0.0f && strength <= 1.0f)
				|| !(inner >= 0.0f && inner <= 4.0f)
				|| !(outer >= 0.0f && outer <= 4.0f)) {
			break;
		}
		*(struct fx_vignette *)(base + key->offset) = (struct fx_vignette) {
			.strength = strength,
			.inner = inner,
			.outer = outer,
		};
		return true;
	}
	case KEY_RADII: {
		int radii[4] = {0};
		char extra[8] = "";
		bool good = sscanf(value, "%d %d %d %d %7s", &radii[0], &radii[1],
				&radii[2], &radii[3], extra) == 4;
		for (int i = 0; good && i < 4; i++) {
			good = radii[i] >= 0 && radii[i] <= (int)key->max;
		}
		if (!good) {
			break;
		}
		*(struct fx_corner_radii *)(base + key->offset) =
			corner_radii_new(radii[0], radii[1], radii[2], radii[3]);
		return true;
	}
	case KEY_RADIUS: {
		int radius = 0;
		if (!parse_int(value, (int)key->min, (int)key->max, &radius)) {
			break;
		}
		*(struct fx_corner_radii *)(base + key->offset) =
			corner_radii_all(radius);
		return true;
	}
	case KEY_GRADIENT: {
		bool *on = (bool *)(base + key->offset);
		float *angle = (float *)(base + key->offset2);
		// `off` is what the default is; turning it off takes the angle back to
		// its default, so that a dump of the result reads the same as the file
		// that produced it
		if (strcmp(value, "off") == 0) {
			*on = false;
			*angle = (float)key->def_b;
			return true;
		}
		float degrees = 0.0f;
		if (!parse_float(value, (float)key->min, (float)key->max,
				&degrees)) {
			break;
		}
		*on = true;
		*angle = degrees;
		return true;
	}
	case KEY_BACKGROUND:
		return background_setting_parse(value, &config->background, err,
				errlen);
	case KEY_BIND: {
		struct keybinding binding = {0};
		if (!binding_parse(subkey, &binding, err, errlen)
				|| !action_parse(value, &binding, err, errlen)) {
			return false;
		}
		binding.line = line;
		const struct keybinding *replaced = binding_lookup(config, &binding);
		// Only a line replacing another line: a file that gives a default key
		// another action is doing what it is there for
		if (replaced != NULL && replaced->from_file) {
			char was[CONFIG_WARNING];
			binding_describe(replaced, was, sizeof(was));
			warn_add(warnings, "line %d: `%s` was already bound to `%s` on "
					"line %d, so that line has no effect", line, subkey,
					was, replaced->line);
		}
		return binding_put(config, &binding, err, errlen);
	}
	case KEY_EXEC:
		// A line each, so two programs are two lines and neither has to be
		// quoted; they run in the order the file gives them
		if (*value == '\0' || strlen(value) >= BINDING_COMMAND) {
			break;
		}
		if (config->autostart_count == MAX_AUTOSTART) {
			snprintf(err, errlen, "more than %d exec lines", MAX_AUTOSTART);
			return false;
		}
		snprintf(config->autostart[config->autostart_count++],
				BINDING_COMMAND, "%s", value);
		return true;
	case KEY_IDLE: {
		// `<ms> <command>`: the number first, because it is the part a typo
		// is caught in, and the rest of the line is the command unquoted —
		// `swaylock -f -c 000000` is what a person writes, not a word
		int timeout = 0, used = 0;
		if (sscanf(value, "%d%n", &timeout, &used) != 1
				|| timeout < 1 || timeout > 86400000) {
			break;
		}
		const char *command = value + used;
		while (*command == ' ' || *command == '\t') {
			command++;
		}
		if (*command == '\0' || strlen(command) >= BINDING_COMMAND) {
			break;
		}
		if (config->idle_count == MAX_IDLE_TIMERS) {
			snprintf(err, errlen, "more than %d idle lines", MAX_IDLE_TIMERS);
			return false;
		}
		struct idle_timer_config *timer =
			&config->idle[config->idle_count++];
		timer->timeout = timeout;
		snprintf(timer->command, BINDING_COMMAND, "%s", command);
		return true;
	}
	case KEY_MONITOR: {
		// `<name> off`: the panel that is on the other side of the room, and
		// the words are the ones the channel's `monitor` takes. `on` is what a
		// config file means when it says nothing, so writing it is an error that
		// says what the line should look like.
		//
		// Or `<name> [<WxH>[@<Hz>]] [scale <n>] [transform <t>]`: what the
		// screen is enabled with, which is the other half of a mode — without it
		// a session starts on the preferred mode and only `wlr-randr` can change
		// it, and only until the next restart. The line is the whole answer for
		// the screen it names: a scale it does not mention is 1, a transform it
		// does not mention is `normal`, which is what a screen that was never
		// touched already has — so a `reload` and a restart agree.
		// A quoted first word names the screen by what it says about itself —
		// `monitor = "U2720Q" 2560x1440` — because a connector's number is the
		// cable's: a dock, a rotated cable or another enumeration moves it. The
		// name is a piece of the description, matched without case. `off` stays
		// the connector's, because the set it goes into is a set of names.
		char name[MONITOR_NAME_MAX] = {0};
		int name_end = 0;
		bool by_description = false;
		if (value[0] == '"') {
			const char *close = strchr(value + 1, '"');
			if (close == NULL || close == value + 1
					|| (size_t)(close - (value + 1)) >= sizeof(name)) {
				break;
			}
			memcpy(name, value + 1, (size_t)(close - (value + 1)));
			name_end = (int)(close - value) + 1;
			by_description = true;
		} else if (sscanf(value, "%63s%n", name, &name_end) != 1) {
			break;
		}
		const char *cursor = value + name_end;

		char first[32] = {0};
		int step = 0;
		if (sscanf(cursor, " %31s%n", first, &step) != 1) {
			break;
		}
		if (strcmp(first, "off") == 0) {
			// Nothing after it: `off` is a whole statement, and a line that says
			// `off scale 2` is a mistake rather than two settings. It is also a
			// connector's word: the set of dark screens is a set of names, and a
			// quoted name has no connector to put in it
			if (cursor[step] != '\0' || by_description) {
				break;
			}
			// The set says no when it is full, or when the name would not fit —
			// a truncated name matches nothing, or the wrong output
			if (!monitor_names_set(&config->monitors_off, name, true)) {
				snprintf(err, errlen, "more than %d monitor lines",
						MONITOR_NAMES_MAX);
				return false;
			}
			return true;
		}

		struct monitor_rule rule = {0};
		rule.transform = -1;
		rule.by_description = by_description;
		snprintf(rule.name, sizeof(rule.name), "%s", name);
		// The first word is the mode when it looks like one; the rest are
		// `key value` pairs, and the mode may be left out entirely (a laptop
		// panel that only needs a scale)
		cursor += step;
		bool ok = true;
		if (strchr(first, 'x') != NULL || strchr(first, 'X') != NULL) {
			ok = monitor_size_parse(first, &rule);
		} else {
			// Not a mode: put it back, the loop below reads it as a key
			cursor -= step;
		}
		while (ok && *cursor != '\0') {
			char key[32] = {0}, argument[32] = {0};
			int pair = 0;
			if (sscanf(cursor, " %31s %31s%n", key, argument, &pair) != 2) {
				break;
			}
			cursor += pair;
			if (strcmp(key, "scale") == 0) {
				char *scale_end = NULL;
				rule.scale = strtod(argument, &scale_end);
				ok = scale_end != argument && *scale_end == '\0'
					&& rule.scale >= 0.5 && rule.scale <= 4.0;
			} else if (strcmp(key, "transform") == 0) {
				ok = monitor_transform_from_name(argument, &rule.transform);
			} else if (strcmp(key, "pos") == 0) {
				// `<x>,<y>`: the place in the layout, left to right and top to
				// bottom, and negative is a screen left of or above the first one
				int eaten = 0;
				ok = sscanf(argument, "%d,%d%n", &rule.x, &rule.y, &eaten) == 2
					&& (size_t)eaten == strlen(argument);
				rule.placed = ok;
			} else {
				ok = false;
			}
		}
		// A line that names nothing but the screen is a line with a typo in it,
		// and the error says what the line should look like
		if (!ok || (rule.width == 0 && rule.scale == 0 && rule.transform < 0
				&& !rule.placed)) {
			break;
		}
		if (!monitor_rules_set(&config->monitor_rules, &rule)) {
			snprintf(err, errlen, "more than %d monitor lines",
					MONITOR_RULES_MAX);
			return false;
		}
		return true;
	}
	case KEY_RULE: {
		// `<app_id|*> "<title|*>" [float|tile] [workspace <n>]`: the app_id is
		// one word (an app_id has no spaces), the title is quoted because a page
		// title is a sentence, and `*` is "anything" in either place. The
		// actions are words too, in the order a window goes through them
		char *tokens[32];
		int count = rule_split((char *)value, tokens, 32);
		if (count < 2) {
			break;
		}
		struct rule rule = {
			.floating = -1,
			.workspace = 0,
			.titlebar = -1,
			.pos = RULE_POS_NONE,
			.blur = -1,
			.shadow = -1,
			.opacity = -1,
			.invert = -1,
			.state = RULE_STATE_NONE,
			.inhibit = RULE_INHIBIT_NONE,
		};
		// A rule matches a substring, not a pattern: `/a|b/` is one app_id
		// that no window has, and a line that looks like a regular expression
		// is the mistake this warning is for
		if (strchr(tokens[0], '|') != NULL || tokens[0][0] == '/') {
			warn_add(warnings, "line %d: `rule = %s ...` has a pattern in "
				"the app id, which is a substring: `/a|b/` matches nothing",
				line, tokens[0]);
		}
		if (strcmp(tokens[0], "*") != 0) {
			if (strlen(tokens[0]) >= RULE_APP_ID) {
				break;
			}
			snprintf(rule.app_id, RULE_APP_ID, "%s", tokens[0]);
		}
		if (strcmp(tokens[1], "*") != 0) {
			if (strlen(tokens[1]) >= RULE_TITLE) {
				break;
			}
			snprintf(rule.title, RULE_TITLE, "%s", tokens[1]);
		}
		bool good = true;
		bool pos_given = false;
		bool center_given = false;
		for (int i = 2; good && i < count; i++) {
			if (strcmp(tokens[i], "float") == 0) {
				rule.floating = 1;
			} else if (strcmp(tokens[i], "tile") == 0) {
				rule.floating = 0;
			} else if (strcmp(tokens[i], "workspace") == 0
					&& i + 1 < count) {
				good = parse_int(tokens[++i], 1, WORKSPACES,
						&rule.workspace);
			} else if (strcmp(tokens[i], "titlebar") == 0
					&& i + 1 < count) {
				enum titlebar titlebar;
				good = titlebar_from_name(tokens[++i], &titlebar);
				rule.titlebar = titlebar;
			} else if (strcmp(tokens[i], "tiled_first") == 0) {
				rule.tiled_first = true;
			} else if (strcmp(tokens[i], "follow") == 0) {
				rule.follow = true;
			} else if (strcmp(tokens[i], "sendfollow") == 0) {
				rule.sendfollow = true;
			} else if (strcmp(tokens[i], "switchurgent") == 0) {
				rule.switch_urgent = true;
			} else if (strcmp(tokens[i], "exact") == 0) {
				rule.exact = true;
			} else if (strcmp(tokens[i], "size") == 0
					&& i + 1 < count) {
				char *arg = tokens[++i];
				char *x = strchr(arg, 'x');
				int w, h;
				if (x == NULL) {
					good = false;
					break;
				}
				*x = '\0';
				good = parse_int(arg, 1, 16384, &w)
					&& parse_int(x + 1, 1, 16384, &h);
				if (good) {
					rule.width = w;
					rule.height = h;
				}
			} else if (strcmp(tokens[i], "pos") == 0
					&& i + 2 < count) {
				pos_given = true;
				rule.pos = RULE_POS_ABSOLUTE;
				good = parse_int(tokens[++i], 0, 100000, &rule.x)
					&& parse_int(tokens[++i], 0, 100000, &rule.y);
			} else if (strcmp(tokens[i], "center") == 0) {
				center_given = true;
				rule.pos = RULE_POS_CENTER;
			} else if (strcmp(tokens[i], "blur") == 0
					&& i + 1 < count) {
				good = parse_int(tokens[++i], 0, 1, &rule.blur);
			} else if (strcmp(tokens[i], "shadow") == 0
					&& i + 1 < count) {
				good = parse_int(tokens[++i], 0, 1, &rule.shadow);
			} else if (strcmp(tokens[i], "opacity") == 0
					&& i + 1 < count) {
				good = parse_int(tokens[++i], 0, 100, &rule.opacity);
			} else if (strcmp(tokens[i], "invert") == 0
					&& i + 1 < count) {
				good = parse_int(tokens[++i], 0, 1, &rule.invert);
			} else if (strcmp(tokens[i], "sticky") == 0) {
				rule.sticky = true;
			} else if (strcmp(tokens[i], "maximize") == 0) {
				if (rule.state == RULE_STATE_FULLSCREEN) {
					good = false;
				}
				rule.state = RULE_STATE_MAXIMIZE;
			} else if (strcmp(tokens[i], "fullscreen") == 0) {
				if (rule.state == RULE_STATE_MAXIMIZE) {
					good = false;
				}
				rule.state = RULE_STATE_FULLSCREEN;
			} else if (strcmp(tokens[i], "inhibit_idle") == 0
					&& i + 1 < count) {
				good = rule_inhibit_from_name(tokens[++i],
						&rule.inhibit);
			} else if (strcmp(tokens[i], "spawn") == 0) {
				// The command is the rest of the line, joined back
				// with the spaces the split took: `spawn ~/bin/a b` is
				// one shell line, like a binding's. Nothing can
				// follow it, since the rest of the line is its
				size_t used = 0;
				for (int j = i + 1; j < count && good; j++) {
					size_t len = strlen(tokens[j]);
					if (used + len
							+ (used > 0 ? 1 : 0)
							>= BINDING_COMMAND) {
						good = false;
						break;
					}
					if (used > 0) {
						rule.spawn[used++] = ' ';
					}
					memcpy(rule.spawn + used,
						tokens[j], len);
					used += len;
					rule.spawn[used] = '\0';
				}
				if (rule.spawn[0] == '\0') {
					good = false;
				}
				i = count;
			} else {
				good = false;
			}
		}
		// Two answers to the same question, and no order that would make one
		// of them the sensible one: the file is refused and says so
		if (good && rule.tiled_first && rule.floating >= 0) {
			good = false;
		}
		// `sendfollow` says where to go with the window; without a workspace
		// there is nowhere to go
		if (good && rule.sendfollow && rule.workspace <= 0) {
			good = false;
		}
		if (good && pos_given && center_given) {
			good = false;
		}
		if (!good) {
			break;
		}
		// The same line twice is one rule, and it costs no slot
		for (int r = 0; r < config->rules_count; r++) {
			if (rule_same(&config->rules[r], &rule)) {
				return true;
			}
		}
		if (config->rules_count == MAX_RULES) {
			snprintf(err, errlen, "more than %d rule lines", MAX_RULES);
			return false;
		}
		config->rules[config->rules_count++] = rule;
		return true;
	}
	}
	snprintf(err, errlen, "%s", key->usage);
	return false;
}

/* The one place a namespace is written: a leading name that is not a key makes
 * the bracket a namespace, and the ones that are not this compositor's are
 * skipped whole, so one file can carry `WM[...]` and `BAR[...]` without a
 * collision and without either side having to know the other's keys. */
enum namespace_kind {
	NAMESPACE_OTHER,
	NAMESPACE_WM,
	NAMESPACE_NONE,
};

static void lower_copy(const char *text, char *out, size_t outlen) {
	size_t len = strlen(text);
	if (len >= outlen) {
		len = outlen - 1;
	}
	for (size_t i = 0; i <= len; i++) {
		out[i] = (char)tolower((unsigned char)text[i]);
	}
}

static enum namespace_kind namespace_of(const char *name) {
	char lower[32];
	lower_copy(name, lower, sizeof(lower));
	if (strcmp(lower, "wm") == 0) {
		return NAMESPACE_WM;
	}
	if (strcmp(lower, "wallpaper") == 0 || strcmp(lower, "bar") == 0) {
		return NAMESPACE_OTHER;
	}
	return NAMESPACE_NONE;
}

/* What a parse needs beside the config itself: the warnings the file is worth,
 * collected while it is read and reported only once it is taken */
struct parse_state {
	struct config *config;
	struct warnings *warnings;
};

/* One entry, from the syntax to the table: a namespace that is not this
 * compositor's is skipped whole, `WM[...]` is the same key as `[...]`, and what is
 * left is looked up and given its value. */
/* The slot a file's entries report: 0 is the file that was named, and every
 * fragment gets one of its own, so a line number in a dump is an address and not
 * half of one. The table is the include depth plus the named file, which is as
 * many paths as one parse can meet */
static int config_file_slot(struct config *config, const char *file) {
	if (file == NULL) {
		return 0;
	}
	for (int i = 0; i < config->origin_files; i++) {
		if (strcmp(config->origin_path[i], file) == 0) {
			return i;
		}
	}
	if (config->origin_files >= CONFIG_FILE_MAX) {
		return 0;
	}
	snprintf(config->origin_path[config->origin_files], CONFIG_FILE_PATH,
			"%.*s", CONFIG_FILE_PATH - 1, file);
	return config->origin_files++;
}

static bool config_entry_apply(struct conf_entry *entry, void *data, char *err,
		size_t errlen) {
	struct parse_state *state = data;
	struct config *config = state->config;
	char *key = entry->key;
	char *subkey = entry->subkey;
	if (subkey != NULL) {
		switch (namespace_of(key)) {
		case NAMESPACE_OTHER:
			// Another consumer's settings: not this parser's to judge
			return true;
		case NAMESPACE_WM:
			key = subkey;
			subkey = NULL;
			break;
		case NAMESPACE_NONE:
			break;
		}
	}

	const struct key *found = key_find(key);
	if (found == NULL) {
		snprintf(err, errlen, "unknown key '%s'", key);
		return false;
	}
	if (subkey != NULL && !found->indexed && found->type != KEY_BIND) {
		snprintf(err, errlen, "%s does not take a subkey", found->name);
		return false;
	}
	if (!key_set(found, subkey, entry->value, entry->number, config,
			state->warnings, err, errlen)) {
		return false;
	}
	config->origin.line[key_index(found)] = entry->number;
	config->origin.file[key_index(found)] =
			config_file_slot(config, entry->file);
	return true;
}

/* The lines a lenient parse could not read, out with the warnings: they are the
 * same kind of thing to a person — a line in the source that does nothing — and
 * one list is one thing to read. */
static void errors_to_warnings(const struct conf_errors *errors,
		struct warnings *warnings) {
	for (int i = 0; i < errors->count; i++) {
		warn_add(warnings, "%s", errors->text[i]);
	}
	if (errors->dropped > 0) {
		warn_add(warnings, "and %d more lines like it", errors->dropped);
	}
}

/* Reads the file into `config`, which comes in holding the defaults. A line that
 * does not read is a message in `warnings` and its key keeps the default: one
 * typo costs one line, not the file, and the rest of the file is still the file.
 * Returns false only when the named file cannot be opened — a config that is
 * there is always taken, whatever it says. `warnings` may be NULL, which keeps
 * the messages away from a caller that only wants the values. */
bool config_parse(const char *path, struct config *config, char *err,
		size_t errlen, struct warnings *warnings) {
	struct parse_state state = { .config = config, .warnings = warnings };
	// The named file takes the first slot before anything is read: it is the
	// file a person is looking at, and the first entry met is in a fragment
	char full[PATH_MAX];
	char resolved[CONFIG_FILE_PATH];
	if (realpath(path, full) == NULL) {
		snprintf(resolved, sizeof(resolved), "%.*s", CONFIG_FILE_PATH - 1, path);
	} else {
		snprintf(resolved, sizeof(resolved), "%.*s", CONFIG_FILE_PATH - 1, full);
	}
	config->origin_files = 0;
	config_file_slot(config, resolved);
	struct conf_errors errors = {0};
	if (!conf_parse_file_lenient(path, config_entry_apply, &state, &errors)) {
		snprintf(err, errlen, "cannot open %s", path);
		return false;
	}
	errors_to_warnings(&errors, warnings);
	config_resolve(config);
	return true;
}

/* The live settings file, read strictly: it is a whole state the compositor
 * dumped, so a file that does not parse is not a state to be half in — the
 * session keeps what is on screen until the file parses again. The config file
 * itself is the lenient read above: it is written by hand, and a typo there is a
 * line and not a session. */
bool config_parse_settings(const char *path, struct config *config, char *err,
		size_t errlen) {
	struct parse_state state = { .config = config, .warnings = NULL };
	char full[PATH_MAX];
	char resolved[CONFIG_FILE_PATH];
	if (realpath(path, full) == NULL) {
		snprintf(resolved, sizeof(resolved), "%.*s", CONFIG_FILE_PATH - 1, path);
	} else {
		snprintf(resolved, sizeof(resolved), "%.*s", CONFIG_FILE_PATH - 1, full);
	}
	config->origin_files = 0;
	config_file_slot(config, resolved);
	if (!conf_parse_file(path, config_entry_apply, &state, err, errlen)) {
		return false;
	}
	config_resolve(config);
	return true;
}

bool config_parse_text(const char *text, struct config *config, char *err,
		size_t errlen, struct warnings *warnings) {
	struct parse_state state = { .config = config, .warnings = warnings };
	struct conf_errors errors = {0};
	if (!conf_parse_text_lenient(text, false, config_entry_apply, &state,
			&errors)) {
		snprintf(err, errlen, "the entries do not parse");
		return false;
	}
	errors_to_warnings(&errors, warnings);
	config_resolve(config);
	return true;
}

void config_location_get(struct config_location *location) {
	location->inline_text = false;
	location->text[0] = '\0';
	const char *env = getenv("WET_CONFIG");
	if (env != NULL) {
		bool path = env[0] == '/' || env[0] == '.' || env[0] == '~'
			|| strchr(env, '=') == NULL;
		snprintf(location->text, sizeof(location->text), "%s", env);
		location->inline_text = *env != '\0' && !path;
		return;
	}
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if (xdg != NULL && *xdg != '\0') {
		snprintf(location->text, sizeof(location->text), "%s/wet/config",
				xdg);
	} else if (home != NULL && *home != '\0') {
		snprintf(location->text, sizeof(location->text),
				"%s/.config/wet/config", home);
	}
}

bool config_parse_location(const struct config_location *location,
		struct config *config, char *err, size_t errlen,
		struct warnings *warnings) {
	if (location->text[0] == '\0') {
		// Nothing to read is the defaults, not an error
		config_resolve(config);
		return true;
	}
	if (location->inline_text) {
		// `WET_CONFIG` on one line: a `;` ends an entry, which is the whole
		// difference from the file form
		struct parse_state state = { .config = config, .warnings = warnings };
		struct conf_errors errors = {0};
		if (!conf_parse_text_lenient(location->text, true,
				config_entry_apply, &state, &errors)) {
			snprintf(err, errlen, "the entries do not parse");
			return false;
		}
		errors_to_warnings(&errors, warnings);
		config_resolve(config);
		return true;
	}
	// A file that is not there is the defaults, not an error
	if (access(location->text, R_OK) != 0) {
		config_resolve(config);
		return true;
	}
	return config_parse(location->text, config, err, errlen, warnings);
}

/* ------------------------------------------------------------------------ *
 * The dump
 * ------------------------------------------------------------------------ */

/* The modifiers back in the words the file writes them in, in one canonical
 * order so that a dump of a dump is the same file. */
static void modifiers_name(uint32_t mods, char *out, size_t outlen) {
	static const struct {
		uint32_t bit;
		const char *name;
	} names[] = {
		{ WLR_MODIFIER_LOGO, "super" },
		{ WLR_MODIFIER_ALT, "alt" },
		{ WLR_MODIFIER_CTRL, "ctrl" },
		{ WLR_MODIFIER_SHIFT, "shift" },
	};
	out[0] = '\0';
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if ((mods & names[i].bit) == 0) {
			continue;
		}
		size_t used = strlen(out);
		snprintf(out + used, outlen - used, "%s%s", used > 0 ? "+" : "",
				names[i].name);
	}
}

static const char *fit_to_name(enum background_fit fit) {
	switch (fit) {
	case BACKGROUND_COVER:
		return "cover";
	case BACKGROUND_CONTAIN:
		return "contain";
	case BACKGROUND_STRETCH:
		return "stretch";
	case BACKGROUND_TILE:
		return "tile";
	}
	return "cover";
}

static void binding_chord(const struct keybinding *binding, char *out,
		size_t outlen) {
	char mods[64] = "";
	char key[64] = "";
	modifiers_name(binding->mods, mods, sizeof(mods));
	xkb_keysym_get_name(binding->sym, key, sizeof(key));
	// Lowercase, the way the file writes a key: `super+return`, not
	// `super+Return`
	for (size_t i = 0; key[i] != '\0'; i++) {
		key[i] = (char)tolower((unsigned char)key[i]);
	}
	if (mods[0] != '\0') {
		snprintf(out, outlen, "%s+%s", mods, key);
	} else {
		snprintf(out, outlen, "%s", key);
	}
}

/* The line each key was last written on, above it: a comment, so the dump parses
 * back, and the one thing that says where a value came from. */
static void dump_origin(FILE *out, const struct config *config,
		const struct key *key) {
	int line = config->origin.line[key_index(key)];
	if (line <= 0) {
		return;
	}
	// A line in a fragment is only an address with the file in front of it; a
	// line in the file the person named is the file they are looking at
	int file = config->origin.file[key_index(key)];
	if (file > 0 && file < config->origin_files) {
		fprintf(out, "# %s: line %d\n", config->origin_path[file], line);
	} else {
		fprintf(out, "# line %d\n", line);
	}
}

/* A list of names back as the line that wrote it: `bar = a b c`. An empty list
 * writes nothing — no `bar` line is no bar, and an empty line is not something a
 * person wrote */
static void dump_names(FILE *out, const struct config *config,
		const struct key *key) {
	const struct name_list *list = (const struct name_list *)(
		(const char *)config + key->offset);
	if (list->count == 0) {
		return;
	}
	dump_origin(out, config, key);
	fprintf(out, "%s =", key->name);
	for (int i = 0; i < list->count; i++) {
		fprintf(out, " %s", list->name[i]);
	}
	fprintf(out, "\n");
}

/* A colour back in the file's own syntax: six digits when it is opaque, eight
 * when it has an alpha, which is the order parse_color() reads. Almost every
 * line is the six-digit one. */
static void dump_color(FILE *out, uint32_t colour) {
	if ((colour >> 24) == 0xff) {
		fprintf(out, "#%06x", colour & 0xffffff);
	} else {
		fprintf(out, "#%06x%02x", colour & 0xffffff, colour >> 24);
	}
}

void config_dump(const struct config *config,
		const struct config_location *location, FILE *out) {
	fprintf(out, "# wet: the config as it is in effect\n");
	if (location != NULL) {
		const char *source = location->inline_text ? "$WET_CONFIG"
			: (location->text[0] != '\0' ? location->text
				: "none, the compiled defaults");
		fprintf(out, "# source: %s\n", source);
	}
	const char *base = (const char *)config;
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		const struct key *key = &keys[i];
		if (!key->dumped) {
			continue;
		}
		switch (key->type) {
		case KEY_INT:
			dump_origin(out, config, key);
			fprintf(out, "%s = %d\n", key->name,
					*(const int *)(base + key->offset));
			break;
		case KEY_FLOAT:
			dump_origin(out, config, key);
			fprintf(out, "%s = %g\n", key->name,
					(double)*(const float *)(base + key->offset));
			break;
		case KEY_BOOL:
			dump_origin(out, config, key);
			fprintf(out, "%s = %d\n", key->name,
					*(const bool *)(base + key->offset) ? 1 : 0);
			break;
		case KEY_OPACITY_MODE: {
			// One line for the mode that is in effect, under the name of the
			// key that names it, and nothing when there is no mode: a dump
			// of `theater = 0` and `transparency = 1` is the one line that
			// says what the session is doing
			enum opacity_mode mode =
				*(const enum opacity_mode *)(base + key->offset);
			if (mode == OPACITY_MODE_NONE
					|| mode != (enum opacity_mode)key->offset2) {
				break;
			}
			dump_origin(out, config, key);
			fprintf(out, "%s = 1\n", key->name);
			break;
		}
		case KEY_COLOR:
			dump_origin(out, config, key);
			fprintf(out, "%s = ", key->name);
			dump_color(out, *(const uint32_t *)(base + key->offset));
			fprintf(out, "\n");
			break;
		case KEY_MODIFIERS: {
			char mods[64] = "";
			modifiers_name(*(const uint32_t *)(base + key->offset), mods,
					sizeof(mods));
			dump_origin(out, config, key);
			fprintf(out, "%s = %s\n", key->name, mods);
			break;
		}
		case KEY_LAYOUT:
			dump_origin(out, config, key);
			fprintf(out, "layout = %s\n",
					layout_to_name(*(const enum layout *)
						(base + key->offset)));
			for (int w = 0; w < WORKSPACES; w++) {
				if (config->workspace_layout[w] < 0) {
					continue;
				}
				fprintf(out, "layout %d = %s\n", w + 1,
						layout_to_name((enum layout)
							config->workspace_layout[w]));
			}
			break;
		case KEY_NEW_WINDOW:
			dump_origin(out, config, key);
			fprintf(out, "%s = %s\n", key->name, new_window_to_name(
					*(const enum new_window *)(base + key->offset)));
			break;
		case KEY_BAR_EDGE:
		case KEY_BAR_HOVER:
			// The two keys `bar_place` replaced: the loop does not reach them,
			// and their values are written by `bar_place`'s own line
			break;
		case KEY_BAR_PLACE:
			// No bar is no line to write back: a dump read again is the same
			// compositor, and `bar_place = bottom 0 60` would turn one on
			if (!config->bar_shown) {
				break;
			}
			dump_origin(out, config, key);
			fprintf(out, "bar_place = %s %d %d\n",
					bar_position_to_name(config->bar_position),
					config->bar_hover, config->bar_grow);
			break;
		case KEY_BAR_LIST:
		case KEY_MENU_LIST:
			// No line is no bar and no preference, and an empty line is not a
			// line to write
			dump_names(out, config, key);
			break;
		case KEY_INFOBAR:
			// `off` is the absence of the line, so only a bar that is there is
			// written: a dump says what the file would have to say to get here
			if (!config->infobar_shown) {
				break;
			}
			dump_origin(out, config, key);
			// The strip is written only when there is one, so a file with
			// a plate that never moves is the line it always was
			if (config->infobar_hover > 0) {
				fprintf(out, "infobar = %s %d\n",
						bar_position_to_name(config->infobar_position),
						config->infobar_hover);
			} else {
				fprintf(out, "infobar = %s\n",
						bar_position_to_name(config->infobar_position));
			}
			break;
		case KEY_INFO_MODULE:
			if (config->infobar_module.count == 0) {
				break;
			}
			dump_origin(out, config, key);
			for (int m = 0; m < config->infobar_module.count; m++) {
				fprintf(out, "infobar_module = %s %d %d %s\n",
					config->infobar_module.entry[m].name,
					config->infobar_module.entry[m].interval,
					config->infobar_module.entry[m].width,
					config->infobar_module.entry[m].command);
			}
			break;
		case KEY_FRAME:
			dump_origin(out, config, key);
			fprintf(out, "%s = %s\n", key->name, frame_to_name(
					*(const enum frame_box *)(base + key->offset)));
			break;
		case KEY_ACCEL_PROFILE:
			dump_origin(out, config, key);
			fprintf(out, "%s = %s\n", key->name, accel_profile_to_name(
					*(const enum accel_profile *)(base + key->offset)));
			break;
		case KEY_PLACEMENT:
			dump_origin(out, config, key);
			fprintf(out, "%s = %s\n", key->name, placement_to_name(
					*(const enum placement *)(base + key->offset)));
			break;
		case KEY_OSD_POSITION:
			dump_origin(out, config, key);
			fprintf(out, "%s = %s\n", key->name, osd_position_to_name(
					*(const enum osd_position *)(base + key->offset)));
			break;
		case KEY_WARP_PRESET:
			dump_origin(out, config, key);
			fprintf(out, "%s = %s\n", key->name, warp_preset_to_name(
					*(const enum warp_preset *)(base + key->offset)));
			break;
		case KEY_BLUR_STYLE:
			dump_origin(out, config, key);
			fprintf(out, "%s = %s\n", key->name, blur_style_to_name(
					*(const enum blur_style *)(base + key->offset)));
			break;
		case KEY_BLUR_KIND:
			dump_origin(out, config, key);
			fprintf(out, "%s = %s\n", key->name, blur_kind_to_name(
					*(const enum blur_kernel *)(base + key->offset)));
			break;
		case KEY_FOCUS_TRANSITION:
			dump_origin(out, config, key);
			fprintf(out, "%s = %s\n", key->name, focus_transition_to_name(
					*(const enum focus_transition *)(base + key->offset)));
			break;
		case KEY_WORKSPACE_TRANSITION:
			dump_origin(out, config, key);
			fprintf(out, "%s = %s\n", key->name, workspace_transition_to_name(
					*(const enum workspace_transition *)(base + key->offset)));
			break;
		case KEY_WINDOW_TRANSITION:
			dump_origin(out, config, key);
			fprintf(out, "%s = %s\n", key->name, window_transition_to_name(
					*(const enum window_transition *)(base + key->offset)));
			break;
		case KEY_SNAP_ANIM:
			dump_origin(out, config, key);
			fprintf(out, "%s = %s\n", key->name, snap_anim_to_name(
					*(const enum snap_anim *)(base + key->offset)));
			break;
		case KEY_TITLEBAR:
			dump_origin(out, config, key);
			fprintf(out, "%s = %s\n", key->name, titlebar_to_name(
					*(const enum titlebar *)(base + key->offset)));
			break;
		case KEY_STRING:
		case KEY_FONT:
		case KEY_COMMAND:
		case KEY_PATH: {
			// Only when the file named one: an empty name is "nothing", and a
			// line that says nothing is not a line the dump has to write
			const char *text = base + key->offset;
			if (text[0] == '\0') {
				break;
			}
			dump_origin(out, config, key);
			fprintf(out, "%s = %s\n", key->name, text);
			break;
		}
		case KEY_NAMES:
			dump_origin(out, config, key);
			for (int w = 0; w < WORKSPACES; w++) {
				if (config->names[w][0] == '\0') {
					continue;
				}
				fprintf(out, "workspace %d = %s\n", w + 1,
						config->names[w]);
			}
			break;
		case KEY_SOUND:
			for (int urgency = 0; urgency < 3; urgency++) {
				if (config->notify_sound[urgency][0] == '\0') {
					continue;
				}
				dump_origin(out, config, key);
				fprintf(out, "notify_sound[%d] = %s\n", urgency,
						config->notify_sound[urgency]);
			}
			break;
		case KEY_BLUR:
			dump_origin(out, config, key);
			fprintf(out, "blur = %d %d\n",
					*(const int *)(base + key->offset),
					*(const int *)(base + key->offset2));
			break;
		case KEY_ANIMATIONS:
			dump_origin(out, config, key);
			fprintf(out, "animations = %d\n", config->animations_ms);
			// Only the ones the file set apart: the others follow the line above,
			// and writing them out would turn a dump into a file that sets every
			// animation apart from the one default it was written with
			for (int kind = 0; kind < ANIMATION_COUNT; kind++) {
				if (config->animation_set[kind]) {
					fprintf(out, "animations[%s] = %d\n",
							config_animation_name(kind),
							config->animation_ms[kind]);
				}
			}
			break;
		case KEY_RADII: {
			const struct fx_corner_radii *radii =
				(const struct fx_corner_radii *)(base + key->offset);
			dump_origin(out, config, key);
			fprintf(out, "corner_radii = %d %d %d %d\n",
					radii->top_left, radii->top_right,
					radii->bottom_right, radii->bottom_left);
			break;
		}
		case KEY_COLOR_FILTER: {
			const struct fx_color_filter *filter =
				(const struct fx_color_filter *)(base + key->offset);
			dump_origin(out, config, key);
			fprintf(out, "filter_unfocused = %g %g %g\n",
					(double)filter->saturation, (double)filter->brightness,
					(double)filter->contrast);
			break;
		}
		case KEY_VIGNETTE: {
			const struct fx_vignette *vignette =
				(const struct fx_vignette *)(base + key->offset);
			dump_origin(out, config, key);
			fprintf(out, "vignette = %g %g %g\n", (double)vignette->strength,
					(double)vignette->inner, (double)vignette->outer);
			break;
		}
		case KEY_GRADIENT:
			dump_origin(out, config, key);
			if (*(const bool *)(base + key->offset)) {
				fprintf(out, "gradient = %g\n",
						(double)*(const float *)
							(base + key->offset2));
			} else {
				fprintf(out, "gradient = off\n");
			}
			break;
		case KEY_BACKGROUND:
			dump_origin(out, config, key);
			switch (config->background.kind) {
			case BACKGROUND_SOLID:
				fprintf(out, "background = ");
				dump_color(out, config->background.a);
				fprintf(out, "\n");
				break;
			case BACKGROUND_CHECKER:
				fprintf(out, "background = checker %d ",
						config->background.cell);
				dump_color(out, config->background.a);
				fprintf(out, " ");
				dump_color(out, config->background.b);
				fprintf(out, "\n");
				break;
			case BACKGROUND_GRADIENT:
				fprintf(out, "background = gradient %g ",
						(double)config->background.angle);
				dump_color(out, config->background.a);
				fprintf(out, " ");
				dump_color(out, config->background.b);
				fprintf(out, "\n");
				break;
			case BACKGROUND_IMAGE:
				fprintf(out, "background = %s %s\n",
						fit_to_name(config->background.fit),
						config->background.path);
				break;
			}
			break;
		case KEY_BIND:
			// Only the lines the file wrote: the defaults are the compiled
			// table, and printing them would turn them into file bindings
			for (int b = 0; b < config->binding_count; b++) {
				const struct keybinding *binding =
					&config->bindings[b];
				if (!binding->from_file) {
					continue;
				}
				char chord[128] = "";
				char action[CONFIG_WARNING] = "";
				binding_chord(binding, chord, sizeof(chord));
				binding_describe(binding, action, sizeof(action));
				if (binding->line > 0) {
					fprintf(out, "# line %d\n", binding->line);
				}
				fprintf(out, "bind[%s] = %s\n", chord, action);
			}
			break;
		case KEY_EXEC:
			for (int e = 0; e < config->autostart_count; e++) {
				fprintf(out, "exec = %s\n", config->autostart[e]);
			}
			break;
		case KEY_IDLE:
			for (int t = 0; t < config->idle_count; t++) {
				fprintf(out, "idle = %d %s\n", config->idle[t].timeout,
						config->idle[t].command);
			}
			break;
		case KEY_MONITOR:
			for (int m = 0; m < config->monitors_off.count; m++) {
				fprintf(out, "monitor = %s off\n",
						config->monitors_off.names[m]);
			}
			for (int m = 0; m < config->monitor_rules.count; m++) {
				const struct monitor_rule *mode = &config->monitor_rules.list[m];
				if (mode->by_description) {
					fprintf(out, "monitor = \"%s\"", mode->name);
				} else {
					fprintf(out, "monitor = %s", mode->name);
				}
				if (mode->width > 0) {
					fprintf(out, " %dx%d", mode->width, mode->height);
				}
				if (mode->refresh > 0) {
					fprintf(out, "@%d", mode->refresh / 1000);
				}
				if (mode->scale > 0) {
					fprintf(out, " scale %g", mode->scale);
				}
				if (mode->transform >= 0) {
					fprintf(out, " transform %s",
							monitor_transform_name(mode->transform));
				}
				if (mode->placed) {
					fprintf(out, " pos %d,%d", mode->x, mode->y);
				}
				fprintf(out, "\n");
			}
			break;
		case KEY_RULE:
			for (int r = 0; r < config->rules_count; r++) {
				const struct rule *rule = &config->rules[r];
				fprintf(out, "rule = %s \"%s\"",
						rule->app_id[0] != '\0'
							? rule->app_id : "*",
						rule->title[0] != '\0'
							? rule->title : "*");
				if (rule->floating >= 0) {
					fprintf(out, " %s",
							rule->floating ? "float"
								: "tile");
				}
				if (rule->workspace > 0) {
					fprintf(out, " workspace %d",
							rule->workspace);
				}
				if (rule->sendfollow) {
					fprintf(out, " sendfollow");
				}
				if (rule->switch_urgent) {
					fprintf(out, " switchurgent");
				}
				if (rule->titlebar >= 0) {
					fprintf(out, " titlebar %s",
							titlebar_to_name(
									(enum titlebar)rule->titlebar));
				}
				if (rule->tiled_first) {
					fprintf(out, " tiled_first");
				}
				if (rule->follow) {
					fprintf(out, " follow");
				}
				if (rule->exact) {
					fprintf(out, " exact");
				}
				if (rule->width > 0 && rule->height > 0) {
					fprintf(out, " size %dx%d", rule->width,
							rule->height);
				}
				if (rule->pos == RULE_POS_ABSOLUTE) {
					fprintf(out, " pos %d %d", rule->x, rule->y);
				} else if (rule->pos == RULE_POS_CENTER) {
					fprintf(out, " center");
				}
				if (rule->blur >= 0) {
					fprintf(out, " blur %d", rule->blur);
				}
				if (rule->shadow >= 0) {
					fprintf(out, " shadow %d", rule->shadow);
				}
				if (rule->opacity >= 0) {
					fprintf(out, " opacity %d", rule->opacity);
				}
				if (rule->invert >= 0) {
					fprintf(out, " invert %d", rule->invert);
				}
				if (rule->sticky) {
					fprintf(out, " sticky");
				}
				if (rule->state == RULE_STATE_MAXIMIZE) {
					fprintf(out, " maximize");
				} else if (rule->state == RULE_STATE_FULLSCREEN) {
					fprintf(out, " fullscreen");
				}
				if (rule->inhibit != RULE_INHIBIT_NONE) {
					fprintf(out, " inhibit_idle %s",
							rule_inhibit_to_name(
									rule->inhibit));
				}
				// Last, because the rest of the line is its command
				if (rule->spawn[0] != '\0') {
					fprintf(out, " spawn %s", rule->spawn);
				}
				fprintf(out, "\n");
			}
			break;
		case KEY_RADIUS:
			// A shorthand for `corner_radii`, which is the row that prints
			break;
		}
	}
}
