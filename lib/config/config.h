/*
 * The config file: what a person changes without recompiling.
 *
 * This is the part of the config that is a transformation — text to `struct
 * config` — and nothing else. Applying the result to a running compositor
 * (`config_apply()`), reading the file again on `reload`, applying the live
 * settings file and logging the warnings stay in `src/config.c` — and the watch
 * on that file in `src/runtime.c`, next to the file it reads: they need `struct
 * wm`, and the
 * point of having this here is that the parse does not. `test/unit/config_test.c`
 * links only this library, so a file that names every key, a line that is wrong,
 * and a key bound twice are checked in milliseconds.
 *
 * It still names wlroots types (a binding's modifiers, the corner radii) and
 * xkbcommon's keysyms, because those are the vocabulary of the file: what it does
 * not name is the compositor.
 */

#ifndef WET_CONFIG_H
#define WET_CONFIG_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <xkbcommon/xkbcommon.h>

#include <wlr/types/fx/clipped_region.h>
#include <wlr/types/fx/color_filter.h>
#include <wlr/types/fx/vignette.h>
#include <wlr/types/wlr_keyboard.h>

#include "background.h"
#include "monitor.h"

// The border is a ring of opaque rects around a window, and a scenario can
// widen it with `border <px>`. It is one of the two knobs the cache's fill
// depends on: the ring is what an opaque node above the cache culls, so how
// wide it is decides how much of the backdrop the fill cannot find.
#define BORDER_WIDTH 4
/* The most workspaces a session can have, 1-based: the digits on the keyboard,
 * as dwl's tags 1..9 are, and the ceiling every workspace array here is sized
 * for. A file says fewer with `workspaces = 4`; the ones it keeps all exist from
 * the start — an empty one is an empty screen — so switching never has to create
 * anything */
#define WORKSPACES 9
/* A workspace has a number, and a name if the config gives it one: the number is
 * the key that shows it, the name is what a person calls it. */
#define WORKSPACE_NAME 32
/* A cursor theme's name, which is a directory's name in the icon theme's path */
#define CURSOR_THEME 64
/* What a key binding does. The actions are the whole vocabulary: the config file
 * picks a key for one, and the WM has no other use for a key. */
/* Where a window that maps joins the layout's order. The list the layout walks is
 * newest first, so its head is the master column and its tail the last row of the
 * stack: `master` is what this WM has always done, `top` puts the new window
 * first in the stack, `bottom` last. */
enum new_window {
	NEW_WINDOW_MASTER,
	NEW_WINDOW_TOP,
	NEW_WINDOW_BOTTOM,
};

/* Where a window that floats on its own appears: the cascade this WM has always
 * had (each one a step off the one before it), at the pointer, in the middle of
 * the screen, or in the emptiest place the layout can find. A dialog is not
 * any of these: it goes in the middle of its parent's screen and offsets from
 * the other dialogs, because the corner a cascade starts in is not where a
 * question goes */
enum placement {
	PLACEMENT_CASCADE,
	PLACEMENT_CURSOR,
	PLACEMENT_CENTER,
	PLACEMENT_AUTOMATIC,
};

/* Where the OSD plate sits on the pointer's output: its horizontal and vertical
 * edge (the middle of the top edge is the default, which is what it always
 * was). `osd_margin` is the gap from the edges it touches */
enum osd_position {
	OSD_POSITION_TOP_CENTER,
	OSD_POSITION_TOP_LEFT,
	OSD_POSITION_TOP_RIGHT,
	OSD_POSITION_BOTTOM_LEFT,
	OSD_POSITION_BOTTOM_CENTER,
	OSD_POSITION_BOTTOM_RIGHT,
};

/* The named sets of wobble springs: the model's defaults, and the KWin
 * wobbly-windows presets translated to this model's ranges. The preset writes
 * the three numbers (`warp_stiffness`, `warp_drag`, `warp_move_factor`) and a
 * later line of the file can override any one of them. */
enum warp_preset {
	WARP_PRESET_DEFAULT,
	WARP_PRESET_CLOTH,
	WARP_PRESET_GELATIN,
	WARP_PRESET_WATER,
	WARP_PRESET_PUDDING,
	WARP_PRESET_MOLASSES,
	WARP_PRESET_NITROGLYCERIN,
};

/* The look of the blur's post-processing: the plain dual-Kawase with no
 * post-processing (`kawase`, the default and what the compositor drew before
 * the line existed), Windows 11's Acrylic/Mica (more saturation, a tint and
 * light noise) and macOS's vibrancy (more saturation and a tint, no noise).
 * The chain's thickness (`blur = passes radius`) is a separate choice. */
enum blur_style {
	BLUR_STYLE_KAWASE,
	BLUR_STYLE_WIN11,
	BLUR_STYLE_MACOS,
};

/* Which kernel the blur chain runs (wlrain's enum blur_kind): `kawase`, the
 * default and the frame without this line, is the dual-Kawase chain; `box`
 * resamples down and up plain and runs three box passes each way at the
 * deepest level, with the same reach. The thickness (`blur = passes radius`)
 * is a separate choice. */
enum blur_kernel {
	BLUR_KERNEL_KAWASE,
	BLUR_KERNEL_BOX,
};

/* Where the WM draws a title bar of its own: on the floating windows only, which
 * is the default — a tiled window has no pixel to spare and nothing to drag it
 * by, a floating one has both — or on every window, or nowhere. `none` is the
 * frame this compositor had before there was a title bar at all: a border and
 * nothing else */
enum titlebar {
	TITLEBAR_FLOAT,
	TITLEBAR_ALL,
	TITLEBAR_NONE,
};

/* How a `rule` keeps the session's clock quiet, which is the question a video
 * player or a game answers for itself with `zwp_idle_inhibitor_v1` and which
 * every other client does not answer at all. `visible` is the window drawn on
 * the workspace on screen — the same predicate a client's own inhibitor is held
 * to, so a film behind another window is nobody's — `focus` is the window the
 * keys go to, and `always` is the app having a window anywhere, minimized or on
 * another workspace, which is the music player and the long build. None of the
 * three is written on the window at map: it is a question asked when the clock
 * would fire, because a workspace switch or a fullscreen changes the answer. */
enum rule_inhibit {
	RULE_INHIBIT_NONE = -1,
	RULE_INHIBIT_VISIBLE,
	RULE_INHIBIT_FOCUS,
	RULE_INHIBIT_ALWAYS,
};

/* The launcher bar: the most names it can hold, and the longest name. A name is
 * the id `lib/desktop` resolves — `firefox` is `firefox.desktop` — with the
 * length it takes an id in, which is why the list is a fixed array of them */
#define BAR_ENTRIES 16
#define BAR_NAME_MAX 128

/* Where the bar is drawn: an edge of the output. Its icons are centred along
 * that edge, and the plate is `icon_size` plus the bar's own padding thick */
enum bar_position {
	BAR_POSITION_BOTTOM,
	BAR_POSITION_TOP,
	BAR_POSITION_LEFT,
	BAR_POSITION_RIGHT,
};

/* A list of entry names, space-separated on one line: the launcher bar's icons
 * and the menu's preferred rows are the same kind of value — ids `lib/desktop`
 * resolves — so they are the same struct and the same parse */
struct name_list {
	int count;
	char name[BAR_ENTRIES][BAR_NAME_MAX];
};

/* The launcher's menu: how many rows the list shows, the height of a row's
 * picture, and the names it puts at the top while the field is empty. The rows
 * are one line each, so the plate is at most `menu_rows` of them plus the field's
 * own line; the row is as tall as the taller of its picture and its text, and
 * `menu_icon = 0` is the text's line — a picture exactly as tall as the name
 * beside it, which is what a menu without the line has */
#define MENU_ROWS_MIN 1
#define MENU_ROWS_MAX 64
#define MENU_ROWS_DEFAULT 8
#define MENU_ICON_MIN 0
#define MENU_ICON_MAX 96
#define MENU_ICON_DEFAULT 0

/* The infobar's modules: commands it runs on a clock, the last line of each
 * printed in its own slot. A module is a name (the slot's, for the log and the
 * dump), an interval in ms, a slot width in px (0: as wide as the line) and the
 * rest of the line as the command — `/bin/sh -c` takes it, so a pipeline or a
 * flag is the same line a shell would run */
#define INFOBAR_MODULES 8
/* The cells the infobar holds for the windows a workspace has taken off the
 * screen (a minimized window is a cell, one icon each). The ceiling is what a
 * plate holds and what `minimize` refuses past: a window with no cell would be a
 * window with no way back */
#define INFOBAR_TASKBAR 12
#define INFOBAR_MODULE_NAME_MAX 32
#define INFOBAR_MODULE_COMMAND_MAX 256
#define INFOBAR_MODULE_WIDTH_MAX 1000
/* The shortest and longest interval a line can ask for: 100 ms is the fastest a
 * bar can ask a command and still be a bar, and ten minutes is long enough for
 * anything a person would want on screen */
#define INFOBAR_MODULE_MS_MIN 100
#define INFOBAR_MODULE_MS_MAX 600000

struct infobar_module {
	char name[INFOBAR_MODULE_NAME_MAX];
	int interval;
	// The slot's width in px, 0 for the line's own: a clock whose numbers change
	// width must not move the rest of the bar
	int width;
	char command[INFOBAR_MODULE_COMMAND_MAX];
};

struct infobar_module_list {
	int count;
	struct infobar_module entry[INFOBAR_MODULES];
};

/* What the ring around a window goes around, and the two answers are two
 * different clients' shapes. `extents` is everything the client paints: a window
 * that draws its own title bar in subsurfaces above its buffer (foot, and every
 * client with a CSD frame) has the bar inside the ring, which is why this is the
 * default. A toolkit does the other way round — GTK insets its window inside a
 * surface carrying a shadow — and there the extents are the shadow, so the ring
 * lands a shadow's width away from the content with the backdrop showing
 * between. `geometry` puts the ring on the window the client says it is, and the
 * shadow outside it. A tiled window is framed by its tile either way: the tile
 * is what the layout promised. */
/* The animations `animations` is the duration of, in the order the dump writes
 * them. They are the places a ramp is started from: a window mapping, one
 * closing, one whose box the layout moves, the same box walk into (and out of)
 * the infobar's cell when a window is minimized, and one whose strength changes
 * with the focus (or with the theater mode) */
enum animation_kind {
	ANIMATION_OPEN,
	ANIMATION_CLOSE,
	ANIMATION_SLIDE,
	ANIMATION_MINIMIZE,
	ANIMATION_FOCUS,
	// The launcher bar sliding in and out at its edge
	ANIMATION_BAR,
	// The "weld" seam drawn where two windows stick together
	ANIMATION_SNAP,
	ANIMATION_COUNT,
};

/* The name a `animations[<name>]` line writes, or NULL for something else */
const char *config_animation_name(enum animation_kind kind);
// ...and the other way round, -1 for a name that is not one of them
int config_animation_kind(const char *name);

enum frame_box {
	FRAME_EXTENTS,
	FRAME_GEOMETRY,
};

/* A pointer device's acceleration profile: the device's own (NONE, the
 * default — the file says nothing), adaptive or flat. Translated to
 * libinput's own enum where the device is configured (src/wm.c). */
enum accel_profile {
	ACCEL_PROFILE_NONE = 0,
	ACCEL_PROFILE_ADAPTIVE,
	ACCEL_PROFILE_FLAT,
};

/* How the ring's colour gets from one window to another: mixed over the whole
 * frame (`mix`), or wiped across it by a front that runs left to right (`sweep`).
 * The duration is `animations[focus]` either way; a duration of 0 is the colour
 * changing at once, whatever this says */
enum focus_transition {
	FOCUS_MIX,
	FOCUS_SWEEP,
};

/* How a workspace switch moves from one workspace to the other: sliding the
 * windows sideways (`slide`, the default and what it always did) or dipping
 * both through black (`fade`, outgoing to black in the first half and the
 * incoming from black in the second). The duration is `animations[slide]`
 * either way; 0 turns the transition off whatever this says. */
enum workspace_transition {
	WORKSPACE_SLIDE,
	WORKSPACE_FADE,
};

/* What a window that maps or closes does: fade in or out of black (`fade`, the
 * default and what it always did) or zoom about its middle (`zoom`, the
 * renderer's built-in zoom, 12% magnified at the start of an open and at the
 * end of a close). The duration is `animations[open]` / `animations[close]`
 * either way; 0 turns the animation off whatever this says, and with it off
 * the frame is the one the window has with no animation at all. */
enum window_transition {
	WINDOW_FADE,
	WINDOW_ZOOM,
};

/* What a dragged window that sticks to another window draws along the shared
 * edge: nothing (`off`, the default) or the weld seam (`weld`). The clock is
 * `animations[snap]`, and 0 is no animation either way. */
enum snap_anim {
	SNAP_ANIM_OFF,
	SNAP_ANIM_WELD,
};

/* What a `shot` binding photographs: the whole screen the focused window is on,
 * or the focused window itself with its frame. */
enum shot_target {
	SHOT_SCREEN,
	SHOT_WINDOW,
};

enum binding_action {
	BIND_QUIT,
	BIND_CLOSE,
	BIND_SWAP,
	BIND_FLOAT,
	BIND_RELOAD,
	// arg: the workspace to show
	BIND_WORKSPACE,
	// arg: the workspace to send the focused window to
	BIND_SEND,
	// arg: the workspace to send the focused window to, and to follow it there
	BIND_SEND_FOLLOW,
	// command: what to run
	BIND_SPAWN,
	BIND_FULLSCREEN,
	BIND_MAXIMIZE,
	// The focused window goes off the screen and into a cell of the infobar
	BIND_MINIMIZE,
	// The idle inhibitor on, or off again: the same switch as the infobar's
	// dot, because a dot on a bar that may be off is not the only way to it
	BIND_INHIBIT_IDLE,
	BIND_SETMFACT,
	BIND_INCNMASTER,
	BIND_ZOOM,
	BIND_LAYOUT,
	// arg: what to photograph, an `enum shot_target`
	BIND_SHOT,
	BIND_THEATER,
	// The other way of drawing the windows without the focus: see-through, not
	// folded towards black. Both are one field, so one turns the other off
	BIND_TRANSPARENCY,
	// The launcher's menu: the plate with a field and the names of the desktop's
	// entries. Nothing runs here — a row does (src/menu.c)
	BIND_MENU,
};

/* How long a command a binding runs may be */
#define BINDING_COMMAND 128

/* How long the directory a screenshot is written to may be */
#define SHOT_DIR 256
/* A font pattern long enough for a family, a style and a size with a space in
 * it (`DejaVu Sans Mono:style=Bold:size=12`), which is the whole reason the key
 * is not KEY_STRING */
#define FONT_NAME 128

/* The modifiers a binding may name, and the only ones a lookup looks at: Caps
 * Lock is a lock and not something a key is written with, and a Num Lock that
 * changed what a binding meant would be a binding that works on one keyboard. */
#define KEYBINDING_MODIFIERS \
	(WLR_MODIFIER_SHIFT | WLR_MODIFIER_CTRL | WLR_MODIFIER_ALT | WLR_MODIFIER_LOGO)

/* One binding: some modifiers and a key, any combination in any order, none of
 * them for a bare key (a media key, say). The table is a plain array because it
 * is a few dozen entries and a linear scan is nothing. */
struct keybinding {
	uint32_t mods;
	xkb_keysym_t sym;
	enum binding_action action;
	int arg;
	// BIND_SPAWN's command line, run through /bin/sh
	char command[BINDING_COMMAND];
	// Named by the config file: it stays what it says when `mod` moves the
	// defaults to another key
	bool from_file;
	// The line it was written on, 0 for a default: what a warning about a key
	// bound twice has to name
	int line;
};

/* How many bindings a config file may have, the defaults included */
#define MAX_BINDINGS 64

/* How many programs a config file may ask to start with the compositor, and how
 * long one of their command lines may be */
#define MAX_AUTOSTART 16

// The rules in force at once — the config file's and the runtime rules file's
// together — and the room a match has to share with the longest app_id and
// title worth matching on (a browser's title is a page title, and a page title
// is a sentence). One bit per rule in `client->rules_matched`, so this cannot go
// past 32
#define MAX_RULES 32
#define RULE_APP_ID 64
#define RULE_TITLE 512
/* How the windows are placed. A scenario starts in FLOAT, which is what every
 * other scenario and the fixture rely on — the size the client asked for, one
 * cascade step per window; TILE is the master column and stack; MONOCLE gives
 * every window the whole area, so the one with the focus is the one you see;
 * GRID is equal cells, and DECK the master column beside a deck of cards (the
 * arithmetic of all four is under src/layout/). */
enum layout {
	LAYOUT_FLOAT,
	LAYOUT_TILE,
	LAYOUT_MONOCLE,
	LAYOUT_GRID,
	LAYOUT_DECK,
};
/* How many settings the key table declares. Only the parallel `origin` array
 * below is sized by it: the table is the count, and a row is one setting. */

/* How many `idle` lines a config file may have, and how long one of their
 * commands may be (the same room a binding's has: both go through /bin/sh) */
#define MAX_IDLE_TIMERS 8

/* One `idle = <ms> <command>` line: what runs when nothing has happened for
 * `timeout` ms, in the order the file gives them */
struct idle_timer_config {
	int timeout;
	char command[BINDING_COMMAND];
};

/* The two ways a window without the focus is drawn. `NONE` is the default: the
 * key that turns either one on is the line in the file */
enum opacity_mode {
	OPACITY_MODE_NONE = 0,
	// Drawn over black at `theater_focus`: quieter, and what is behind it stays
	// hidden
	OPACITY_MODE_THEATER,
	// Drawn at `opacity_unfocused`, blended with what is under the scene
	OPACITY_MODE_TRANSPARENCY,
};

/* How long a name in the sound theme may be: `message-new-instant` is the
 * longest the theme ships, and a path is not what this is */
#define NOTIFY_SOUND_NAME 64

#define CONFIG_KEY_MAX 160

/* The files a config was read from: the one that was named, and the fragments it
 * includes, in the order the parser met them. `origin.file` indexes this, and 0
 * is the named file — a key from it dumps its line without a name, because the
 * dump is that file's content and the name is the one the person typed */
#define CONFIG_FILE_MAX 9
#define CONFIG_FILE_PATH 512

/* Where each value came from: the line in the file or the entry in the env
 * string, and which file that line is in, 0 when nothing named it and the
 * compiled default stands. The dump prints it as a comment above the key, which
 * is how a person finds the line that put a value there. */
struct config_origin {
	int line[CONFIG_KEY_MAX];
	int file[CONFIG_KEY_MAX];
};

/* A config file, parsed: everything the file can set, and nothing else. It is
 * built from the defaults first, so a file only says what it changes. */
/* Where a rule puts a floating window: nowhere special, at `x`/`y` from the
 * usable area's top-left corner, or centred. */
enum rule_pos {
	RULE_POS_NONE,
	RULE_POS_ABSOLUTE,
	RULE_POS_CENTER,
};

/* The window state a rule asks for: none (the default), maximized or
 * fullscreen. The two are exclusive, like the window's own states. */
enum rule_state {
	RULE_STATE_NONE,
	RULE_STATE_MAXIMIZE,
	RULE_STATE_FULLSCREEN,
};

/* A rule from the config file: what a window has to say about itself to match,
 * and what to do with it when it does. An empty `app_id` or `title` matches
 * anything (the file writes `*`), `floating` -1, `workspace` 0, `titlebar` -1,
 * `width`/`height` 0, `pos` NONE, `state` NONE, `blur`/`shadow` -1 and
 * `opacity` -1 mean the rule says nothing about that; the rules are applied in
 * the order the file gives them and the last one that speaks wins, which for a
 * window on exactly one workspace is the only thing "the last one" can mean.
 *
 * By default a rule is **one-shot**: it applies once and a later rename does
 * not re-apply it. A rule with a title that has not matched yet still gets a
 * chance on a later title change — a browser maps with a placeholder name and
 * names its window a moment later — while the whole line is decided once both
 * halves are known (the wait for a title rule). `follow` makes that rule run
 * again on every title/app_id change; it applies when it matches and never
 * undoes a value when the title stops matching. `exact` makes the non-`*`
 * halves compare the whole string instead of finding a substring. */
struct rule {
	char app_id[RULE_APP_ID];
	char title[RULE_TITLE];
	int floating;
	int workspace;
	// -1 is "the file's `titlebar`", which is what a rule that says nothing
	// gets; the rest are the enum's values
	int titlebar;
	bool tiled_first;
	bool follow;
	// With `workspace <n>`: switch the view to that workspace when the rule
	// moves the window there (the `sendfollow` keybinding, as a rule)
	bool sendfollow;
	// An activation request (xdg-activation) for a window matching this rule
	// switches to its workspace and focuses it instead of only marking it
	// urgent (`switchurgent`)
	bool switch_urgent;
	bool exact;
	// Initial float geometry (`size WxH`, `pos X Y`, `center`); 0/NONE is
	// "the placement the file's `placement` asks for"
	int width;
	int height;
	enum rule_pos pos;
	int x;
	int y;
	// Per-window effects overrides: -1 inherits the file's value, 0 turns the
	// effect off, 1 turns it on (where the file has the effect enabled) and
	// `opacity` is a percentage 0..100
	int blur;
	int shadow;
	int opacity;
	// 0/1 overrides the file's `invert`; -1 inherits it
	int invert;
	// `sticky` pins the window to the infobar like the bar's pin button
	bool sticky;
	enum rule_state state;
	// `inhibit_idle <visible|focus|always>`, or NONE for a rule that says
	// nothing about the clock
	enum rule_inhibit inhibit;
	// `spawn <command>`: a script run once when the rule first matches a
	// window, with the client's id as its last argument. Empty is no command,
	// which is every rule that does not ask for one
	char spawn[BINDING_COMMAND];
};

/* Two rules that hold the same fields are the same rule (compared field by
 * field, so padding cannot make equal rules differ) */
bool rule_same(const struct rule *a, const struct rule *b);

struct config {
	int gaps;
	int out_gaps;
	int snap;
	// The distance at which a dragged float sticks to another window or the
	// work area's edge while moving or resizing; 0 is off, and the default
	int snap_window;
	// The seam animation when a dragged window sticks to another window
	enum snap_anim snap_anim;
	// The weld's colours: the hot core and the halo around it
	uint32_t weld_core;
	uint32_t weld_halo;
	// How the front crosses the seam: the number of jumps, and how much
	// the brightness flickers (0..100)
	int weld_segments;
	int weld_flicker;
	// How long the trail stays behind the front, in ms
	int weld_trail;
	// How many sparks each jump throws off the seam
	int weld_sparks;
	// How long the toast stays on screen, in ms. 0 is the effect switched off:
	// nothing is drawn and the message is only logged
	int notify_timeout;
	// How long the OSD (volume, brightness) stays on screen, in ms: its own
	// clock, not the toast's. 0 is the effect switched off
	int osd_timeout;
	// Where the OSD sits on the pointer's output, how far from its edges, and
	// its corners: -1 is the windows' `corner_radii` (what it always used), 0
	// is square corners and a positive number is the OSD's own radius
	enum osd_position osd_position;
	int osd_margin;
	int osd_radius;
	// The OSD's own colours: the plate, its letters, and the bar's two stops.
	// The bar is a gradient from the first to the second; the same colour for
	// both is the solid bar it always was
	uint32_t osd_color;
	uint32_t osd_text_color;
	uint32_t osd_bar_color;
	uint32_t osd_bar_end_color;
	// The plate and its letters, for an ordinary message and for one a client
	// marked as critical (`urgency = 2` on the bus): a colour with an alpha, so a
	// translucent plate is the last two digits
	uint32_t notify_color;
	uint32_t notify_text_color;
	uint32_t notify_critical_color;
	uint32_t notify_critical_text_color;
	// The icon on the plate, in device pixels: 0 is the effect off, as every
	// other 0 is
	int notify_icon_size;
	// The player `sound-file`/`sound-name` are handed to. Empty is the first one
	// that is installed (canberra-gtk-play, pw-play, paplay, aplay)
	// A command line now, not a program: `canberra-gtk-play -V 15` is a player
	// with an argument, and the line is split on spaces when it is run
	char notify_sound_command[PATH_MAX];
	// The sound a message plays when the client did not ask for one, per
	// urgency: a name in the freedesktop sound theme, or a file (`/` in it).
	// Empty is a silent message, which is the default
	char notify_sound[3][NOTIFY_SOUND_NAME];
	// The theme those icons come from. Empty is the desktop's own (GTK's
	// setting, then `hicolor`)
	char icon_theme[CURSOR_THEME];
	// The font the WM's own messages are drawn with, as an fcft/fontconfig
	// pattern. Empty is the one compiled in, which is what a file that says
	// nothing gets
	char font[FONT_NAME];
	// The toast's own font: empty is `font`, which is what a file that says
	// nothing about it gets. A message is read standing up, and a title bar is
	// read next to the window it names, so they are two sizes of one pattern
	// more often than they are two fonts
	char notify_font[FONT_NAME];
	// How many workspaces the session has: the digits a key shows and the dots
	// the infobar draws. 1..WORKSPACES, the arrays below being sized for the
	// ceiling; no line is all of them. A reload that lowers it takes the windows
	// of the workspaces it drops (see `config_apply()` in src/config.c)
	int workspaces;
	// The layout the file starts in; `layout tile` on the channel and a `layout`
	// binding change it at runtime
	enum layout layout;
	// A layout for one workspace, when the file says `layout 2 = monocle`, and -1
	// where it says nothing and `layout` decides
	int workspace_layout[WORKSPACES];
	char names[WORKSPACES][WORKSPACE_NAME];
	// The WM's own modifier: what the default bindings use and what a mouse drag
	// is gated on. Super unless the file says otherwise, and it never applies to
	// a binding the file names
	uint32_t mod_key;
	// The modifiers that say a drag is a floating window's: held with `mod`, they
	// take the window out of the layout on the press instead of reordering the
	// tiles. Shift unless the file says otherwise, and it must not be a key of
	// `mod`, or every drag would be the float one (the log says so)
	uint32_t drag_float_mod;
	struct keybinding bindings[MAX_BINDINGS];
	int binding_count;

	// The effects, as the control channel's commands set them. 0 everywhere is
	// "no effects": the nodes are destroyed, not drawn invisible
	int blur_passes;
	int blur_radius;
	// The blur's post-processing: see enum blur_style
	enum blur_style blur_style;
	// The blur's kernel: see enum blur_kernel
	enum blur_kernel blur_kind;
	float shadow_sigma;
	int border_width;
	// The floating window's border, when it differs from `border`'s: a float
	// may go without a frame (`float_border = 0`) and be read by its title bar
	// alone, which a tiled window cannot do. -1 is `border`, the default
	int float_border;
	// dwl's `smart_border`: a lone tiled window is drawn without a frame, a
	// corner radius or a shadow, because it is the whole of what is on screen
	bool smart_border;
	// A floating window is drawn above the tiled ones even when it does not have
	// the focus: a dialog, a video kept in the corner, the polkit prompt. Off by
	// default — the focus decides the stack, as it always has
	bool float_ontop;
	// Where a window that maps joins the tiling order
	enum new_window new_window;
	// Where a window that floats on its own appears: cascaded (the default,
	// dwl's own placement), at the pointer, centred, or in the emptiest spot
	enum placement placement;
	// Where a title bar is drawn: its height in px (0 is the font's line plus
	// the bar's own padding) and the three buttons' colours. The bar's
	// background is the border's colour and its text is that colour dimmed, so
	// the focus reads from one place and not two
	enum titlebar titlebar;
	int titlebar_height;
	uint32_t titlebar_close_color;
	uint32_t titlebar_max_color;
	uint32_t titlebar_minimize_color;
	// A band of light across the bar when its window arrives and when it takes
	// the focus, in ms: 0 is a bar that says nothing with light, which is what
	// it did before
	int titlebar_sweep;
	// How long a button that could not do what it was pressed for shows it, in
	// ms: the minimize one on a tile or with no infobar. 0 is a button that
	// says nothing beyond the log line
	// How long the idle inhibitor keeps the screen awake before going out by
	// itself, in ms; 0 is a switch that stays where it was put
	int idle_inhibit;
	// The pointer: the theme's name (empty is the system's) and its size in px
	char cursor_theme[CURSOR_THEME];
	int cursor_size;
	// Key autorepeat: the delay before the first repeat in ms, and the rate in
	// Hz after it. 0 is no autorepeat, which is what a keyboard with the
	// feature off does
	int repeat_delay;
	int repeat_rate;
	// A multiplier on what the pointer reports: `2` scrolls twice as far for the
	// same wheel turn. 1 is what libinput sent, which is what a session that
	// says nothing scrolls at
	float scroll_speed;
	// Whether a scroll over a window gives it the focus, as a click does. Off:
	// the pointer moving is not a decision about what has the keyboard
	bool focus_on_scroll;
	// Whether a window takes the focus when the pointer enters it, without a
	// click (dwl's `sloppyfocus`). Off: the focus is what a click decides
	bool sloppy_focus;
	// The pointer device's own settings, applied through libinput when a
	// device arrives and again on reload: -1 is "the file says nothing, keep
	// the device's default". `tap_to_click` and `tap_and_drag` apply only to
	// touchpads (libinput refuses them on a mouse); `natural_scroll` and
	// `left_handed` where the device has them; `accel_profile` None is unset
	// and `accel_speed` 0 is libinput's neutral speed
	int tap_to_click;
	int tap_and_drag;
	int natural_scroll;
	int left_handed;
	enum accel_profile accel_profile;
	float accel_speed;
	// The launcher bar: the names it shows (empty is no bar — no plate, no
	// icons, no work), the size of a resting icon in px, and the edge it is
	// drawn on. The names are resolved through `lib/desktop` when the WM starts
	struct name_list bar;
	// The resolution a window's capture source is rendered at, as a fraction of
	// the window's own size: 0 (the default) is the window as it is on screen,
	// and 0.5 is a picture half as wide, for a recorder that takes many windows
	// at once. A screenshot wants the default — the point of it is the pixels
	float capture_scale;
	// The launcher's menu, the plate a key opens: how many rows its list shows,
	// the height of the entries' pictures, and the names that come first while
	// the field is empty, in the order the line writes them. The rest of the
	// menu's look is the bar's — `bar_color`, `font`, `radius`,
	// `animations[bar]`
	int menu_rows;
	// The pictures' height in px: 0 is the row's own line, so a file that does
	// not name one draws every icon as tall as the name beside it
	int menu_icon;
	struct name_list menu_prefer;
	// The infobar: the second bar, at an edge of its own, with the workspace
	// dots and the command modules. Independent of the launchbar above: a
	// session can have either, both, or one at each edge. Only `top` and
	// `bottom`: a line of text does not fit across a plate `icon_size` thick
	bool infobar_shown;
	enum bar_position infobar_position;
	// Px of the screen's edge that summon an infobar that is away: a nonzero
	// number is the whole of what autohide is here — the plate starts out,
	// `infobar_hover` px of the edge bring it back while the pointer is there,
	// and it goes again when the pointer leaves. 0 is the plate standing on
	// the screen, which is what the bar did before the number existed
	int infobar_hover;
	// Whether the infobar takes its thickness off the area the windows get —
	// `infobar_space = 1` — so a tiled window stops beside the plate instead of
	// under it. A bar with a strip comes and goes, and a tiling that moves with
	// the pointer is not an option, so that bar reserves nothing (see
	// `infobar_reserved()` in src/infobar.c)
	bool infobar_space;
	// The infobar plate's colour, the same default and the same alpha rule as
	// the launchbar's
	uint32_t infobar_color;
	// The commands the infobar runs on a clock, in the slots after the dots
	struct infobar_module_list infobar_module;
	// The module whose press opens the calendar: the name its `infobar_module`
	// line gave, because a clock is a command and not a code path. No name is no
	// calendar, and a name that matches no module opens nothing
	char infobar_calendar[INFOBAR_MODULE_NAME_MAX];
	int icon_size;
	enum bar_position bar_position;
	// The plate's colour, `#RRGGBBAA`. A launcher sits over a window, so it is
	// dark and nearly opaque by default; the alpha is how a person says "only
	// the icons": `bar_color = 00000020` is a plate a picture shows through
	uint32_t bar_color;
	// Px of margin around the plate that count as the bar: what brings it out,
	// what a window has to cover to push it away, and what a press at its edge
	// stops at. 0 is the plate's own box, which is what the bar had before the
	// margin existed
	int bar_hover;
	// Whether the bar is drawn at all. `bar_place` is the line that says where
	// it stands, and a file with no such line has no bar: no plate, no icons,
	// no strip that answers the pointer. A bar that is only away is a screen
	// with a strip nobody asked for — `bar_place = off` says the same thing,
	// and the two keys this one replaced still turn it on
	bool bar_shown;
	// How much bigger than `icon_size` an icon is drawn when the pointer is
	// right on it, in percent: 0 is a bar whose icons do not move
	int bar_grow;
	// A band of light across the plate when the focus moves, in ms: 0 is a bar
	// that does not answer the focus at all, which is what it did before
	int bar_focus_sweep;
	// The glow a press on an icon starts, in ms: the icon's own picture drawn a
	// little bigger and fading out, which is what says the press was taken
	// before the program has a window to show for it. 0 is a bar that answers a
	// press with the program and nothing else, which is what it did before
	int bar_glow;
	// A glow ring around the window: strength in percent (0 is off), how far it
	// reaches in px, the falloff exponent and its colour
	int glow;
	float glow_range;
	float glow_power;
	uint32_t glow_color;
	// The shadow's colour, and the colour it takes when its window has the
	// focus: 0xRRGGBB, like every other colour in the file
	uint32_t shadow_color;
	uint32_t shadow_focus_color;
	// Whether a tiled window gets a shadow (on by default: with the border, it is
	// what makes a floating window look above the tiled ones), and whether a
	// layer surface — a panel, a notification — does (off: a bar is part of the
	// screen, and a shadow under it is a line of dirt)
	bool shadow_tiled;
	bool shadow_layers;
	// How strongly a window is drawn, in percent: 100 is opaque, which is what a
	// file that says nothing gets. Below it the window is blended with what is
	// under the scene there — the wallpaper, not the window below it — and its
	// blur is dropped, since an opaque one behind a translucent window is a
	// sheet of blurred backdrop in the middle of the pane
	int opacity;
	// Whether the ring, the bar and the shadow follow the window down (on) or
	// stay opaque at any alpha (off, the default)
	bool opacity_effects;
	// Which of the two ways quiet windows are drawn, or none: they are not the
	// same effect. `theater` folds the ones without the focus towards black —
	// the focus is what is lit, and what is behind them does not show — and
	// `transparency` makes them see-through, so the wallpaper is what is behind
	// them. The two keys write this one field, so the last line in the file is
	// the mode, and a file that says both is not a conflict but an order
	enum opacity_mode opacity_mode;
	// The strength an unfocused window gets in `transparency`, in percent. 100,
	// the default, is the mode doing nothing
	int opacity_unfocused;
	// ...and in `theater`: how much of its own colour it keeps, the rest going
	// to black. 55 by default, so `theater = 1` alone is a mode that reads;
	// 0 is the effect off, and 100 is a mode that changes nothing
	int theater_focus;
	// Whether the compiled bindings exist at all. 0 leaves only the `bind` lines
	// the file names, so a key nobody wrote does nothing; on by default, because
	// a file that says nothing about keys is a file with the WM's keys
	bool default_binds;
	// The focused window's border as a gradient at `gradient_angle` degrees
	// (CSS convention, clockwise, 0 pointing up), running from
	// `gradient_from` at the start to `gradient_to` at the end; off unless the
	// file names an angle
	bool gradient;
	float gradient_angle;
	uint32_t gradient_from;
	uint32_t gradient_to;
	// The border of a window nobody is using, as one solid colour: the border is
	// what says who has the focus, so the resting side is a colour and not a
	// second gradient. Grey by default, which is the one this compositor has
	// always drawn
	uint32_t border_unfocused;
	// What the ring goes around: the client's extents (the default) or the window
	// geometry it declares
	enum frame_box frame;
	// `mix` or `sweep`, what the ring does when the focus moves
	enum focus_transition focus_transition;
	// `slide` or `fade`, what a workspace switch does
	enum workspace_transition workspace_transition;
	// `fade` or `zoom`, what a window's open and close do
	enum window_transition window_transition;
	// Where a screenshot goes, `~` and `$HOME` expanded: empty is `$HOME` itself
	char shot_dir[SHOT_DIR];
	int animations_ms;
	// The four animations `animations` covers, and the ones a line can set apart
	// (`animations[slide] = 0`). `animation_set` is which of them the file named:
	// the others follow `animations_ms`, wherever in the file that line is
	int animation_ms[ANIMATION_COUNT];
	bool animation_set[ANIMATION_COUNT];
	// The shape of the rounded corners: 0 (the default) or 2 is a circle, larger
	// is a superellipse that reaches further along the diagonal and still fits
	// the radius box. 4 to 8 is what a display's corners look like.
	float squircle;
	struct fx_corner_radii corner_radii;
	// The vignette over everything on each screen: 0 strength (the default)
	// draws nothing, and that is the whole of the effect being off.
	// `inner`/`outer` are fractions of the screen's half-size from its centre
	struct fx_vignette vignette;
	// The colour of a window without the focus: saturation, brightness and
	// contrast, all 1 (the default) for the window the scene draws anyway
	struct fx_color_filter filter_unfocused;
	// Invert every window's colours (0 off, the default) unless a rule says
	// otherwise for one window
	bool invert;
	// How far a dragged window trails behind its box, in px: the amplitude of
	// the warp. 0 (the default) is the effect off — no model is made and the
	// window is drawn as the box it has always been
	float warp_amplitude;
	// The wobble springs, as the model's numbers: stiffness (spring constant),
	// drag (friction) and the move factor (how far a point travels for its
	// velocity per tick). `warp_preset` names the set the file started from;
	// the three numbers are the effective values and later lines override them.
	enum warp_preset warp_preset;
	float warp_stiffness;
	float warp_drag;
	float warp_move_factor;
	// Whether a move drag and a resize drag wobble at all: both on by default,
	// so a file that says nothing keeps the model's behaviour. Off leaves that
	// gesture flat even when `warp` is positive.
	bool warp_move_wobble;
	bool warp_resize_wobble;
	// KWin's spatial smoothing of the model's forces and velocities: off by
	// default (the springs alone), on averages each point with its 3x3
	// neighbours before the step (`warp_smoothing = 1`).
	bool warp_smoothing;
	// How long the blurred backdrop of a dragged window takes to be painted
	// away, and to come back when the drag ends, in ms. 0 (the default) is the
	// picture changing on the frame the motion lands
	int drag_fade;
	// Whether a window whose blur is painted away during a drag becomes opaque
	// instead, lifting its own alpha (pixels at least half opaque) for the
	// length of the drag. Off (0) by default: a translucent window stays
	// translucent over the sharp backdrop
	bool drag_opaque;
	// Draw the blurred backdrop through the drag's warp mesh instead of painting
	// it away: the blur bends with the window. Off (0) by default, so the blur
	// is painted away (with drag_fade and drag_opaque as before)
	bool drag_blur_mesh;
	// A window's blur samples the cached backdrop (`blur_cache = 1`)
	bool blur_cache;
	// Windows that map in the first moments of the session do not fade in
	// (`startup_inhibit = <ms>`); 0 is no inhibit, 400 the default
	int startup_inhibit;
	// The tile changes move on a spring instead of the eased clock: the number
	// of bounces (0, the default, is the slide of always; 1 is the arc of
	// always, 2..8 more, smaller bounces) and the speed multiplier (1.0 is the
	// default feel)
	int tile_spring;
	float tile_spring_speed;
	// The backdrop, as the file writes it: one key, and the kind it names —
	// `#RRGGBB`, `checker <cell> <a> <b>`, `gradient <angle> <a> <b>`, or a path
	// to a picture. One key, so there is no precedence between two settings that
	// both want to be the backdrop
	struct background_setting background;

	// `exec` lines: programs that start with the compositor, in the order the
	// file gives them
	char autostart[MAX_AUTOSTART][BINDING_COMMAND];
	int autostart_count;
	// `idle` lines: a command each, run once when the session has been quiet
	// for that long. No line is an idle timer at all, which is the default
	struct idle_timer_config idle[MAX_IDLE_TIMERS];
	int idle_count;
	// `idle_dpms`: how long the session is quiet before the screens go dark,
	// in ms. 0 is the screens staying on, which is the default
	int idle_dpms;
	// `monitor = <name> off`: the outputs that are to stay dark, one line each.
	// The set, not a copy of the WM's: `lib/monitor` owns the names and the rules
	struct monitor_names monitors_off;
	// `monitor = <name> <WxH>[@<Hz>] [scale <n>] [transform <t>]`: what a screen
	// is enabled with, one line per screen. A name with no line is enabled the
	// way wlroots says (preferred), which is what a session without any of this
	// does
	struct monitor_rules monitor_rules;
	// `rule = ...` lines, in the order the file gives them
	struct rule rules[MAX_RULES];
	int rules_count;

	// Which line wrote each value, for the dump; not part of the settings. The
	// paths are the fragments the lines came from: index 0 is the named file,
	// whose name the dump does not repeat
	struct config_origin origin;
	char origin_path[CONFIG_FILE_MAX][CONFIG_FILE_PATH];
	int origin_files;
};

/* What the file says that does not stop it from being applied but is almost
 * certainly a mistake: a key bound on two lines, where the first one has no
 * effect. Collected while parsing and reported only once the whole file is taken,
 * so a file that is rejected does not report warnings about a config nobody has.
 * Filling and reading it are both the caller's: this library does not log. */
#define CONFIG_WARNINGS 8
#define CONFIG_WARNING 200

struct warnings {
	char text[CONFIG_WARNINGS][CONFIG_WARNING];
	int count;
	int dropped;
};

/* The defaults, which are also what a config file starts from: it only has to
 * name what it changes. */
void config_defaults(struct config *config);

/* Reads the file into `config`, which comes in holding the defaults. A line that
 * does not read is a message in `warnings` naming the line and its key keeps the
 * default: one typo costs one line, not the file. False only when the named file
 * cannot be opened. Warnings about lines that parse but cannot do anything are
 * collected in the same list, which may be NULL. */
bool config_parse(const char *path, struct config *config, char *err,
		size_t errlen, struct warnings *warnings);

/* The live settings file (`$XDG_RUNTIME_DIR/wet/settings`), read strictly: it is
 * a whole state the compositor dumped, so a line that does not read means the
 * file is not that state — false with the line, and the session keeps what it
 * has. The config file itself is the lenient read above. */
bool config_parse_settings(const char *path, struct config *config, char *err,
		size_t errlen);

/* Where the runtime config comes from: `$WET_CONFIG` when it is set — the
 * entries themselves, or the path they are in — else the XDG location. One
 * source at a time, so a test cannot inherit the user's file. */
#define CONFIG_TEXT 4096

struct config_location {
	bool inline_text;
	// The entries, or the path; empty means there is no runtime config at all
	char text[CONFIG_TEXT];
};

/* Fills `location` from the environment, and from the XDG directories when the
 * environment says nothing. */
void config_location_get(struct config_location *location);

/* The entries in `text`, one `key = value` per line: the file's own format, for
 * a caller that has the text and not a file. */
bool config_parse_text(const char *text, struct config *config, char *err,
		size_t errlen, struct warnings *warnings);

/* Parses whatever `location` names: the inline entries (`;` or newlines between
 * them), the file at that path, or nothing when it is empty — a compositor with
 * no config is the defaults, not an error. */
bool config_parse_location(const struct config_location *location,
		struct config *config, char *err, size_t errlen,
		struct warnings *warnings);

/* The whole config in the file's own syntax, defaults included, with a comment
 * above every key the source named and a `# source:` line at the top. It parses
 * back into the same struct — that is what `test/unit/config_test.c` checks —
 * so a script can read it, edit it and hand it back. */
void config_dump(const struct config *config,
		const struct config_location *location, FILE *out);

/* A key's name to its keysym, the names `key` takes: a letter, a digit, `tab`,
 * `escape`, or whatever xkbcommon knows. */
/* The line of the file the key came from, or 0 when the file did not name it.
 * For the errors the parse cannot make — a `bar` name is a file, and the WM is
 * what reads files — so that a message can still point at the line. */
int config_key_line(const struct config *config, const char *key);

bool key_from_name(const char *name, xkb_keysym_t *sym);

/* "tile", "float", "monocle": the layout a name means, for the file, the
 * `layout` action and the channel's command alike. */
bool new_window_from_name(const char *name, enum new_window *place);
const char *new_window_to_name(enum new_window place);
bool placement_from_name(const char *name, enum placement *placement);
const char *placement_to_name(enum placement placement);
bool osd_position_from_name(const char *name, enum osd_position *position);
const char *osd_position_to_name(enum osd_position position);
bool warp_preset_from_name(const char *name, enum warp_preset *preset);
const char *warp_preset_to_name(enum warp_preset preset);
void warp_preset_values(enum warp_preset preset, float *stiffness,
		float *drag, float *move_factor);
bool blur_style_from_name(const char *name, enum blur_style *style);
const char *blur_style_to_name(enum blur_style style);
bool blur_kind_from_name(const char *name, enum blur_kernel *kind);
const char *blur_kind_to_name(enum blur_kernel kind);
bool titlebar_from_name(const char *name, enum titlebar *titlebar);
const char *titlebar_to_name(enum titlebar titlebar);
bool rule_inhibit_from_name(const char *name, enum rule_inhibit *inhibit);
const char *rule_inhibit_to_name(enum rule_inhibit inhibit);
bool bar_position_from_name(const char *name, enum bar_position *position);
const char *bar_position_to_name(enum bar_position position);
bool frame_from_name(const char *name, enum frame_box *frame);
const char *frame_to_name(enum frame_box frame);
bool accel_profile_from_name(const char *name, enum accel_profile *profile);
const char *accel_profile_to_name(enum accel_profile profile);
bool shot_target_from_name(const char *name, enum shot_target *target);
const char *shot_target_to_name(enum shot_target target);
bool layout_from_name(const char *name, enum layout *layout);

/* ...and the word back, for a warning that has to quote the line it replaced. */
const char *layout_to_name(enum layout layout);

/* True when one of these bindings was written by the file on the same modifiers
 * and key: the defaults are written with Super and only moved to `mod` later, so
 * this is what says a default and a file line are one key after that move. */
bool binding_shadowed(const struct keybinding *bindings, int count,
		const struct keybinding *binding);

/* "super+shift" to the bits a binding stores, and nothing else: the four
 * modifiers a binding may name. */
bool modifiers_parse(const char *text, uint32_t *mods, char *err,
		size_t errlen);

#endif
