/*
 * What every file of new-wm shares: the types, the constants, and what each
 * file offers the others. One header because a window, an output and the WM
 * point at each other in a cycle; the files are split by what they do.
 */
#ifndef NEW_WM_H
#define NEW_WM_H

#include <errno.h>
#include <inttypes.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <drm_fourcc.h>
#include <limits.h>
#include <wayland-server-core.h>
#include <wlr/backend/headless.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/allocator.h>
#include <wlr/render/fx_effect.h>
#include <wlr/render/gles2.h>
#include <wlr/render/vulkan.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/backend.h>
#include <wlr/backend/session.h>

#include "wallpaper.h"
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_ext_background_effect_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/fx/clipped_region.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_system_bell_v1.h>
#include <wlr/types/wlr_xdg_toplevel_icon_v1.h>
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_text_input_v3.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/util/log.h>
#include "control.h"

#define DEFAULT_WIDTH 1280

#define DEFAULT_HEIGHT 720

#define DEFAULT_CONTROL "/tmp/fx-test-control.sock"

// The open animation's length, in milliseconds
#define DEFAULT_ANIMATION_MS 200

// Focus is the only decoration this WM has, and it has to be visible in a
// capture: the border of the focused window is blue, every other is grey.
// The shadow is drawn on top of a solid green background, because a shadow on
// black is invisible and "drew nothing" would look like "drew black".
// The border is a ring of opaque rects around a window, and a scenario can
// widen it with `border <px>`. It is one of the two knobs the cache's fill
// depends on: the ring is what an opaque node above the cache culls, so how
// wide it is decides how much of the backdrop the fill cannot find.
#define BORDER_WIDTH 4

/* A frame's timer can only be read once the GPU has finished that frame, and on
 * a slow GPU that is more than one frame later. With one timer the commit of the
 * next frame finished it before anything was read, the reading came back -1 and
 * the sample was dropped: a whole-output workload on the second card reported no
 * samples at all. Hence a ring - each measured frame gets its own timer, and the
 * reading is taken when the slot comes round again. Reusing a slot is also what
 * bounds how far the GPU may fall behind: the benchmark waits for the frame that
 * used it, so the queue cannot grow while the numbers are being taken. */
#define PERF_TIMERS 4

/* How many workspaces there are, 1-based: the digits on the keyboard, as dwl's
 * tags 1..9 are. They all exist from the start — an empty one is an empty
 * screen — so switching never has to create anything */
#define WORKSPACES 9


struct wm;

struct perf_timer {
	struct wlr_scene_timer timer;
	// The frame this timer measured is on the GPU, waiting to be read
	bool measuring;
};

struct output {
	struct wm *wm;
	struct wlr_output *wlr_output;
	struct wlr_scene_output *scene_output;
	// The wallpaper's node, replaced when a scenario changes the pattern. It
	// lives in a tree of its own, so that replacing it cannot change the order
	// of the scene nodes — the cached blur below sits directly above this tree
	struct wlr_scene_tree *background_tree;
	struct wlr_scene_buffer *background;
	// The cached blurred backdrop, dwl's `blur_layer`: one node per output, above
	// the wallpaper and below every window
	struct wlr_scene_optimized_blur *blur_cache;

	// The part of the output the windows may use: the box minus what the layer
	// surfaces reserved with an exclusive zone, as arrange_layers() computes it.
	// Empty until the first arrange, and then the whole output
	struct wlr_box usable;

	// Switched off by `monitor <name> off` or by the config: out of the layout
	// and out of the scene, so nothing is drawn on it and the pointer cannot
	// reach it, and still here — `on` puts it back in its place in the order
	bool off;

	// Where the output sits in the layout, as of the last time it was placed.
	// Compared on every frame commit: an output whose size changed (a mode set)
	// is put back in the layout, or it would keep the place `add_auto` gave it
	// for the size it used to have
	struct wlr_box box;

	// `perf`: one timer per frame that is still in flight
	struct perf_timer perf_timers[PERF_TIMERS];
	int perf_next;

	struct wl_listener frame;
	struct wl_listener commit;
	struct wl_listener destroy;
	// The session asking for the panel back, after a VT switch for instance:
	// an output that was switched off by name stays off
	struct wl_listener request_state;

	struct wl_list link; // wm.outputs
};

/* A mapped toplevel, with the id the control channel gives it: a scenario moves,
 * focuses and kills windows by that id, never by the order they happened to
 * connect in. */
/* What a window is, beyond being open: maximized fills the output's usable area,
 * fullscreen fills the whole output. They are exclusive — asking for one leaves
 * the other — and `previous_state` is what unfullscreening goes back to, so a
 * window that was maximized before it went fullscreen comes back maximized. */
enum window_state {
	WINDOW_NORMAL,
	WINDOW_MAXIMIZED,
	WINDOW_FULLSCREEN,
};

struct client {
	struct wm *wm;
	int id;
	// The workspace it is on, 1-based. A window belongs to exactly one: switching
	// is showing another set of windows, not filtering one — which is the whole
	// difference from dwl's tags, where a window can be on several at once
	int workspace;
	// a session placed it once, and a client that unmaps and maps again keeps its
	// place instead of cascading further
	bool placed;
	// Out of the layout: the window keeps the geometry it has and `arrange()`
	// leaves it alone (Super+f, or a dialog that asks to float)
	bool floating;
	// The rules are still waiting for a title: a rule that matches on one cannot
	// be applied to a window that has not said what it is called yet, and the
	// first title that does match is the only chance the rules get — a browser
	// changes its title on every page, and re-applying them would drag a window
	// the person moved back to where the rule wanted it
	bool rules_pending;
	// Maximized or fullscreen, asked by the user (Super+Shift+m / +f) or by the
	// client (xdg_toplevel.set_maximized / set_fullscreen). `restore` is the box
	// that goes with `previous_state`: the geometry to put back on the way out
	enum window_state state;
	enum window_state previous_state;
	struct wlr_box restore;
	// The window box the decorations were built for: a client that resizes (or
	// moves its own frame) has them rebuilt, or the border is left around a box
	// the window has outgrown
	struct wlr_box effect_box;
	// The window box this compositor last asked for, which for a tiled window is
	// the box the layout gave. A client that draws smaller than it was
	// configured leaves the difference inside its border, where dwl leaves it,
	// instead of outside it, where it reads as a gap the layout did not ask for.
	// Empty until the compositor has configured the window, and not used while
	// it floats: there the size the client gave itself is the truth
	struct wlr_box asked;
	// The edges this client was told are tiled (xdg_toplevel.set_tiled): all
	// four in the tiling layouts, none when it floats. It is what tells a client
	// to fill the box it is given rather than round it down to its own cell grid
	// — foot does exactly that, for windows it believes are floating
	uint32_t tiled;
	// Released near an edge: the window covers that half (or that quarter), and
	// `snap_box` is the geometry it had before, which a drag gives back
	bool snapped;
	struct wlr_box snap_box;
	// For signal_client: the test client changes its buffer on SIGUSR1, which
	// is how a scenario changes the content without depending on time
	pid_t pid;
	struct wlr_xdg_toplevel *toplevel;
	// Server-side decorations: the client is told to drop its own frame, so the
	// border this compositor draws is the only frame. The reply waits for the
	// surface's first commit (see client_apply_decoration_mode()), and it is NULL
	// for a client that never asked for a decoration
	struct wlr_xdg_toplevel_decoration_v1 *decoration;
	struct wl_listener decoration_request_mode;
	struct wl_listener decoration_destroy;
	bool decoration_listeners_added;
	// What this client was told, for the log and for `clients`
	enum wlr_xdg_toplevel_decoration_v1_mode decoration_mode;
	// The window and its effects share this node, so moving the window moves
	// the decorations with it
	struct wlr_scene_tree *group;
	struct wlr_scene_tree *scene_tree;
	struct wlr_scene_blur *blur;
	struct wlr_scene_shadow *shadow;
	// The frame around the window, and the only thing that says who has the
	// focus. One node when the window is rounded (a rect with its interior cut
	// out), four when it is square: a clipped region without radii is not a
	// hole the renderer knows (clipped_fregion_is_valid() wants corners), and a
	// plate behind the window would show through a translucent one.
	struct wlr_scene_rect *border[4];
	int border_count;
	// What the border above was drawn for: `client_decorated()` as it was when
	// the decorations were built. A window's frame depends on what else is on
	// screen (smart_border), so a change to another window can change this one
	bool decorated;

	bool mapped;
	unsigned commit_count;
	// `layout` configured this window and is waiting for the commit that acks
	// the configure, so the command can answer when the geometry is in place
	bool arrange_pending;
	// Whether the scene is drawing this surface's backdrop blur (F3): the client
	// set the object, so this compositor keeps no whole-surface blur of its own,
	// and only a commit that changes this answer has to rebuild the decorations
	bool has_effect_object;
	// The open animation: a fade from black that the compositor drives while
	// the slot stays on the window's node. The slot is removed at the end, so
	// the window's last frame is the one it has without an animation
	bool animation_running;
	// A close fades out and then takes the window out of the scene; an open
	// ends with the window as it is
	bool animation_closing;
	int64_t animation_start_ms;
	int animation_duration_ms;
	// A popup is a surface of its own above the window, so the compositor
	// counts them for `wait_popups`: a scenario cannot see the client's state
	struct wl_listener new_popup;
	struct wl_listener map;
	// The window is going away: the surface's own nodes leave the scene with it,
	// so the close animation runs on a copy (see close_animation_start())
	struct wl_listener unmap;
	// Every surface commit, for wait_committed: a scenario that changes the
	// client's buffer has to know when the change arrived
	struct wl_listener commit;
	struct wl_listener destroy;
	// The client's own fullscreen and maximize requests: xdg-shell emits them
	// with NULL data, so the client comes from the listener
	struct wl_listener request_fullscreen;
	struct wl_listener request_maximize;
	// The window's name, for the rules that match on it: both may arrive after
	// the window is on screen
	struct wl_listener set_title;
	struct wl_listener set_app_id;
	// Until the first commit the xdg surface is not initialized, and it cannot be
	// configured before that
	struct wl_listener initial_commit;
	bool initial_commit_added;

	struct wl_list link; // wm.clients, the tiling order
	// The order the windows were last used in, newest first: what says who takes
	// the master column when the master goes away. Kept apart from the tiling
	// order on purpose — focusing a window does not re-tile the layout, as in
	// dwl, where `m->clients` and the focus stack are two lists
	struct wl_list focus_link; // wm.focus_order
};

/* The output membership of one card buffer, as the scene reports it. A client
 * sees it as its wl_surface entering and leaving outputs, and a clip that takes
 * the card off an output has to move the buffer off it too -- the membership is
 * computed from the node's visible region, not from its box. */
struct card_track {
	struct wl_listener outputs_update;
	struct wl_listener destroy;
	struct wlr_scene_buffer *buffer;
	// How many times the membership changed, and where it stands now
	int updates;
	int outputs;
	char names[128];
};

/* The drag in progress, Super and a mouse button (dwl's mousebind: MODKEY+left
 * moves, MODKEY+right resizes): the window is where the grab found it, and the
 * pointer moves it by how far it has travelled since, not to where it is. */
enum cursor_mode {
	CURSOR_PASSTHROUGH,
	CURSOR_MOVE,
	CURSOR_RESIZE,
};

/* A workspace has a number, and a name if the config gives it one: the number is
 * the key that shows it, the name is what a person calls it. */
#define WORKSPACE_NAME 32

/* What a key binding does. The actions are the whole vocabulary: the config file
 * picks a key for one, and the WM has no other use for a key. */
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
	// command: what to run
	BIND_SPAWN,
	BIND_FULLSCREEN,
	BIND_MAXIMIZE,
	BIND_SETMFACT,
	BIND_INCNMASTER,
	BIND_ZOOM,
	BIND_LAYOUT,
};

/* How long a command a binding runs may be */
#define BINDING_COMMAND 128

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

/* How many outputs may be switched off by name — the config's `monitor` lines
 * and the channel's commands together — and how long a name may be */
#define MAX_MONITORS 8
#define MONITOR_NAME 64

// The rules a config file may carry, and the room a match has to share with the
// longest app_id and title worth matching on (a browser's title is a page title,
// and a page title is a sentence)
#define MAX_RULES 16
#define RULE_APP_ID 64
#define RULE_TITLE 128

/* How the windows are placed: dwl's three. A scenario starts in FLOAT, which is
 * what every other scenario and the fixture rely on — the size the client asked
 * for, one cascade step per window; TILE is arrange_output()'s master column and
 * stack; MONOCLE gives every window the whole area, so the one with the focus is
 * the one you see. */
enum layout {
	LAYOUT_FLOAT,
	LAYOUT_TILE,
	LAYOUT_MONOCLE,
};

/* What a workspace keeps for itself: the layout it is in, the master column's
 * fraction of the width (dwl's `mfact`, 0.55 to start with) and how many windows
 * it holds (`nmaster`, 1). dwl keeps the three per monitor and shares them
 * between the tags that monitor shows; here they belong to the workspace, so
 * `monocle` on the second one is not a choice between the two, and a workspace
 * comes back the way it was left. */
struct workspace {
	enum layout layout;
	float mfact;
	int nmaster;
};

/* A config file, parsed: everything the file can set, and nothing else. It is
 * built from the defaults first, so a file only says what it changes. */
/* A rule from the config file: what a window has to say about itself to match,
 * and what to do with it when it does. An empty `app_id` or `title` matches
 * anything (the file writes `*`), `floating` -1 and `workspace` 0 mean the rule
 * says nothing about that; the rules are applied in the order the file gives
 * them and the last one that speaks wins, which for a window on exactly one
 * workspace is the only thing "the last one" can mean. */
struct rule {
	char app_id[RULE_APP_ID];
	char title[RULE_TITLE];
	int floating;
	int workspace;
};

struct config {
	int gaps;
	int out_gaps;
	int snap;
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
	struct keybinding bindings[MAX_BINDINGS];
	int binding_count;

	// The effects, as the control channel's commands set them. 0 everywhere is
	// "no effects": the nodes are destroyed, not drawn invisible
	int blur_passes;
	int blur_radius;
	float shadow_sigma;
	int border_width;
	// dwl's `smart_border`: a lone tiled window is drawn without a frame, a
	// corner radius or a shadow, because it is the whole of what is on screen
	bool smart_border;
	// The focused window's border as a gradient at `gradient_angle` degrees
	// (CSS convention, clockwise, 0 pointing up), running from
	// `gradient_from` at the start to `gradient_to` at the end; off unless the
	// file names an angle
	bool gradient;
	float gradient_angle;
	uint32_t gradient_from;
	uint32_t gradient_to;
	int animations_ms;
	struct fx_corner_radii corner_radii;
	// A window's blur samples the cached backdrop (`blur_cache = 1`)
	bool blur_cache;
	// The backdrop: a colour, and a PNG that wins over it when it is set
	uint32_t wallpaper_color;
	char wallpaper_path[PATH_MAX];

	// `exec` lines: programs that start with the compositor, in the order the
	// file gives them
	char autostart[MAX_AUTOSTART][BINDING_COMMAND];
	int autostart_count;
	// `monitor = <name> off`: the outputs that are to stay dark, one line each
	char monitors_off[MAX_MONITORS][MONITOR_NAME];
	int monitors_off_count;
	// `rule = ...` lines, in the order the file gives them
	struct rule rules[MAX_RULES];
	int rules_count;
};

/* How the config file looked when it was last read. The watcher compares this
 * with what a `stat` says now, and a difference is an edit: `present` is part of
 * it, so a file that did not exist and now does counts as one. */
struct config_stamp {
	bool present;
	struct timespec mtime;
	long long size;
};

/* The clipboard (src/protocols/clipboard.c): the seat holds the two selections,
 * and these listeners are what accept a copy. `started` because the cleanup has
 * to know whether they are on the seat's signals. */
struct clipboard {
	struct wlr_seat *seat;
	struct wl_listener request_selection;
	struct wl_listener request_primary_selection;
	bool started;
};

/* The protocols a client asks for before it draws anything, one file each in
 * src/protocols/. They are small on purpose: what a client needs is the global,
 * and the behaviour each one gets here is the least that is honest — nobody is
 * told the compositor can do something it cannot. `wm` is on the two that act on
 * a window, because acting on one means asking the WM. */
struct activation {
	struct wm *wm;
	struct wlr_xdg_activation_v1 *manager;
	struct wl_listener request_activate;
};

struct cursor_shape {
	struct wm *wm;
	struct wlr_cursor_shape_manager_v1 *manager;
	struct wl_listener request_set_shape;
};

struct toplevel_icon {
	struct wlr_xdg_toplevel_icon_manager_v1 *manager;
};

struct text_input {
	struct wlr_text_input_manager_v3 *manager;
};

struct system_bell {
	struct wm *wm;
	struct wlr_xdg_system_bell_v1 *manager;
	struct wl_listener ring;
};

struct wm {
	struct wl_display *display;
	struct wlr_backend *backend;
	// The session the DRM backend opened, NULL on the other backends and in the
	// tests
	struct wlr_session *session;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
	struct wlr_scene *scene;
	struct wlr_scene_output_layout *scene_layout;
	struct wlr_output_layout *output_layout;
	struct wlr_seat *seat;
	struct clipboard clipboard;
	struct activation activation;
	struct cursor_shape cursor_shape;
	struct toplevel_icon toplevel_icon;
	struct text_input text_input;
	struct system_bell system_bell;
	struct control *control;

	// A session: a compositor with input and outputs of its own, not the fixture a
	// scenario drives. The tests leave all of this NULL and off, so nothing here
	// can change what a capture shows
	bool wm_mode;
	struct wlr_cursor *cursor;
	struct wlr_xcursor_manager *cursor_mgr;
	// The window the pointer is over, for the focus a click gives, 0 for none,
	// and whether the point was over one of its surfaces rather than over a
	// decoration (a border, a shadow): over a surface the client gets the events
	int pointer_client;
	bool pointer_on_surface;
	struct wl_list keyboards; // struct keyboard.link
	// What a Super-drag is doing, the window it grabbed and the geometry that
	// window had when the grab began
	enum cursor_mode cursor_mode;
	struct client *grabbed;
	int grab_x, grab_y;
	struct wlr_box grab_geo;
	// Which edges a resize moves: the ones the grab was near
	bool grab_left, grab_top;
	// Where the pointer is, in layout coordinates: the fixture has no cursor to
	// ask, so the point the device (or a scenario's command) moved it to is kept
	double pointer_x, pointer_y;
	// The workspace on screen, 1-based; the digit keys switch it
	int workspace;
	// What a person calls each workspace, from the config; empty means the
	// number is the name
	char workspace_name[WORKSPACES][WORKSPACE_NAME];
	// The keys, defaults plus whatever the config file rebound
	struct keybinding bindings[MAX_BINDINGS];
	int binding_count;
	// The config file this compositor read, and the one `reload` reads again
	char config_path[PATH_MAX];
	// The file as the last read found it, and the tick that reads it again when
	// it changes (see config_watch_start())
	struct config_stamp config_stamp;
	struct wl_event_source *config_watch;
	// The `exec` lines, run once when the socket exists; a reload replaces the
	// list but does not run it again
	char autostart[MAX_AUTOSTART][BINDING_COMMAND];
	int autostart_count;
	// The outputs switched off by name: the config's `monitor` lines and the
	// channel's `monitor off`. A name stays here while the output does not draw,
	// so one that comes back on a cable starts switched off, and `monitor on` is
	// what takes it out
	char monitors_off[MAX_MONITORS][MONITOR_NAME];
	int monitors_off_count;
	// The rules in force: read from the file and copied here by config_apply(),
	// because a client that maps asks what to do with it and a reload is not a
	// reason to walk the file again
	struct rule rules[MAX_RULES];
	int rules_count;
	// The WM's modifier held, from the keyboard's modifiers: a drag needs it, and
	// the device path reads it from the same place a keybinding does
	bool mod_held;
	// Which modifier that is, from the config's `mod`
	uint32_t mod_key;
	struct wl_listener new_input;
	bool new_input_added;
	struct wl_listener cursor_motion;
	struct wl_listener cursor_motion_absolute;
	struct wl_listener cursor_button;
	struct wl_listener cursor_axis;
	struct wl_listener cursor_frame;

	struct wl_listener new_output;
	bool new_output_added;
	struct wl_list outputs;

	struct wl_listener new_toplevel;
	bool new_toplevel_added;
	// A server-side decoration policy needs both protocols: foot and alacritty
	// speak xdg-decoration, GTK speaks only the KDE one
	struct wlr_xdg_decoration_manager_v1 *decoration_manager;
	struct wlr_server_decoration_manager *kde_decoration_manager;
	struct wl_listener new_decoration;
	struct wl_listener new_layer_surface;
	bool new_layer_surface_added;
	// One tree per layer of the protocol, so a surface is drawn where dwl draws
	// it: the background and the bottom below the windows, the top and the
	// overlay above them
	struct wlr_scene_tree *layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY + 1];
	struct wl_list layer_surfaces; // struct layer_surface.link
	struct wl_list clients;
	// The focus order: every window in the order it was last focused, the head
	// being the one that has the focus now
	struct wl_list focus_order;
	int next_client_id;
	// The client id that has the focus, 0 for none
	int focused;
	// dwl's swap, continued: the window a walk through the focus order started
	// on, and the one its last press focused. 0 for either means no walk is
	// open, which is what letting go of the keys puts back
	int walk_anchor;
	int walk_last;
	// One entry per workspace, the one on screen's being what `arrange()` and
	// the layout keys read: `current_workspace()`. dwl's `mfact` and `nmaster`
	// start at 55% and 1
	struct workspace workspaces[WORKSPACES];
	// How many of those configures are still unanswered, and whether a `layout`
	// command is waiting for them
	int arrange_pending;
	bool arrange_reply_pending;
	// The command whose reply waits for those acks (`layout`, `gaps`)
	char arrange_reply[32];
	// Set at the start of wm_fini(): the display destroys the clients, and a
	// client that goes away re-arranges the rest, which must not touch a layout
	// that is being torn down
	bool shutting_down;

	// "card": a window's content in a tree of its own, placed and sized by the
	// compositor — what an overview is made of. The window stays in the scene,
	// effects and all, but is disabled while the card stands for it
	struct wlr_scene_tree *card;
	int card_client;
	// The rect the card was asked for, so a window that draws again can be
	// rebuilt there without the compositor remembering it in its command
	int card_x, card_y, card_width, card_height;
	// The part of the card it shows, in the card's own coordinates: a snapshot
	// cut to an output. Kept here because rebuilding the card (on a window
	// commit) destroys the tree the clip was set on
	struct wlr_box card_clip;
	bool card_clip_set;
	// The first buffer of the card, watched for output enter/leave (`card_outputs`)
	struct card_track card_track;

	// The open animation's program, compiled the first time a scenario asks for
	// an animation. GLES2 compiles these; Vulkan has the built-in fades and no
	// runtime compiler, so there the slots name a built-in instead and the
	// programs stay NULL. A renderer with neither refuses the command.
	struct wlr_fx_effect_shader *animation_shader;
	struct wlr_fx_effect_shader *animation_close_shader;
	bool animation_supported;
	// The windows fading out, each with its own clock: what the close animation
	// draws while the client it came from is already gone
	struct wl_list fading; // struct fading_window.link
	// The clock the animations run on: the monotonic one, unless a scenario
	// pins it with `animation_clock` so its frames land on a known progress
	bool animation_clock_pinned;
	int64_t animation_clock_ms;

	// One spawn in flight at a time: its reply is sent when its window arrives
	bool spawn_pending;
	pid_t spawn_pgid;

	// "wait_mapped": the id a command is waiting for, 0 for none
	int map_wait;
	// "wait_committed": the same, one commit later
	int commit_wait;
	unsigned commit_wait_count;

	// "wait_popups": the popup count a command is waiting for, -1 for none,
	// and the popups alive right now
	int popup_wait;
	int popup_count;
	struct wl_list popup_watches;

	// "perf": the samples of the workload in progress, one per frame, and the
	// frame a `perf_frame` command is waiting for. Only recorded while sampling,
	// so the normal path does not pay for the timer
	bool perf_sampling;
	bool perf_pending;
	struct wlr_output *perf_output;
	int perf_sample_count;
	int64_t perf_samples[4096];

	// "settle" is answered at the next committed frame, not when it arrives
	bool settle_pending;
	struct wlr_output *settle_output;

	// "dump_framebuffer": the same wait, plus the pixels of that frame
	bool dump_pending;
	struct wlr_output *dump_output;
	char dump_path[4096];
	// The name the request came in under, so the reply says "OK dump" to `dump`
	// and "OK dump_framebuffer" to the harness' own name
	char dump_command[32];

	// How long a window's open animation runs when it maps, 0 for none
	int animations_ms;

	// The effects a scenario asked for, applied to every window as it maps and
	// to the ones that are already mapped. 0 everywhere means "no effects":
	// the nodes are destroyed, not just drawn invisible.
	int blur_passes;
	int blur_radius;
	float shadow_sigma;
	// The ring of opaque rects around every window, default BORDER_WIDTH
	int border_width;
	// dwl's `smart_border`, on by default: a lone tiled window on an output is
	// the desktop, so it is drawn without a border, corners or shadow — and the
	// layout gives it the space the border would have taken. 0 is the picture
	// this compositor had before the option existed
	bool smart_border;
	// The focused window's border as a gradient: the angle in degrees (CSS's
	// convention, 0 is bottom to top, 90 is left to right) and the two stops,
	// 0xRRGGBB. An unfocused window keeps the solid grey: the gradient is what
	// says which window has the focus
	bool gradient;
	float gradient_angle;
	uint32_t gradient_from;
	uint32_t gradient_to;
	// The space between two tiles, dwl's `gaps`; 0 by default, and `gaps <px>`
	// changes it
	int gaps;
	// The space between the tiles and the output's edges, dwl's `out_gaps`
	int out_gaps;
	// How near an edge a dragged window has to be released to snap there; 0 is
	// off, and the default
	int snap;
	// Per corner, like the renderer takes them: `set_effects radius N` sets all
	// four, `corner_radii` sets them apart. The scenario that rotates the output
	// needs one corner rounded and three square, because a symmetric shape would
	// not show a corner mapped to the wrong place.
	struct fx_corner_radii corner_radii;

	// The backdrop under everything: solid green unless a scenario asks for the
	// checker, which is what gives a blur something to actually blur. Set to
	// false by `kill_wallpaper`: no backdrop at all, which is the state a blur
	// cache has to notice — the screen is black, and a cache that kept the old
	// wallpaper shows it as if nothing had happened
	struct wallpaper wallpaper;
	bool wallpaper_set;
	// Whether a window's blur samples the cached backdrop instead of re-blurring
	// every frame (`blur_cache <0|1>`), which is dwl's default for a tiled window
	bool blur_cache;

	// A blur node of its own, with nothing drawn over it (`blur_rect`): the blur
	// of the backdrop is then what the output shows, so two renderers can be
	// compared on the blur alone
	struct wlr_scene_blur *blur_rect;
};

/* A window that is closing, as a copy in the scene. The surface's nodes are
 * destroyed with it, so a fade-out has nothing to draw by the time the close
 * arrives: the window's subtree is copied (`snapshot_node()`), the buffers
 * locked, and the copy sits where the window was until the fade reaches 1. */
struct fading_window {
	struct wm *wm;
	struct wlr_scene_node *node;
	int64_t start_ms;
	int duration_ms;
	struct wl_list link; // wm.fading
};

/* Each popup is watched until it is gone: `wait_popups` reports how many of
 * them are alive, and a scenario that closes a menu waits for that number
 * instead of sleeping. */
struct popup_watch {
	struct wm *wm;
	struct wlr_xdg_popup *popup;
	// The popup is a scene node of its own, above its parent's: the scene does
	// not build it from the protocol, the compositor is the one that does
	struct wlr_scene_tree *tree;
	// The blur behind the popup, a child of its tree and below its content:
	// a translucent menu samples whatever is drawn behind it, which for a
	// popup next to its parent is the wallpaper (dwl creates one when the
	// parent has a blur)
	struct wlr_scene_blur *blur;
	// The initial commit is the first moment the surface is initialized, and a
	// configure cannot be scheduled before it
	bool configured;
	struct wl_listener commit;
	// A submenu is a popup of a popup, and it is wired the same way
	struct wl_listener new_popup;
	struct wl_listener destroy;
	struct wl_list link; // wm.popup_watches
};

/*
 * Layer surfaces: a notification or a panel, which dwl's scenarios draw as one
 * (layer_shell_blur, layer_shell_panel). It is not a client: nothing focuses,
 * moves or decorates it, and the only effect it takes is the blur of the
 * backdrop behind it.
 */
struct layer_surface {
	struct wm *wm;
	int id;
	struct wlr_layer_surface_v1 *layer_surface;
	// The tree the compositor positions from the anchor, the margin and the
	// output: the protocol says where the surface goes, this is the node that
	// follows it
	struct wlr_scene_layer_surface_v1 *scene_layer;
	// The blur of the backdrop, a child of the same tree and below the
	// surface's own content, so a translucent notification samples what is
	// behind it
	struct wlr_scene_blur *blur;
	bool mapped;
	struct wl_listener commit;
	struct wl_listener map;
	struct wl_listener destroy;
	struct wl_list link; // wm.layer_surfaces
};

struct card_build {
	struct wm *wm;
	struct wlr_scene_tree *tree;
	// The window's own extent, which the card's rect scales
	int window_width, window_height;
	int width, height;
	bool empty;
};

/* --- input (a session, `--test` has none) -------------------------------- */

/* One keyboard of the session. A compositor can have more than one, and the seat
 * has to be told which of them is typing, so they are kept in a list rather than
 * assumed to be one. */
struct keyboard {
	struct wm *wm;
	struct wlr_keyboard *wlr_keyboard;
	struct wl_listener modifiers;
	struct wl_listener key;
	struct wl_listener destroy;
	struct wl_list link; // wm.keyboards
};

/* ---- what each file offers the others ---- */

/* main.c */
void wm_fini(struct wm *wm);
int env_int(const char *name, int fallback);

/* animation.c */
extern const char *animation_source;
extern const char *animation_close_source;
int64_t animation_now(struct wm *wm);
void animation_set_slot(struct wm *wm, struct wlr_scene_node *node,
		bool closing, const struct fx_animation_parameters *parameters);
bool animation_update(struct wm *wm);
// A copy of a visible subtree, its buffers locked: what a fade can run on once
// the original is gone. NULL for a node that is not drawn
struct wlr_scene_node *snapshot_node(struct wlr_scene_node *node,
		struct wlr_scene_tree *parent);
// Starts the fade-out of a window that is leaving, false when there is nothing
// to animate (no `animations`, no animation pass) or nothing to copy
bool close_animation_start(struct wm *wm, struct client *client);

/* output.c */
void perf_timer_release(struct wm *wm, struct perf_timer *slot);
void handle_output_frame(struct wl_listener *listener, void *data);
bool write_ppm(struct wlr_renderer *renderer, struct wlr_buffer *buffer,
		const char *path);
void handle_output_commit(struct wl_listener *listener, void *data);
void handle_output_destroy(struct wl_listener *listener, void *data);
// Replaces the backdrop of every output, and takes what `next` owns
void wallpaper_apply(struct wm *wm, struct wallpaper *next);
void add_output(struct wm *wm, struct wlr_output *wlr_output);
void handle_new_output(struct wl_listener *listener, void *data);
// `monitor <name> off`: out of the layout and out of the scene, still here
bool output_set_off(struct wm *wm, struct output *output, bool off);
// Whether that name is one the session keeps switched off, on this run or in
// the config file. An output that comes back on a cable starts from here
bool monitor_off_named(struct wm *wm, const char *name);
void monitor_off_name_set(struct wm *wm, const char *name, bool off);
// Switches off the outputs the names above ask for, as far as another screen is
// left to draw: what a config line does at startup and on a reload, and what a
// `monitor on` does not undo
void monitors_off_apply(struct wm *wm);
// The first output that draws: what a command reaches for when nothing names
// one, because an output that is off commits no frames
struct output *first_output(struct wm *wm);

/* effects.c */
void set_corner_radii(struct wlr_scene_buffer *buffer, int sx, int sy,
		void *data);
bool corner_radii_is_empty(struct fx_corner_radii radii);
struct fx_corner_radii corner_radii_grow(struct fx_corner_radii radii,
		int grow);
void client_clear_border(struct client *client);
void client_clear_effects(struct client *client);
void client_apply_focus(struct client *client);

/* client.c */
bool client_visible(struct wm *wm, struct client *client);

/* wm.c */
void spawn_command(const char *command);
int workspace_top(struct wm *wm);
void wm_set_focus(struct wm *wm, int id);
// dwl's client_decorated(): whether a window is drawn with a frame at all, which
// is the border, the corner radius and the shadow together
bool client_decorated(struct client *client);
// The width of that frame: the configured border, or none for a window that has
// no decorations — and the layout gives an undecorated window the space
int client_border(struct client *client);

/* client.c */
void notify_preferred_scale(struct wm *wm, struct wlr_surface *surface);

/* effects.c */
struct wlr_box client_box(struct client *client);
struct wlr_box client_frame_box(struct client *client);
void client_apply_effects(struct client *client);
void effects_refresh_frames(struct wm *wm);

/* client.c */
void handle_client_map(struct wl_listener *listener, void *data);
void handle_client_unmap(struct wl_listener *listener, void *data);

/* popup.c */
void check_popup_wait(struct wm *wm);
void handle_popup_destroy(struct wl_listener *listener, void *data);

/* effects.c */
void popup_update_blur(struct popup_watch *watch);
void popup_apply_effects(struct popup_watch *watch);

/* popup.c */
void handle_popup_initial_commit(struct wl_listener *listener,
		void *data);
struct popup_watch *watch_popup(struct wm *wm,
		struct wlr_scene_tree *parent, struct wlr_xdg_popup *popup);
void handle_new_popup(struct wl_listener *listener, void *data);
void handle_popup_new_child(struct wl_listener *listener, void *data);

/* client.c */
void handle_client_commit(struct wl_listener *listener, void *data);
struct client *client_for_toplevel(struct wm *wm,
		struct wlr_xdg_toplevel *toplevel);
void client_apply_decoration_mode(struct client *client);
void handle_decoration_request_mode(struct wl_listener *listener,
		void *data);
void handle_decoration_destroy(struct wl_listener *listener, void *data);
void handle_new_decoration(struct wl_listener *listener, void *data);
void handle_client_initial_commit(struct wl_listener *listener, void *data);
void handle_client_destroy(struct wl_listener *listener, void *data);

/* wm.c */
void handle_new_toplevel(struct wl_listener *listener, void *data);

/* layer.c */
struct layer_surface *find_layer_surface(struct wm *wm, int id);
void layer_tree_raise(struct wm *wm, uint32_t layer);

/* effects.c */
void layer_surface_update_blur(struct layer_surface *layer_surface);
void layer_surface_apply_effects(struct layer_surface *layer_surface);

/* layer.c */
void arrange_layers(struct wm *wm, struct wlr_output *output);
void handle_layer_surface_map(struct wl_listener *listener, void *data);
void handle_layer_surface_commit(struct wl_listener *listener,
		void *data);
void handle_layer_surface_destroy(struct wl_listener *listener,
		void *data);

/* wm.c */
void handle_new_layer_surface(struct wl_listener *listener, void *data);

/* control.c */
void cmd_spawn_client(struct control *control, int argc, char **argv,
		void *data);
void cmd_settle(struct control *control, int argc, char **argv, void *data);
struct client *find_client(struct wm *wm, int id);
void cmd_signal_client(struct control *control, int argc, char **argv,
		void *data);
void cmd_move(struct control *control, int argc, char **argv, void *data);
int scale_round(int value, int from, int to);

/* card.c */
void card_track_outputs(struct wl_listener *listener, void *data);
void card_track_destroy(struct wl_listener *listener, void *data);
void card_track_buffer(struct card_track *track,
		struct wlr_scene_buffer *buffer);
void add_card_part(struct wlr_scene_buffer *source, int sx, int sy,
		void *data);
void card_clear(struct wm *wm);
bool card_build(struct wm *wm, struct client *client);

/* control.c */
void cmd_card(struct control *control, int argc, char **argv, void *data);
void cmd_card_clear(struct control *control, int argc, char **argv,
		void *data);
void cmd_card_outputs(struct control *control, int argc, char **argv,
		void *data);
void cmd_card_clip(struct control *control, int argc, char **argv,
		void *data);
void cmd_wait_mapped(struct control *control, int argc, char **argv,
		void *data);
void cmd_wait_committed(struct control *control, int argc, char **argv,
		void *data);
uint32_t parse_button(const char *name);
void cmd_pointer_press(struct control *control, int argc, char **argv,
		void *data);
void cmd_pointer_motion(struct control *control, int argc, char **argv,
		void *data);
void cmd_pointer_release(struct control *control, int argc, char **argv,
		void *data);
void cmd_wait_popups(struct control *control, int argc, char **argv,
		void *data);
void cmd_corner_radii(struct control *control, int argc, char **argv,
		void *data);
bool transform_from_name(const char *name, enum wl_output_transform *out);
void cmd_output_transform(struct control *control, int argc, char **argv,
		void *data);
void cmd_output_scale(struct control *control, int argc, char **argv,
		void *data);
void cmd_place(struct control *control, int argc, char **argv, void *data);
void cmd_remove_output(struct control *control, int argc, char **argv,
		void *data);
void cmd_output_mode(struct control *control, int argc, char **argv,
		void *data);
void cmd_monitor(struct control *control, int argc, char **argv, void *data);

/* effects.c */
void mark_blur_caches_dirty(struct wm *wm);

/* control.c */
bool parse_rgb(const char *text, uint32_t *out);
void cmd_set_wallpaper(struct control *control, int argc, char **argv,
		void *data);
void cmd_kill_wallpaper(struct control *control, int argc, char **argv,
		void *data);
void cmd_perf_start(struct control *control, int argc, char **argv,
		void *data);
void cmd_perf_frame(struct control *control, int argc, char **argv,
		void *data);
void cmd_perf_stop(struct control *control, int argc, char **argv,
		void *data);
void cmd_blur_cache(struct control *control, int argc, char **argv,
		void *data);
void cmd_border(struct control *control, int argc, char **argv,
		void *data);
void cmd_blur_rect(struct control *control, int argc, char **argv,
		void *data);
void cmd_frame_stats(struct control *control, int argc, char **argv,
		void *data);
void cmd_focus(struct control *control, int argc, char **argv, void *data);
void cmd_add_output(struct control *control, int argc, char **argv,
		void *data);
void cmd_dump_common(struct control *control, int argc, char **argv,
		struct wm *wm, bool natural);
void cmd_dump(struct control *control, int argc, char **argv, void *data);
void cmd_dump_partial(struct control *control, int argc, char **argv,
		void *data);
void cmd_set_effects(struct control *control, int argc, char **argv,
		void *data);

/* animation.c */
void client_start_animation(struct wm *wm, struct client *client,
		bool closing, int duration_ms);

/* control.c */
void cmd_animate(struct control *control, int argc, char **argv, void *data);
void cmd_animation_clock(struct control *control, int argc, char **argv,
		void *data);
void cmd_outputs(struct control *control, int argc, char **argv, void *data);
void cmd_output_dpms(struct control *control, int argc, char **argv, void *data);
void cmd_quit(struct control *control, int argc, char **argv, void *data);

/* wm.c */
void seat_set_focus_keyboard(struct wm *wm, struct client *client);

/* client.c */
struct client *client_at(struct wm *wm, double lx, double ly,
		struct wlr_surface **surface, double *sx, double *sy);

/* wm.c */
void process_cursor_motion_at(struct wm *wm, double lx, double ly,
		uint32_t time_msec);
void process_cursor_motion(struct wm *wm, uint32_t time_msec);
struct client *grabbable_at(struct wm *wm, double lx, double ly,
		struct wlr_box *geo);
void begin_drag(struct wm *wm, enum cursor_mode mode, uint32_t button);
void pointer_button(struct wm *wm, uint32_t time_msec, uint32_t button,
		enum wl_pointer_button_state state);
void drag_motion(struct wm *wm, double lx, double ly);
void handle_cursor_motion(struct wl_listener *listener, void *data);
void handle_cursor_motion_absolute(struct wl_listener *listener,
		void *data);
void handle_cursor_button(struct wl_listener *listener, void *data);
void handle_cursor_axis(struct wl_listener *listener, void *data);
void handle_cursor_frame(struct wl_listener *listener, void *data);
void workspace_switch(struct wm *wm, int index);
void workspace_move(struct wm *wm, struct client *client, int index);
// The config's rules, applied to a window: at map, and once more if the title
// that makes a rule match arrives after it
void rules_apply(struct wm *wm, struct client *client);
/* The settings of the workspace on screen, which are the ones the layout and the
 * layout keys read; `wm->workspace` is 1-based */
struct workspace *current_workspace(struct wm *wm);
void focus_last(struct wm *wm);
/* The end of a walk through the focus order: the next `swap` is a swap again,
 * from wherever the walk stopped. Letting go of the keyboard does this */
void focus_walk_end(struct wm *wm);
bool handle_keybinding(struct wm *wm, xkb_keysym_t sym, uint32_t mods);

/* The master column: its share of the width (dwl's `mfact`), how many windows
 * sit in it (dwl's `nmaster`), and dwl's zoom() */
void set_mfact(struct wm *wm, int step);
void inc_nmaster(struct wm *wm, int step);
void zoom(struct wm *wm);
void arrange_monocle(struct wm *wm, struct output *output);

/* "tile", "float", "monocle": the layout a name means, for the config file, the
 * `layout` action and the channel's command alike */
bool layout_from_name(const char *name, enum layout *layout);

/* control.c */
void cmd_key(struct control *control, int argc, char **argv, void *data);
void cmd_key_press(struct control *control, int argc, char **argv, void *data);
void cmd_key_release(struct control *control, int argc, char **argv,
		void *data);

/* wm.c */
void handle_keyboard_modifiers(struct wl_listener *listener,
		void *data);
void handle_keyboard_key(struct wl_listener *listener, void *data);
void handle_keyboard_destroy(struct wl_listener *listener, void *data);
void keyboard_create(struct wm *wm, struct wlr_input_device *device);
void handle_new_input(struct wl_listener *listener, void *data);
bool wm_input_init(struct wm *wm);
void place_client(struct wm *wm, struct client *client);
struct output *output_of_client(struct wm *wm, struct client *client);
void arrange_output(struct wm *wm, struct output *output);

/* control.c */
void cmd_workspace(struct control *control, int argc, char **argv,
		void *data);
void cmd_gaps(struct control *control, int argc, char **argv, void *data);
void cmd_focused(struct control *control, int argc, char **argv, void *data);
void cmd_out_gaps(struct control *control, int argc, char **argv, void *data);

/* wm.c */
void toggle_floating(struct wm *wm);
void client_set_fullscreen(struct wm *wm, struct client *client,
		bool fullscreen);
void client_set_tiled(struct client *client, bool tiled);
void client_set_state(struct wm *wm, struct client *client,
		enum window_state state);
void toggle_fullscreen(struct wm *wm);
void toggle_maximize(struct wm *wm);
void arrange(struct wm *wm);

/* effects.c */
void effects_refresh(struct wm *wm);
bool blur_cache_set(struct wm *wm, bool enable);
// The backdrop and the cached blur were cut for the box the output had; an
// output that changed size asks for them again
void output_effects_resized(struct wm *wm, struct output *output);


/* config.c */
void config_start(struct wm *wm);
void config_defaults(struct config *config);
void config_apply(struct wm *wm, const struct config *config, bool startup);
bool config_reload(struct wm *wm, char *err, size_t errlen);
void config_watch_start(struct wm *wm);
void config_autostart(struct wm *wm);
bool key_from_name(const char *name, xkb_keysym_t *sym);
const struct keybinding *keybinding_find(struct wm *wm, xkb_keysym_t sym,
		uint32_t mods);

/* "super+shift" to the bits a binding stores: any combination of the four
 * modifiers, in any order, and nothing else. */
bool modifiers_parse(const char *text, uint32_t *mods, char *err,
		size_t errlen);

/* control.c */
void cmd_animations(struct control *control, int argc, char **argv,
		void *data);
void cmd_reload(struct control *control, int argc, char **argv, void *data);
void cmd_layout(struct control *control, int argc, char **argv,
		void *data);
void cmd_pointer(struct control *control, int argc, char **argv,
		void *data);

/* main.c */
int main(int argc, char **argv);

#endif
