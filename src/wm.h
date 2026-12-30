/*
 * What every file of wet shares: the types, the constants, and what each
 * file offers the others. One header because a window, an output and the WM
 * point at each other in a cycle; the files are split by what they do.
 */
#ifndef WET_H
#define WET_H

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
#include <wlr/render/tracy.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/fx/warp.h>
#include <wlr/types/fx/spring.h>
#include <wlr/util/transform.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/backend.h>
#include <wlr/backend/session.h>

#include "config.h"
#include "monitor.h"
#include "background.h"
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_ext_background_effect_v1.h>
#include <wlr/types/wlr_ext_foreign_toplevel_list_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/types/fx/clipped_region.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_system_bell_v1.h>
#include <wlr/types/wlr_xdg_toplevel_icon_v1.h>

#include "desktop/desktop.h"
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_text_input_v3.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/xwayland/xwayland.h>
#include <wlr/util/log.h>
#include "control.h"

#define DEFAULT_WIDTH 1280

#define DEFAULT_HEIGHT 720


// The open animation's length, in milliseconds
#define DEFAULT_ANIMATION_MS 200

// Focus is the only decoration this WM has, and it has to be visible in a
// capture: the border of the focused window is blue, every other is grey.
// The shadow is drawn on top of a solid green background, because a shadow on
// black is invisible and "drew nothing" would look like "drew black".

/* A frame's timer can only be read once the GPU has finished that frame, and on
 * a slow GPU that is more than one frame later. With one timer the commit of the
 * next frame finished it before anything was read, the reading came back -1 and
 * the sample was dropped: a whole-output workload on the second card reported no
 * samples at all. Hence a ring - each measured frame gets its own timer, and the
 * reading is taken when the slot comes round again. Reusing a slot is also what
 * bounds how far the GPU may fall behind: the benchmark waits for the frame that
 * used it, so the queue cannot grow while the numbers are being taken. */
#define PERF_TIMERS 4
/* The title bar's buttons at its right end: close, max and minimize, in the
 * order they are drawn away from that end */
#define TITLEBAR_BUTTONS 3

struct wm;
struct desktop_entry;
struct modules;
struct layer_surface;
struct icon_theme;
struct icon_image;

struct perf_timer {
	struct wlr_scene_timer timer;
	// The frame this timer measured is on the GPU, waiting to be read
	bool measuring;
};

struct output {
	struct wm *wm;
	struct wlr_output *wlr_output;
	struct wlr_scene_output *scene_output;
	// The backdrop's node, replaced when the config or a scenario names another. It
	// lives in a tree of its own, so that replacing it cannot change the order
	// of the scene nodes — the cached blur below sits directly above this tree
	struct wlr_scene_tree *background_tree;
	struct wlr_scene_node *background;
	// The cached blurred backdrop, dwl's `blur_layer`: one node per output, above
	// the backdrop and below every window
	struct wlr_scene_optimized_blur *blur_cache;
	// The vignette over everything on this screen: one tree per output, above
	// the windows and below the bars and the lock, so that the corners of the
	// darkening fall where a fullscreen rect's would and the plates above stay
	// as bright as they were drawn. The rect is created when the config asks
	// for a strength, and the tree outlives it, like the backdrop's
	struct wlr_scene_tree *vignette_tree;
	struct wlr_scene_rect *vignette;

	// The part of the output the windows may use: the box minus what the layer
	// surfaces reserved with an exclusive zone, as arrange_layers() computes it.
	// Empty until the first arrange, and then the whole output
	struct wlr_box usable;

	// The launcher bar on this screen: the plate and one node per name, in a
	// tree of their own so the bar can be raised over the windows. NULL when
	// the config names no bar, which is the whole of what "no bar" is
	struct wlr_scene_tree *bar_tree;
	struct wlr_scene_rect *bar_plate;
	// The band of light a focus change sends across the plate: one rect, above
	// the icons, moved while `bar_focus_sweep` runs and disabled between
	struct wlr_scene_rect *bar_sweep;
	struct wlr_scene_buffer *bar_icon[BAR_ENTRIES];
	// The glow a press on that icon starts: the same picture, bigger and
	// faded, below the icon so the halo shows around it. Disabled between
	// presses, and NULL for a name with no picture
	struct wlr_scene_buffer *bar_glow[BAR_ENTRIES];
	// A square under a name whose picture the theme does not have: the place
	// to press, drawn where the icon would be. NULL for a name with a picture
	struct wlr_scene_rect *bar_slot[BAR_ENTRIES];

	// The infobar on this screen: its own tree, so it can be raised over the
	// windows like the launchbar and still be a plate of its own
	struct wlr_scene_tree *infobar_tree;
	struct wlr_scene_rect *infobar_plate;
	// One dot per workspace the session has, the current one lit. The array is
	// the ceiling of `workspaces`: the nodes past the count stay, disabled
	struct wlr_scene_rect *infobar_dot[WORKSPACES];
	// The notification list's badge, after the dots and the modules: dim when
	// nothing arrived since it was opened, lit when something did, critical when
	// one of those was. A press on it opens the list
	struct wlr_scene_rect *infobar_history;
	// The idle inhibitor's dot, after the badge: lit while the switch is on. A
	// press on it moves the switch, so the state has a place on the screen and
	// not only a key
	struct wlr_scene_rect *infobar_idle;
	// One line of text per module, after the dots. NULL while a module has
	// nothing to show, which is a slot that draws nothing
	struct wlr_scene_buffer *infobar_module[INFOBAR_MODULES];
	// One cell per minimized window of the workspace on screen, after the
	// urgent cell: the window's icon, drawn from the picture the client
	// resolved once (`client->taskbar_icon`). A press on one brings the window
	// back. NULL for a cell the bar has no window for
	struct wlr_scene_buffer *infobar_taskbar[INFOBAR_TASKBAR];
	// The square under each cell: a window whose application has no picture is
	// the square alone, which is the launcher's answer for a name the theme
	// does not have
	struct wlr_scene_rect *infobar_taskbar_slot[INFOBAR_TASKBAR];
	// The cell of the window that asked to be seen and is not on this
	// screen: its name, between the dots and the modules. A press on it
	// brings the workspace it is on. NULL until there is such a window, and
	// drawn from `wm->infobar.jump`, like the modules' lines
	struct wlr_scene_buffer *infobar_jump;

	// Switched off by `monitor <name> off` or by the config: out of the layout
	// and out of the scene, so nothing is drawn on it and the pointer cannot
	// reach it, and still here — `on` puts it back in its place in the order
	bool off;
	// Put out by `idle_dpms` and not by the file: the panel is dark, and the
	// scene and the layout are exactly as they were, so the first keystroke
	// gives back the same desktop
	bool idle_dark;

	// A place a client gave the screen (wlr-output-management's `--pos`): the
	// order places the other screens around this one instead of moving it. A
	// configuration that repeats the place the screen already has is not this,
	// so applying a mode does not freeze the layout
	bool placed;
	int placed_x, placed_y;

	// Where the output sits in the layout, as of the last time it was placed.
	// Compared on every frame commit: an output whose size changed (a mode set)
	// is put back in the layout, or it would keep the place `add_auto` gave it
	// for the size it used to have
	struct wlr_box box;

	// `perf`: one timer per frame that is still in flight
	struct perf_timer perf_timers[PERF_TIMERS];
	int perf_next;

	// A commit that failed leaves this output with no page flip armed, so the
	// frame event that brings the next frame never comes: this timer asks for
	// one again, and `last_failure` keeps the log to a line a second. The delay
	// doubles with the streak (see output_commit_failed()): a frame that missed
	// is asked for again at once, an output that cannot commit at all is asked
	// once a second instead of fifty times, and 0 is the delay of a streak that
	// has not begun
	struct wl_event_source *retry;
	int retry_ms;
	struct timespec last_failure;
	// When the streak of failed commits began, so that one that lasts longer
	// than a moment can be recovered by starting the output again (a page
	// flip that never completed keeps the kernel answering EBUSY)
	struct timespec failing_since;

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

// What the decoration nodes of a window were built for. The frame that a box
// change would produce is this, computed from the box and the config; when it is
// the one the nodes were made for, they can be resized and moved in place, and
// when it is not (a window that became fullscreen, a reload) the frame is built
// again. `sigma` is the shadow's blur radius, which is part of the node's size
struct frame_shape {
	bool valid;
	int border;
	int title;
	bool ring;
	bool shadow;
	bool glow;
	bool blur;
	float sigma;
	float glow_range;
	float glow_power;
	struct fx_corner_radii radii;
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
	// It asked to be activated while it was not on screen (xdg-activation), so
	// the infobar carries a cell that brings its workspace. Cleared by the
	// focus and by the switch that shows it: the cell is a window still
	// waiting, not a history of one that waited
	bool urgent;
	// Taken off the screen on purpose: the window is not drawn and the infobar
	// carries a cell for it, which is the way back. Only a float can be — a
	// tiled window's box is the layout's, and taking it out of the tile is what
	// another workspace already does
	bool minimized;
	// Pinned to the infobar: its cell is on every workspace and a press on it
	// shows the window's workspace and focuses the window. Toggled by the
	// icon at the left end of the window's own bar
	bool sticky;
	// The picture a cell of the infobar is drawn with: the `app_id`'s `.desktop`
	// entry, its `Icon=` in the config's theme, rasterised once at `icon_size`
	// and kept until the window goes. NULL when there is no icon to draw
	struct wlr_buffer *taskbar_icon;
	// The window's own picture for that cell, rendered from its scene node at
	// the cell's size when it is minimized (`thumbnail_capture()` in
	// `lib/thumbnail`). NULL when the render failed, and the icon stands in
	struct wlr_buffer *taskbar_thumb;
	// When the window landed in its cell (`client_animation_stop()`), which is
	// what the cell's icon swells from for `animations[minimize]` ms: 0 is a
	// cell at rest
	int64_t taskbar_pop_ms;
	// Out of the layout: the window keeps the geometry it has and `arrange()`
	// leaves it alone (Super+f, or a dialog that asks to float)
	bool floating;
	// Lifted out for the layout's own drag: `floating` is on for the length of
	// the gesture, but this is not a window taken out of the tiling — it goes
	// back into the order when the button is let go, so it does not get a
	// float's decorations (the bar), just the picture of a lifted window
	bool reordering;
	// The rules are still waiting for a title: a rule that matches on one cannot
	// be applied to a window that has not said what it is called yet, and the
	// first title that does match is the only chance the rules get — a browser
	// changes its title on every page, and re-applying them would drag a window
	// the person moved back to where the rule wanted it
	bool rules_pending;
	// The rules ask about a title the window has not given yet, so the window
	// is not in the layout: it is drawn where a float would be, and the layout
	// takes it when the name arrives. Taking it in now and out again when the
	// title names the rule is two boxes a frame apart — the flick, with the
	// wallpaper showing between them (see rules_await_title())
	bool rules_wait;
	// While `rules_wait` is true, a matching title rule names a workspace: the
	// window is not drawn on the current workspace until the title decides,
	// because a Private Browsing window would otherwise appear here for a few
	// frames and then vanish to its workspace
	bool rules_hidden;
	// When that wait ends on its own, on the monotonic clock: a client that
	// never says what it is called has to reach the layout anyway
	int64_t rules_wait_until;
	// When the one-shot rules still waiting for the other half of the name
	// (an xdg client may send its title before its app_id) stop waiting and
	// settle: the same clock as the title wait, 0 when settled
	int64_t rules_pending_until;
	// The rules that have matched this window once, one bit per rule: a
	// non-`follow` rule with a title that has not matched yet may still catch
	// the window when its title changes (a browser names itself in two steps),
	// and one that has matched is spent — a later rename does not apply it again
	uint32_t rules_matched;
	// A rule with `spawn` matched this window: the script ran for it (or was
	// held back by the grace window) and `state` says so. Set once, so a
	// follow rule cannot run the script twice for one window
	bool rule_spawned;
	// The size the client gave itself when it mapped, before the layout
	// configured it: the tiled place takes it away, and a rule that only arrives
	// with the title gives it back when it floats the window
	struct wlr_box wanted;
	// The `titlebar` a rule gave this window, -1 for the file's own: a bar is a
	// decoration of the window, and a browser's own windows may want different
	// answers from the one global setting
	int titlebar_rule;
	// The box this window has already had the bar's height taken off it
	// (`float_bar_make_room()`): a fullscreen window loses its bar node, and the
	// frame it comes back to still has the room, so the node is not the
	// question to ask — the box is
	bool bar_room;
	// The rules' per-window values: effects overrides (-1 inherits the file's
	// opacity/blur/shadow), the initial float size and place (0/NONE is the
	// file's `placement`), and the sticky state and window state a rule asks
	// for. They stay on the window after the rule's one-shot decision; only a
	// `follow` rule writes them again when the title changes.
	int rule_opacity;
	int rule_blur;
	int rule_shadow;
	int rule_invert;
	int rule_float_width;
	int rule_float_height;
	int rule_float_x;
	int rule_float_y;
	enum rule_pos rule_float_pos;
	bool rule_sticky;
	enum window_state rule_state;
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
	// The box a floating window has of its own: the group's node and the size it
	// is configured to, which is the same box `state` prints as `geom`. Kept
	// while the window is out of the layout and given back when it leaves again,
	// so a float that was moved or resized is the same box after a round through
	// the tiling — the tile's box is the layout's answer, not the window's
	struct wlr_box float_box;
	// "Never floated" and "floated, and its corner is where a person put it" are
	// two different things, and 0,0 is a place a window can be
	bool float_box_set;
	// Whether the window has been drawn in a box yet: the first box the layout
	// gives it is where it appears, not a slide from the corner its buffer had
	// before (`client_ask_box()` in wm.c, `handle_client_map()` in client.c)
	bool has_box;
	// The box the window is being drawn in on its way to the one the layout gave
	// it: `to` is where it is going, `from` where it set off, `shown` what the
	// last frame drew (see client_animation_start() in animation.c). Nothing here
	// is read unless `running` is set: without an animation the window is at
	// `asked`, and the group's node is where the setters put it
	struct {
		bool running;
		// The slide takes the window off the screen rather than to a box the
		// layout gave it: at the end it is not drawn, and the workspace it left
		// puts it back when it comes on screen again (`client_animation_leave()`)
		bool leaving;
		struct wlr_box from;
		struct wlr_box to;
		struct wlr_box shown;
		int64_t start_ms;
		int duration_ms;
		// The tile's own arc, when `tile_spring` is on: four springs — x, y,
		// width and height — stepped with the frame's interval toward `to`,
		// instead of the eased clock. The blur and the frame follow the box
		// animation_apply() builds, so they stay rectangular and aligned.
		// `last_ms` is the frame the springs were stepped from: the clock is
		// the WM's, and the interval is the change since the last step.
		bool spring;
		struct wlr_fx_spring springs[4];
		int64_t spring_last_ms;
	} anim;
	// A workspace switch in its fade form: the windows of the workspace leaving
	// fade to black in the first half and are then hidden, the ones arriving are
	// hidden until the second half and fade in from black. The clock belongs to
	// the WM so both halves and every window share one progress.
	struct {
		bool running;
		bool incoming;
	} ws_fade;
	// The handle a bar sees this window through
	// (foreign-toplevel-management), NULL until the window maps: a toplevel
	// that never draws is not in the list anybody switches with
	struct wlr_foreign_toplevel_handle_v1 *foreign;
	// The screen the handle was last told about, so the enter/leave pair goes
	// out on a change and not on every arrange
	struct wlr_output *foreign_output;
	struct wl_listener foreign_activate;
	struct wl_listener foreign_close;
	struct wl_listener foreign_fullscreen;
	struct wl_listener foreign_maximize;
	// The same window in ext-foreign-toplevel-list, which is the list a
	// screenshot program reads to learn the identifier it then names in `grim
	// -T`. A second handle for a second protocol, NULL until the window maps
	struct wlr_ext_foreign_toplevel_handle_v1 *capture_handle;
	struct wl_listener capture_handle_destroy;
	// For signal_client: the test client changes its buffer on SIGUSR1, which
	// is how a scenario changes the content without depending on time
	pid_t pid;
	// The window's own shell: a Wayland one (xdg-shell) or an X11 one, and
	// exactly one of the two is set. An X11 window has no xdg toplevel to ask
	// for its size, its app_id or its title, so every place that needs one of
	// those asks client_surface(), client_app_id() and client_title() instead of
	// the toplevel, and the branches that are xdg-only (a tiled state, a
	// decoration, a popup, an initial configure) are the ones guarded on it
	struct wlr_xdg_toplevel *toplevel;
	struct wlr_xwayland_surface *x11;
	// The X11 window's surface goes before the window does — at an unmap, and at
	// the end of the session when Xwayland disconnects — and the client goes with
	// it: every listener this WM put on the surface has to be off it by the time
	// wlroots frees it, which is what this event is for
	struct wl_listener dissociate;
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
	// The glow ring outside the window, when the config asks for one
	struct wlr_scene_shadow *glow;
	// The black card under the window's content in the theater mode: the
	// strength the window is drawn at is then over black and not over the
	// wallpaper, which is the difference between a quieter window and a
	// see-through one. A child of the group, placed below the content and above
	// the blur, so it covers exactly what the window covers
	struct wlr_scene_rect *dim;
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
	// What the decoration nodes were made for. A frame whose set would come out
	// the same can be moved and resized in place instead of destroyed and built
	// again, which is what a slide does on every frame (client_frame_follow())
	struct frame_shape frame_shape;

	// The title bar: its background, the line of text in it and the buttons
	// (close, max, minimize, in that order from the bar's right end) at its
	// right end. The nodes live in the window's group, above the window itself
	// and behind the border, and they are rebuilt with the rest of the
	// decorations; the text is redrawn on its own when the window renames
	// itself, because a browser does that on every page
	struct wlr_scene_rect *titlebar;
	struct wlr_scene_buffer *titlebar_text_node;
	struct wlr_scene_rect *titlebar_button[TITLEBAR_BUTTONS];
	// The window's icon at the bar's left end: the slot under a window whose
	// application has no picture, the picture itself, and the buffer kept
	// across rebuilds (owned here, dropped on destroy)
	struct wlr_scene_rect *titlebar_icon_slot;
	struct wlr_scene_buffer *titlebar_icon_node;
	struct wlr_buffer *titlebar_icon;
	// The title the text node was drawn from, so a rename that says the same
	// thing does not redraw it — and whether it was drawn for the focused state
	// or the other one, which is a different colour
	char titlebar_title[256];
	bool titlebar_title_focused;
	// The text area the line above was laid out for: a bar narrower than this
	// has to draw it again, because the ellipsis is where the bar ends
	int titlebar_title_width;
	// Which button the pointer is on (0 close, 1 max, -1 neither): the one it
	// is on shows its colour, the other stays at rest
	int titlebar_hover;
	// The band of light `titlebar_sweep` starts: a rect over the bar, disabled
	// between sweeps, and where the sweep is in it — 0 at the left end and 1 at
	// the other. Nothing here is read unless `titlebar_sweep_running` is set
	struct wlr_scene_rect *titlebar_sweep;
	bool titlebar_sweep_running;
	int64_t titlebar_sweep_start_ms;
	float titlebar_sweep_progress;
	// Whether the last paint asked for the sweep was for a window that already
	// had the focus: the same focus is not a new one, so the band does not run
	// again for a click on the window in use
	bool titlebar_sweep_was_focused;

	bool mapped;
	unsigned commit_count;
	// `layout` configured this window and is waiting for the commit that acks
	// the configure, so the command can answer when the geometry is in place
	bool arrange_pending;
	// The size the last configure carried. A client that rounds itself down
	// draws smaller than the box it was given and is asked for the same size
	// again on every arrange; a configure that repeats it is one the client
	// has nothing to answer (see place())
	int configured_width, configured_height;
	// The first commit that can be the ack of the configure above waited for:
	// the arrange that runs while the client's own commit is being handled (the
	// map) sends a configure from inside that commit, and that one is already
	// past by the time it could answer it (see place())
	unsigned arrange_ack;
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
	// The strength the window is drawn at now, and the ramp it is on: the focus
	// (and the theater mode) moves the target, `animations` is the length of
	// the move, and `opacity_to` is what says whether a new focus asks for a
	// new ramp or the one already running is heading where it should
	float opacity;
	float opacity_from;
	float opacity_to;
	bool opacity_running;
	int64_t opacity_start_ms;
	int opacity_duration_ms;
	// How much of the focus the ring is showing, 0 for the unfocused colour and
	// 1 for the focused one, and the ramp that gets it there: the same shape as
	// the strength above, and the same `animations` behind it, but nothing of
	// the window is touched — the ring is four rects and a bar, and a frame of
	// the ramp is a colour written into them
	// ...and how far the walk has got, 0..1, which is the front's place across
	// the frame when the transition is a sweep: the strength says which colour,
	// this says how much of the frame it has
	float focus_progress;
	float focus_strength;
	float focus_from;
	float focus_to;
	bool focus_running;
	int64_t focus_start_ms;
	int focus_duration_ms;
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
	// An X11 window's ConfigureRequest, which the WM has to answer (X11 only:
	// xdg-shell has no such request)
	struct wl_listener request_configure;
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
	// A resize of a tiled window, which is the split between the master column
	// and the stack moving rather than the window's own edges
	CURSOR_MFACT,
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

/* What a runtime file contained when it was last read or written. The watcher
 * compares the content hash with the file now, so two edits in the same tick
 * with the same length are still two edits, and a `rename` over the path is
 * never mistaken for the compositor's own write: `present` is part of it, so a
 * file that did not exist and now does counts as one. */
struct config_stamp {
	bool present;
	unsigned long long hash;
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
	// The token a launch is about to hand to its program, and the one wlroots
	// destroys when it is used: kept here so the next launch replaces it
	// instead of leaving it in the pool until the display goes away
	struct wlr_xdg_activation_token_v1 *pending;
};

struct cursor_shape {
	struct wm *wm;
	struct wlr_cursor_shape_manager_v1 *manager;
	struct wl_listener request_set_shape;
};

struct toplevel_icon {
	struct wlr_xdg_toplevel_icon_manager_v1 *manager;
};

/* The list of windows a bar reads (foreign-toplevel-management-v1). The manager
 * is the global; the handles live on the clients, one each. */
struct foreign_toplevels {
	struct wm *wm;
	struct wlr_foreign_toplevel_manager_v1 *manager;
};

struct text_input {
	struct wlr_text_input_manager_v3 *manager;
};

/* The screens a client reads and changes (wlr-output-management-unstable-v1),
 * which is what `wlr-randr` speaks. The protocol's objects are wlroots'; what is
 * here is the answer to "what is the configuration now" and what to do with the
 * one a client sends. */
struct output_management {
	struct wm *wm;
	struct wlr_output_manager_v1 *manager;
	struct wl_listener apply;
	struct wl_listener test;
};

/* Screenshots asked for over the socket: ext-image-copy-capture, the sources an
 * output and a window are photographed through, and the toplevel list that names
 * the window. The handles live on the clients, one each. */
struct capture {
	struct wm *wm;
	struct wlr_ext_foreign_toplevel_list_v1 *list;
	struct wlr_ext_foreign_toplevel_image_capture_source_manager_v1 *toplevels;
	struct wlr_ext_output_image_capture_source_manager_v1 *outputs;
	struct wl_listener capture_request;
	struct wl_listener output_capture_request;
};

struct system_bell {
	struct wm *wm;
	struct wlr_xdg_system_bell_v1 *manager;
	struct wl_listener ring;
};

/* The notification list the infobar's badge opens: the messages that have left
 * the plate, newest first. It lives in memory and dies with the session, and the
 * cap is the whole of the trimming — the twenty-first message pushes the oldest
 * out. No file: a message on disk is one whose action, icon and sender are gone,
 * and whose body is private. */
#define NOTIFY_HISTORY 20
#define NOTIFY_HISTORY_APP 64
#define NOTIFY_HISTORY_TEXT 512

struct history_entry {
	// The application's name for itself (the bus's `desktop-entry`), which is
	// where the plate takes its icon from
	char app[NOTIFY_HISTORY_APP];
	// The summary and the body on one line, as the plate drew it
	char text[NOTIFY_HISTORY_TEXT];
	// The bus's `urgency` hint: 0 low, 1 normal, 2 critical. An int and not
	// `enum notify_urgency`, which is declared below this struct
	int urgency;
};

/* The seam a dragged window makes when it sticks to another window: the line
 * between their frame boxes (`vertical`: fixed x, spanning y; otherwise fixed y,
 * spanning x), and where the two windows overlap along it. */
struct weld_contact {
	bool valid;
	bool vertical;
	int line;
	int start;
	int end;
	int client_id;
	int other_id;
};

// The weld's trail is a row of pieces along the seam, and the sparks are one
// node each: the config's maximum is the array size, so no snap allocates
#define WELD_TRAIL_PIECES 24
#define WELD_MAX_SPARKS 32

struct weld_state {
	// The seam the tree was built for, kept so a motion that is still on the
	// same edge does not restart the animation
	struct weld_contact contact;
	bool contact_valid;
	// The seam the drag is on while the drawn frame is still closing the gap:
	// a warp model can trail behind the logical box after the snap
	struct weld_contact pending;
	bool pending_valid;
	struct wlr_scene_tree *tree;
	int64_t start_ms;
	int duration_ms;
	int trail_ms;
	bool vertical;
	int line, start, end;
	struct wlr_scene_rect *trail_halo[WELD_TRAIL_PIECES];
	struct wlr_scene_rect *trail_core[WELD_TRAIL_PIECES];
	struct wlr_scene_rect *halo;
	struct wlr_scene_rect *core;
	struct wlr_scene_rect *bloom_halo[2];
	struct wlr_scene_rect *bloom_core[2];
	struct wlr_scene_rect *spark[WELD_MAX_SPARKS];
	int spark_count;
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
	// `ext-idle-notify-v1`, and the switch that keeps it quiet: the notifier
	// itself, the timer that puts the switch out again, and whether it is on.
	// The notifier is ours to feed — a compositor that never calls
	// `idle_activity()` is one where nothing ever goes idle
	struct wlr_idle_notifier_v1 *idle_notifier;
	struct wl_event_source *idle_timer;
	bool idle_inhibited;
	// `idle-inhibit-unstable-v1`: a client that says it must not go idle (a
	// video, a browser tab). Only a *visible* one counts — a minimized window
	// is nobody's — and it quiets the timers below like the switch above does
	struct wlr_idle_inhibit_manager_v1 *idle_inhibit;
	struct wl_list idle_inhibitors; // idle_inhibitor.link
	struct wl_listener idle_new_inhibitor;
	// wlroots asserts that nothing listens to the manager when the display goes:
	// this is the listener that takes the other one off
	struct wl_listener idle_inhibit_destroy;
	// The session's own clock (`idle` and `idle_dpms` in the file): one timer
	// per line, in the order the file gives them, and whether the screens are
	// out because one of them fired
	struct wl_list idle_timers; // idle_timer.link
	bool idle_dark;
	// Which answer last kept the timers quiet, as a line for the log: an
	// empty string when none did. A clock that fires every five minutes over
	// the same film says nothing new, so it is logged when it *changes*
	char idle_quiet[96];
	struct clipboard clipboard;
	struct activation activation;
	struct cursor_shape cursor_shape;
	struct toplevel_icon toplevel_icon;
	struct text_input text_input;
	struct foreign_toplevels foreign;
	struct capture capture;
	struct output_management output_management;
	struct system_bell system_bell;
	struct control *control;
	// The bar's command modules: their timers, their children and the lines
	// they last printed. NULL when the config names none
	struct modules *modules;

	// A session: a compositor with input and outputs of its own, not the fixture a
	// scenario drives. The tests leave all of this NULL and off, so nothing here
	// can change what a capture shows
	bool wm_mode;
	struct wlr_cursor *cursor;
	struct wlr_xcursor_manager *cursor_mgr;
	// `wl_pointer.set_cursor`, the image a client (a game) draws for itself
	struct wl_listener request_set_cursor;
	// The theme and the size the manager above was made for, straight from the
	// file: `cursor_theme` empty is the system's theme
	char cursor_theme[CURSOR_THEME];
	// Whether the image on the pointer is one a client set (`set_cursor`), and
	// so an image that has to be taken back when the pointer leaves it
	bool cursor_client_image;
	int cursor_size;
	// Key autorepeat, from the file: the delay in ms before the first repeat and
	// the rate in Hz after it, which is what every keyboard is given
	int repeat_delay;
	int repeat_rate;
	// The pointer's scroll, as a multiplier on what the device reports: 1 is what
	// libinput sent
	float scroll_speed;
	// Whether a scroll over a window gives it the keyboard focus
	bool focus_on_scroll;
	// Whether the pointer entering a window gives it the keyboard focus without
	// a click (dwl's `sloppyfocus`), read where the pointer moves
	bool sloppy_focus;
	// The pointer device's own settings, as the file gives them: -1 is unset
	// (the device keeps libinput's default). Applied where a pointer arrives
	// and again when the config reloads (`pointer_devices_apply()`)
	int tap_to_click;
	int tap_and_drag;
	int natural_scroll;
	int left_handed;
	enum accel_profile accel_profile;
	float accel_speed;
	// The window the pointer is over, for the focus a click gives, 0 for none,
	// and whether the point was over one of its surfaces rather than over a
	// decoration (a border, a shadow): over a surface the client gets the events
	int pointer_client;
	bool pointer_on_surface;
	// The layer surface the pointer is over, 0 for none: a panel or a menu takes
	// the pointer like a window does, and a click on one that asked to be
	// focused gives it the keyboard
	int pointer_layer;
	struct wl_list keyboards; // struct keyboard.link
	// The pointers, for the libinput settings a reload has to reapply
	struct wl_list pointer_devices; // struct pointer_device.link
	// What a Super-drag is doing, the window it grabbed and the geometry that
	// window had when the grab began
	enum cursor_mode cursor_mode;
	struct client *grabbed;
	int grab_x, grab_y;
	struct wlr_box grab_geo;
	// Which edges a resize moves: the ones the grab was near
	bool grab_left, grab_top;
	// The invisible band around a floating window's edge the pointer is in, as
	// the bits of a resize: 1 left, 2 right, 4 top, 8 bottom. The band is what
	// shows the resize cursor and what a press grabs, without a key
	uint32_t pointer_edges;
	// A double click on a title bar: the window and the press before this one,
	// so the second press maximizes it instead of dragging it again
	int titlebar_click_client;
	uint32_t titlebar_click_time;
	// Where the pointer is, in layout coordinates: the fixture has no cursor to
	// ask, so the point the device (or a scenario's command) moved it to is kept
	double pointer_x, pointer_y;
	// The workspace on screen, 1-based; the digit keys switch it
	int workspace;
	// The one before it, which the digit key of the workspace on screen goes
	// back to: pressing the key you are already on is a toggle, not a no-op
	int previous_workspace;
	// What a person calls each workspace, from the config; empty means the
	// number is the name
	char workspace_name[WORKSPACES][WORKSPACE_NAME];
	// The keys, defaults plus whatever the config file rebound
	struct keybinding bindings[MAX_BINDINGS];
	int binding_count;
	// The config file this compositor read, and the one `reload` reads again;
	// `$WET_CONFIG` when the config is the env string itself, which has no
	// file and no stamp
	char config_path[PATH_MAX];
	bool config_inline;
	// No source was read at all: no `$WET_CONFIG`, no file in the XDG
	// directory. A config that is there and does not parse is not this — that
	// one has a toast saying which line is wrong (src/welcome.c)
	bool config_none;
	// The file as the last read found it. Nothing watches it: it is read at
	// startup and on `reload`, and the file that moves a running session is
	// the settings one below
	struct config_stamp config_stamp;
	// The settings themselves, as the file and the defaults left them: the
	// `settings` file writes this with the numbers a channel command has moved
	// since, which is why a knob set at runtime is one field, not two
	struct config config;
	// $XDG_RUNTIME_DIR/wet/state (what is happening now) and .../settings
	// (the config in effect), empty when there is no runtime directory to write
	// in. `state` is output only; `settings` is written and read, because it is
	// the live way into a running session
	char state_path[PATH_MAX];
	// Bumped on every write of `state`, and written on its second line with
	// this process's pid: a poller compares the number with the one it read
	// before, and `--ls` can tell a state left by a session that ended
	unsigned long long state_seq;
	char settings_path[PATH_MAX];
	// `.../session` is the workspaces and windows in a form that is both read
	// and written, like `settings`; `state` is the output-only view
	char session_path[PATH_MAX];
	// `.../rules`: extra `rule = ...` lines written by a script, read and
	// watched like `settings` and applied after the config file's rules
	char rules_path[PATH_MAX];
	// The settings and session files as this compositor last wrote them, and
	// the watcher that reads them again when somebody else changed them (see
	// runtime_start()): a write of our own is not an edit, and the stamp is how
	// the watcher knows. The inotify fd on the `wet/` directory is the prompt
	// path (a save applies at once); the timer is the slow safety net
	struct config_stamp settings_stamp;
	struct config_stamp session_stamp;
	struct config_stamp rules_stamp;
	struct wl_event_source *settings_watch;
	int settings_watch_fd;
	struct wl_event_source *settings_dir_watch;
	// The OSD drop directory, $XDG_RUNTIME_DIR/wet/osd (src/runtime.c): a
	// file written there is shown as an OSD and removed when its time is up.
	// Files found together wait in this queue, oldest first, and are shown
	// one after another; `osd_current` is the file on screen now
	char osd_dir[PATH_MAX];
	int osd_watch_fd;
	struct wl_event_source *osd_watch;
	struct wl_event_source *osd_timer;
	char *osd_queue[16];
	int osd_queue_count;
	char *osd_current;
	// The panel that is waiting for the grace before it is brought back: a
	// cable that blips is not a screen that is gone (see outputs_revive_soon())
	struct wl_event_source *revive_timer;
	// The `exec` lines, run once when the socket exists; a reload replaces the
	// list but does not run it again
	char autostart[MAX_AUTOSTART][BINDING_COMMAND];
	int autostart_count;
	// The outputs switched off by name: the config's `monitor` lines and the
	// channel's `monitor off`. A name stays here while the output does not draw,
	// so one that comes back on a cable starts switched off, and `monitor on` is
	// what takes it out
	struct monitor_names monitors_off;
	// The rules in force: read from the file and copied here by config_apply(),
	// because a client that maps asks what to do with it and a reload is not a
	// reason to walk the file again
	struct rule rules[MAX_RULES];
	int rules_count;
	// For each `tiled_first` rule, the client id that took its one tiled place,
	// 0 when nobody has: the window that floats because another one already
	// took it is what the rule is for, and the place comes free again when that
	// window dies (client_destroy())
	int rule_first[MAX_RULES];
	// When each `spawn` rule last ran a script, on the monotonic clock: a
	// window that matches inside the grace window is the one the script opened
	// and does not start it again, which is what keeps a rule from looping
	int64_t rule_spawn_time[MAX_RULES];
	// The one timer the clients waiting for a title share (rules_wait): armed
	// for the earliest of their deadlines, made the first time one waits
	struct wl_event_source *rules_timer;
	// The WM's modifier held, from the keyboard's modifiers: a drag needs it, and
	// the device path reads it from the same place a keybinding does
	bool mod_held;
	// Which modifier that is, from the config's `mod`
	uint32_t mod_key;
	// The modifiers held as a whole, for the drag that takes a window out of the
	// layout: `mod` and the file's `drag_float_mod` together
	uint32_t held_mods;
	// Which modifier that other drag asks for, from `drag_float_mod`
	uint32_t drag_float_mod;
	// The drag in progress is the layout's, not a float's: on the release the
	// window goes back into the tiling order where the pointer left it
	bool reorder;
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
	// XWayland, started lazily: the server only runs once an X11 client
	// connects, so a session that has none pays for a listener and a socket.
	// NULL when wlroots has no XWayland support in this build
	struct wlr_xwayland *xwayland;
	struct wl_listener xwayland_ready;
	struct wl_listener xwayland_new_surface;
	struct wl_listener xwayland_destroy;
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
	// The launcher bar: the entries the file named, resolved once when it is
	// applied, and the picture each name rasterised to. Count 0 is no bar
	struct {
		struct desktop_entry entry[BAR_ENTRIES];
		struct wlr_buffer *image[BAR_ENTRIES];
		int count;
		// How much of the bar is out: 1 is fully shown, 0 is out of the
		// screen. `target` is where it is going, `from` what it was when the
		// target changed, and `since` the clock at that moment
		double progress, target, from;
		int64_t since;
		// The wave: which icon the pointer is on (-1 for none), and how far each
		// icon's swell has come, 0..1 — one number per icon, because the pop is
		// the icon the pointer landed on springing up, and its neighbours are
		// on their own way down. `pop_from` is where each icon was when the ramp
		// started, `pop_since` when it did: the same clock as the slide, so the
		// two move together. `on_plate` is the state `under` cannot tell apart
		// from the gap between two icons — a pointer that comes onto the plate
		// in a gap still starts the swell. The swell itself is read from where
		// the pointer is along the plate, so the last position the icons were
		// placed for is kept too: a pointer that moved is icons that move,
		// whatever `under` says
		int under;
		bool on_plate;
		double pop[BAR_ENTRIES], pop_from[BAR_ENTRIES];
		int64_t pop_since;
		// The glow a press starts: how bright each icon's halo is (0..1), when
		// the press came, and whether one is running at all — the clock is a
		// number a test pins to 0, so it cannot be the flag. The amp is kept
		// because the frame that ends a glow is the frame that puts the node
		// away
		double glow[BAR_ENTRIES];
		int64_t glow_since[BAR_ENTRIES];
		bool glow_on[BAR_ENTRIES];
		// The sweep a focus change starts: how far the band has gone, 0..1, when
		// it started, and whether one is running at all. Nothing is built for
		// it — one rect per output is moved and then put away
		double sweep;
		int64_t sweep_since;
		bool sweeping;
		double placed_x, placed_y;
		bool placed;
	} bar;
	// The infobar's module slots, one picture per module, shared by every
	// output's node: one drawing, N screens. NULL is a slot with nothing to
	// show. The workspace dots are rects of the outputs and keep nothing here
	struct {
		struct wlr_buffer *image[INFOBAR_MODULES];
		// The urgent window's line, one drawing for every screen's cell like
		// the modules' lines. NULL when no window is waiting
		struct wlr_buffer *jump;
		// The minimized windows the cells stand for, in the order they get one,
		// and how many there are: the cells' width on the plate and the press
		// that brings a window back are read from this, not from the list
		int taskbar_count;
		int taskbar_client[INFOBAR_TASKBAR];
		// The id of the window that line belongs to, 0 for none: the cell's
		// width on the plate and the press that brings its workspace are read
		// from this, not from the client list
		int jump_client;
		// The slide: 1 when the plate is on the screen, 0 when it is away
		// past its own edge, and the ramp between the two — the launcher
		// bar's clock and curve, so the two bars move together. `from` and
		// `since` are where and when the ramp started
		double progress, target, from;
		int64_t since;
		// The title of the cell under the pointer: a plate of ours above the
		// bar, the calendar's shape in another errand. The cells say the
		// application and two windows of it have the same picture, so the
		// whole title is what a hover can add. `cell` is the index on the row
		// the popup hangs from (-1 for none) and `client` the window it names;
		// `waiting` is the delay running, so a pointer crossing the row does
		// not flash every title it passes
		struct {
			struct wlr_scene_tree *tree;
			struct wlr_box box;
			int cell, client;
			struct wl_event_source *timer;
			bool waiting;
		} tip;
	} infobar;
	// The calendar a press on the module `infobar_calendar` names opens: the
	// WM's own popup, above the bar it hangs from. `box` is where it is drawn,
	// for the pointer's click test — while it is up, every press is its own
	struct {
		struct wlr_scene_tree *tree;
		struct wlr_box box;
		bool open;
		// The month on show, for the log and the dump
		int month, year;
	} calendar;
	// The plate a session with no config file shows (src/welcome.c): what the
	// default keys do and the lines a file needs. Sticky, one plate per enabled
	// output (the error plate's mechanism): a click on any copy takes them off,
	// as does a config read. `shown` is "it has been up", because it is a
	// signpost and not a widget: a session shows it once; `menu_shown` is the
	// launcher opened by itself, once, for the same session
	struct {
		struct wl_list plates; // struct welcome_plate
		bool open;
		bool shown;
		bool menu_shown;
	} welcome;
	// The launcher's menu (src/menu.c): the plate with a field and the entries
	// of the desktop. `all` is what `lib/desktop` read when it opened — the
	// files are not read again on a keystroke — and `row` the entries the field
	// kept, in the order they are drawn. `chosen` is the row Return runs and
	// `top` the first row on the plate, so a list longer than the plate scrolls
	struct menu {
		struct wlr_scene_tree *tree;
		// Where the plate is, for the pointer's press test
		struct wlr_box box;
		bool open;
		// The screen it was opened on: a reload or an unplug while it is up is
		// read from this the next time it draws
		struct output *output;
		// The entries read at open, and the indices of the ones the field
		// kept: both the size of the scan, so a menu of a machine with more
		// entries than the ceiling shows the ceiling and no more
		struct desktop_entry *all;
		int all_count;
		int *row;
		int count;
		int chosen, top;
		// The theme the rows' pictures come from, loaded once at open, and one
		// buffer per entry — the picture the theme installed, which the scene
		// scales to `menu_icon` (or to the row's line). `tried` is the entry
		// that was looked up, so a theme with no such icon is asked once and
		// not on every keystroke
		struct icon_theme *theme;
		struct wlr_buffer **icon;
		bool *icon_tried;
		// The slide it came down with: the clock it started on, where it comes
		// to rest, and how far up it is drawn right now — `animations[bar]` ms,
		// and none of it when that is 0
		int slide_since;
		int base_y;
		int slide_offset;
		// The field's line, as a string and as its length: the plate draws the
		// one and the cursor goes after the other
		char typed[64];
		int len;
		// The cursor after it, and the blink: the node it is drawn as, the
		// clock reading the last key reset it to, and the timer that wakes the
		// session at the next half of the blink. Lit from the key to the end of
		// the first half, which is why the plate never opens with a dark field
		struct wlr_scene_rect *cursor;
		int64_t cursor_since;
		struct wl_event_source *blink;
	} menu;
	// The WM's own message on screen: a plate of ours with the text in it, above
	// everything, for `notify_timeout` ms. One at a time
	struct {
		struct wlr_scene_tree *tree;
		struct wlr_scene_buffer *scene_buffer;
		// The plate's size as drawn: the scene drops the buffer after the first
		// frame (the texture stays), so the stack that places it again needs
		// the numbers kept here
		int width;
		int height;
		// Where the plate is, in the layout's coordinates, for as long as it is
		// on screen: the pointer's click test is this box
		struct wlr_box box;
		bool has_box;
		struct wl_event_source *timer;
		// The toast and the OSD are a column at the top of the screen:
		// the one that appeared first is at the top, the next below it,
		// and when one leaves the other moves up (`notify_stack_place()`).
		// `sequence` counts appearances; the lower seq is the higher plate
		unsigned long long sequence;
		unsigned long long seq;
		// Whether a font was loaded: a build without fcft draws nothing and the
		// log line is the whole message
		bool text;
		// The session bus, when the build has it and the name was free: the
		// other way in, for `notify-send` and a bar (src/notify_dbus.c)
		struct notify_bus *bus;
		// The client's message, kept until it leaves the plate: one
		// notification is drawn at a time, so this is what the list gets when
		// the plate is replaced or closed. `record` is false for the messages
		// of the WM's own, which are not notifications a person missed. Not
		// `text`, which above is the font
		char message[NOTIFY_HISTORY_TEXT];
		char app[NOTIFY_HISTORY_APP];
		int urgency;
		bool record;
		// A message asked for before there was a screen to put it on: the
		// config is read before the backend names its first output, and a
		// plate placed against a layout with no box in it would sit in the
		// corner. Held here and shown by the first output that joins the
		// layout (notify_pending_show())
		char pending[NOTIFY_HISTORY_TEXT];
		int pending_urgency;
		bool has_pending;
		bool pending_sticky;
		// The error plate (`notify_error()`): the WM's own message that stays
		// until a click, on every output. One plate per output, and the buffer
		// they share; `sticky` is true while an error is on screen
		struct wl_list plates; // struct notify_plate
		char error[NOTIFY_HISTORY_TEXT];
		struct wlr_buffer *error_buffer;
		bool sticky;
		// The OSD (`osd` on the channel, notify_osd()): a value plate of the
		// WM's own — volume, brightness — separate from the toast and from
		// the error. No history, no bus, no sound, its own clock
		// (`osd_timeout`) and a bar under the text for the value 0..100
		struct {
			struct wlr_scene_tree *tree;
			struct wlr_scene_buffer *scene_buffer;
			// The plate's blur node, under the plate, when blur is on
			struct wlr_scene_blur *blur;
			int width;
			int height;
			struct wlr_scene_rect *bar;
			struct wl_event_source *timer;
			struct wlr_box box;
			bool has_box;
			unsigned long long seq;
		} osd;
	} notify;
	// The messages that have left the plate: the last NOTIFY_HISTORY of them,
	// newest first, the badge's two answers — whether anything arrived since the
	// list was opened, and whether one of those is critical — and the popup when
	// it is up
	struct {
		struct history_entry entry[NOTIFY_HISTORY];
		int count;
		// Where the oldest entry is in the ring: the next one to be pushed out
		int first;
		bool unseen;
		bool unseen_critical;
		struct wlr_scene_tree *tree;
		// Where the popup is drawn, for the pointer's press test
		struct wlr_box box;
		// The boxes it was built from, so a message that arrives while it is
		// open is drawn without waiting for the next press. Plain boxes and
		// not the output, which can go away
		struct wlr_box anchor;
		struct wlr_box screen;
		bool open;
	} history;
	// The players notifications started: the only children this compositor
	// waits for, reaped by one signal source
	struct {
		pid_t pid[4];
		bool warned;
		struct wl_event_source *sigchld;
	} sound;
	// The X11 windows that are not clients: a menu, a tooltip, a drag icon, drawn
	// where its program put it and above the windows. They are not windows in this
	// WM's sense — no layout, no rules, no focus — but the pointer has to be able
	// to land on one, or an X11 menu is a picture
	struct wl_list unmanaged;
	// The focus order: every window in the order it was last focused, the head
	// being the one that has the focus now
	struct wl_list focus_order;
	int next_client_id;
	// The client id that has the focus, 0 for none
	int focused;
	// The layer surface the keyboard went to, NULL when a window has it: a menu
	// or a panel that asked for the keyboard keeps it while it is up, and the
	// focused window keeps its border meanwhile, as in dwl
	struct layer_surface *focus_layer;
	// dwl's swap, continued: the window a walk through the focus order started
	// on, and the one its last press focused. 0 for either means no walk is
	// open, which is what letting go of the keys puts back
	int walk_anchor;
	int walk_last;
	// How many workspaces this session has, from the file's `workspaces` line:
	// 1..WORKSPACES, the ceiling the arrays are sized for. A session with four
	// has four digits, four dots and four workspaces, and a window is never on
	// one of the others
	int workspace_count;
	// One entry per workspace, the one on screen's being what `arrange()` and
	// the layout keys read: `current_workspace()`. dwl's `mfact` and `nmaster`
	// start at 55% and 1
	struct workspace workspaces[WORKSPACES];
	// The workspaces a critical notification is waiting for: set when one arrives
	// for an application whose most recently focused window is elsewhere, and
	// cleared when that workspace is shown. Indexed like `workspaces`, so the
	// dot for workspace n is `workspace_urgent[n - 1]`
	bool workspace_urgent[WORKSPACES];
	// How many of those configures are still unanswered, and whether a `layout`
	// command is waiting for them
	int arrange_pending;
	// The window whose own commit the arrange is running inside (the map), or
	// 0: the configure it is sent is older than the commit being handled, so
	// the commit after that one is the first that can answer it
	int arranging_client;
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
	// The tile changes move on a spring (wlr_fx_spring) instead of the eased
	// clock: the number of bounces (0, the default, is the slide of always;
	// 1 is the arc of always, 2..8 more, smaller bounces) and the speed
	// multiplier (1.0 is the default feel)
	int tile_spring;
	float tile_spring_speed;
	// Windows that map while the session is younger than this many ms appear
	// at once instead of fading in; `startup_ms` is the clock at startup (in
	// `animation_now()`'s domain, which a pinned test clock can move)
	int startup_inhibit;
	int64_t startup_ms;
	// The workspace switch fade, when `workspace_transition = fade`: one clock
	// for the two halves, and whether the arriving half has been shown yet
	bool workspace_fade_running;
	bool workspace_fade_incoming;
	int64_t workspace_fade_start_ms;
	int workspace_fade_duration_ms;
	// The windows fading out, each with its own clock: what the close animation
	// draws while the client it came from is already gone
	struct wl_list fading; // struct fading_window.link
	// The clock the animations run on: the monotonic one, unless a scenario
	// pins it with `animation_clock` so its frames land on a known progress
	bool animation_clock_pinned;
	int64_t animation_clock_ms;

	// The wobbly drag: the model the dragged window is drawn through, and the
	// window and buffer it belongs to (see the warp code in effects.c). One at
	// a time — a window is dragged by one pointer — and it outlives the release
	// by however many frames the springs need to settle
	struct warp_drag {
		struct wlr_fx_warp *model;
		struct client *client;
		struct wlr_scene_buffer *buffer;
		// The window's decorations are drawn through the same model so they
		// bend with the window instead of standing still while it moves: the
		// tree is bound by wlr_scene_tree_set_warp(), which keeps the nodes
		// and hands back the ones that left, so the drag keeps no list
		// Where the press was on the window, in its own pixels, and where the
		// window was when the drag started (output coordinates)
		double grab_x, grab_y;
		// The size the model's field was last laid out over (see warp_update())
		int model_width, model_height;
		// The box the press started from, in output coordinates: where the
		// model's flags say a resize edge has moved (see warp_update())
		int origin_x, origin_y, origin_w, origin_h;
		// A resize bends only the edges the pointer has moved; a move has no
		// pin at all
		bool resizing;
		// How far the grid is held on the screen right now, in the model's
		// pixels and capped at `warp` (see warp_motion())
		double trail_x, trail_y;
		// Whether the window has actually moved since the press: the model is
		// made at the press and only bends with motion, and so is the blur that
		// is painted away for it — a click that drags nothing leaves both alone
		bool moved;
		// The clock of the last step: the model runs on the animation clock, so
		// a scenario that pins it drives the wobble itself
		int64_t last_ms;
	} warp;
	// The blur of the dragged window: 1 is the window at rest, 0 is while its
	// box is bent — a pass over the box cannot follow the mesh, so it is painted
	// away. `drag_fade` is how long that takes, on the same clock as the
	// springs; 0 is the picture changing on the frame the motion lands
	struct warp_fade {
		struct client *client;
		float from;
		float to;
		float alpha;
		int64_t start_ms;
		bool running;
	} warp_fade;

	// One spawn in flight at a time: its reply is sent when its window arrives
	bool spawn_pending;
	pid_t spawn_pgid;

	// "wait_mapped": the id a command is waiting for, 0 for none
	int map_wait;
	// "wait_committed": the same, one commit later. The command that armed it
	// is named in the reply, since a key or a click can arm the wait before the
	// event it produces
	int commit_wait;
	unsigned commit_wait_count;
	char commit_wait_reply[64];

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
	// and "OK dump_framebuffer" to the harness' own name. Empty for a request no
	// one is waiting on — the screenshot key, which has nobody to answer to
	char dump_command[32];
	// A part of the frame instead of all of it, in the frame's own pixels: what
	// `shot window` asks for, where the box is the window and its ring. Empty is
	// the whole output, which is what a scenario's `dump` has always meant
	struct wlr_box dump_box;

	// Where `shot` writes: `shot_dir` from the file with `~` and `$HOME`
	// expanded, or the home directory when the file says nothing
	char shot_dir[SHOT_DIR];

	// How the ring's colour moves to the window that has the focus: mixed over
	// the whole frame, or wiped across it by a front that runs from the left.
	// `animations[focus]` is the duration either way
	enum focus_transition focus_transition;
	// How a workspace switch moves: sideways, or through black
	enum workspace_transition workspace_transition;
	// What a window's open and close do: fade from black, or zoom about the
	// middle (see enum window_transition)
	enum window_transition window_transition;
	// How long a window's open animation runs when it maps, 0 for none. The same
	// duration is every other animation unless the file gave one its own line
	int animations_ms;
	// What each animation actually runs at: `animations` for the ones the file
	// did not set apart, the line it wrote for the others (ANIMATION_*)
	int animation_ms[ANIMATION_COUNT];

	// The effects a scenario asked for, applied to every window as it maps and
	// to the ones that are already mapped. 0 everywhere means "no effects":
	// the nodes are destroyed, not just drawn invisible.
	int blur_passes;
	int blur_radius;
	// The blur's post-processing preset (see enum blur_style): the tail's
	// saturation, noise and tint; the chain's thickness stays blur_passes/radius
	enum blur_style blur_style;
	// The blur's kernel (see enum blur_kernel): Kawase or the box filter
	enum blur_kernel blur_kind;
	float shadow_sigma;
	// The glow ring around a window and its falloff
	int glow;
	float glow_range;
	float glow_power;
	uint32_t glow_color;
	// How far a dragged window trails behind its box, in px: the wobble's
	// amplitude, and 0 the effect off (no model is made, the buffer is drawn
	// as it always was)
	float warp_amplitude;
	// The springs a new drag's model is given, and whether a move drag and a
	// resize drag wobble: off leaves that gesture as its box even with a
	// positive amplitude
	float warp_stiffness;
	float warp_drag;
	float warp_move_factor;
	bool warp_move_wobble;
	bool warp_resize_wobble;
	// KWin's spatial smoothing of the model's forces and velocities, off by
	// default (`warp_smoothing = 1` turns it on)
	bool warp_smoothing;
	// How long the blur of a dragged window takes to be painted away and to
	// come back, in ms: 0, the default, changes it on the frame it happens
	int drag_fade;
	// Whether the dragged window's own alpha is lifted toward opaque while its
	// blur is painted away ("drag_opaque = 1"). Off by default: a translucent
	// window stays translucent over the sharp backdrop
	bool drag_opaque;
	// Draw the blurred backdrop through the drag's warp mesh instead of painting
	// it away: the blur bends with the window (wlr_scene_blur_set_warp()).
	// Off (0) by default, which keeps the drag_fade behaviour
	bool drag_blur_mesh;
	// The shadow's colour and the one it takes with the focus (0xRRGGBB), and
	// whether a tiled window and a layer surface get a shadow at all
	uint32_t shadow_color;
	uint32_t shadow_focus_color;
	bool shadow_tiled;
	bool shadow_layers;
	// How strongly a window is drawn, in percent: 100 is opaque and what a file
	// that says nothing gets. Below it the window is blended with what is under
	// the scene there — the wallpaper, not the window below it, because nothing
	// keeps a copy of the layers underneath — so a translucent window is a pane
	// onto the backdrop, and the blur goes with it (it would sit opaque behind
	// the window)
	int opacity;
	// ...and whether the ring, the bar and the shadow follow it down (on) or
	// stay opaque at any alpha (off, the default): a bar at 40% is a bar that
	// cannot be read, and a faint ring does not say which window has the focus
	bool opacity_effects;
	// `theater` or `transparency`: two ways of drawing the windows without the
	// focus, and they are not the same effect. In the theater they are folded
	// towards black — the focus is what is lit, and nothing behind them shows —
	// and in transparency they are blended with the wallpaper. `NONE` is the
	// default; the channel and the keys the file binds move this field
	enum opacity_mode opacity_mode;
	// The strength an unfocused window gets in `transparency`, in percent. 100
	// is the same as `opacity`, which is the mode doing nothing
	int opacity_unfocused;
	// How much of its own colour it keeps in `theater`, the rest going to
	// black: 55 by default, 0 the effect off, 100 the mode doing nothing
	int theater_focus;
	// The ring of opaque rects around every window, default BORDER_WIDTH, and
	// the floating's own: -1 is the same ring, 0 lets a float be read by its
	// title bar alone
	int border_width;
	int float_border;
	// dwl's `smart_border`, on by default: a lone tiled window on an output is
	// the desktop, so it is drawn without a border, corners or shadow — and the
	// layout gives it the space the border would have taken. 0 is the picture
	// this compositor had before the option existed
	bool smart_border;
	// `float_ontop = 1`: a floating window is drawn above the tiled ones even
	// without the focus, so a dialog or a video does not slide under the tiling
	// when the focus moves on. 0 is the stack a focus-follows WM has always
	// had, and the default
	bool float_ontop;
	// Where a window that maps joins the tiling order: the head of the list (the
	// master column), after the master column, or the end
	enum new_window new_window;
	// Where a window that floats on its own appears (`placement` in the file).
	// A dialog is not this: it goes in the middle of its parent's screen
	enum placement placement;
	// Where a title bar of the WM's own is drawn (`titlebar` in the file), how
	// tall it is (0 is the font's line plus the bar's padding) and the colours
	// of its three buttons. The background is `border_focus`/`border_unfocused`
	// and the text is that same colour dimmed: the focus is said once
	enum titlebar titlebar;
	int titlebar_height;
	uint32_t titlebar_close_color;
	uint32_t titlebar_max_color;
	uint32_t titlebar_minimize_color;
	// The focused window's border as a gradient: the angle in degrees (CSS's
	// convention, 0 is bottom to top, 90 is left to right) and the two stops,
	// 0xRRGGBB. An unfocused window keeps a solid colour: the gradient is what
	// says which window has the focus
	bool gradient;
	float gradient_angle;
	uint32_t gradient_from;
	uint32_t gradient_to;
	// ...and that solid colour is `border_unfocused`, 0xRRGGBB: one colour and
	// not a second gradient, because the focus is what the ring is for
	uint32_t border_unfocused;
	// What the ring goes around: everything the client paints (`extents`, so a
	// client's own CSD title bar stays inside the ring) or the window geometry it
	// declares (`geometry`, so the ring lands on a window inset in a surface
	// carrying a shadow). A tiled window is framed by its tile either way
	enum frame_box frame;
	// The space between two tiles, dwl's `gaps`; 0 by default, and `gaps <px>`
	// changes it
	int gaps;
	// The space between the tiles and the output's edges, dwl's `out_gaps`
	int out_gaps;
	// How near an edge a dragged window has to be released to snap there; 0 is
	// off, and the default
	int snap;
	// How near another window's edge or the work area's edge a dragged floating
	// window snaps while the button is still down; 0 is off, and the default
	int snap_window;
	// What a window that sticks to another draws on the seam: off, or `weld`
	enum snap_anim snap_anim;
	uint32_t weld_core;
	uint32_t weld_halo;
	int weld_segments;
	int weld_flicker;
	int weld_trail;
	int weld_sparks;
	// The seam animation that is running or has just finished
	struct weld_state weld;
	// Per corner, like the renderer takes them: `set_effects radius N` sets all
	// four, `corner_radii` sets them apart. The scenario that rotates the output
	// needs one corner rounded and three square, because a symmetric shape would
	// not show a corner mapped to the wrong place.
	struct fx_corner_radii corner_radii;
	// The vignette over every screen: `vignette = <strength> <inner> <outer>`, 0
	// strength for off. It is the scene's rect with the falloff of the wlrain
	// fx (fx_vignette), one per output, and nothing but a draw: no pass, no
	// copy of the frame
	struct fx_vignette vignette;
	// The colour of a window without the focus: `filter_unfocused`, all three
	// knobs 1 for untouched. Every buffer of a client's tree carries it, and the
	// focused window is always given the identity — this is a filter for the
	// ones the keys are not going into
	struct fx_color_filter filter_unfocused;
	// Invert every window's colours (0 off, the default) unless a rule says
	// otherwise for one window
	bool invert;

	// The backdrop under everything: solid green unless a scenario asks for the
	// checker, which is what gives a blur something to actually blur. Set to
	// false by `kill_wallpaper`: no backdrop at all, which is the state a blur
	// cache has to notice — the screen is black, and a cache that kept the old
	// wallpaper shows it as if nothing had happened
	struct background background;
	bool background_set;
	// Whether a window's blur samples the cached backdrop instead of re-blurring
	// every frame (`blur_cache <0|1>`), which is dwl's default for a tiled window
	bool blur_cache;

	// A blur node of its own, with nothing drawn over it (`blur_rect`): the blur
	// of the backdrop is then what the output shows, so two renderers can be
	// compared on the blur alone
	struct wlr_scene_blur *blur_rect;

	// `ext-session-lock-v1` (src/lock.c): the global, the lock that is in force
	// or NULL — and the one field every input path tests first. A lock whose
	// client died is still a lock: it has no surfaces left, and `lock->lock` is
	// NULL inside it
	struct wlr_session_lock_manager_v1 *session_lock_manager;
	struct wl_listener new_session_lock;
	struct session_lock *lock;
};

/* A window that is closing, as a copy in the scene. The surface's nodes are
 * destroyed with it, so a fade-out has nothing to draw by the time the close
 * arrives: the window's subtree is copied (`wlr_scene_node_snapshot()`), the
 * buffers locked, and the copy sits where the window was until the fade reaches
 * 1. */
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
	// The window the menu belongs to, which is what says where the screen is
	// in the popup's coordinates; a submenu inherits it from its parent popup
	struct client *client;
	// ...or the layer surface, when the menu is a panel's: a bar's context menu
	// is a popup of a layer surface (`zwlr_layer_surface_v1.get_popup`), and it
	// is placed against the same screen, in the panel's coordinates
	struct layer_surface *layer_surface;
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
 * (layer_shell_blur, layer_shell_panel). It is not a client: nothing decorates
 * it, it is never tiled, and the only effect it takes is the blur of the
 * backdrop behind it. It does take the pointer, and the keyboard when it asks
 * for it (`keyboard_interactive`): that is what a launcher like fuzzel is.
 */
struct layer_surface {
	struct wm *wm;
	int id;
	// The process that made it, so `signal_client` can end a panel the way it
	// ends a window (a layer surface has no pid of its own)
	pid_t pid;
	struct wlr_layer_surface_v1 *layer_surface;
	// The tree the compositor positions from the anchor, the margin and the
	// output: the protocol says where the surface goes, this is the node that
	// follows it
	struct wlr_scene_layer_surface_v1 *scene_layer;
	// The blur of the backdrop, a child of the same tree and below the
	// surface's own content, so a translucent notification samples what is
	// behind it
	struct wlr_scene_blur *blur;
	// ...and its shadow, a child of the same tree and below that blur, when
	// `shadow_layers` asks for one
	struct wlr_scene_shadow *shadow;
	bool mapped;
	// How many commits it has drawn: what `wait_committed` counts on a window
	unsigned commit_count;
	struct wl_listener commit;
	struct wl_listener map;
	struct wl_listener unmap;
	// A panel can have a menu of its own: an xdg popup whose parent is this
	// surface, handed over by `zwlr_layer_surface_v1.get_popup`
	struct wl_listener new_popup;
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

struct pointer_device {
	struct wm *wm;
	struct wlr_input_device *device;
	struct wl_listener destroy;
	struct wl_list link; // wm.pointer_devices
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
// Walks every window towards its target strength and returns whether one is
// still moving; what `animation_update()` calls before the fades
bool opacity_update(struct wm *wm);
void client_opacity_focus(struct client *client);
// The ring's colour moving to the window that has the focus, and the frame of
// that move: `animations[focus]`, 0 for the colour changing at once
void client_focus_animation(struct client *client);
// The frame of the sweep, `FOCUS_SWEEP_WIDTH` wide, drawn where the walk has got
// to; the strength beside it is the mix for the other transition
#define FOCUS_SWEEP_WIDTH 8
// How far the sweep's line is lifted towards white: 0 is the focus colour itself
#define FOCUS_SWEEP_LIGHT 0.45f
bool focus_update(struct wm *wm);
// The mix a frame is drawn with: `colour` (the focus colour, or a gradient stop)
// over the unfocused ring, by how much of the focus the window is showing
uint32_t client_focus_colour(struct client *client, uint32_t colour);
void opacity_mode_set(struct wm *wm, enum opacity_mode mode);
// Starts the fade-out of a window that is leaving, false when there is nothing
// to animate (no `animations`, no animation pass) or nothing to copy
bool close_animation_start(struct wm *wm, struct client *client);

/* output.c */
void perf_timer_release(struct wm *wm, struct perf_timer *slot);
void handle_output_frame(struct wl_listener *listener, void *data);
// The pixels of one committed frame, or of the `box` of it, written as the file
// path's extension names: a PNG, or a PPM for the scenarios that read them
bool write_capture(struct wlr_renderer *renderer, struct wlr_buffer *buffer,
		struct wlr_box box, const char *path);
void handle_output_commit(struct wl_listener *listener, void *data);
void handle_output_destroy(struct wl_listener *listener, void *data);
// Replaces the backdrop of every output, and takes what `next` owns
void background_apply(struct wm *wm, struct background *next);

/* The vignette of one screen: its rect sized to the output's box, enabled when
 * the config asks for a strength and disabled when it does not. Called when an
 * output is attached and whenever the effects are refreshed, so a reload is the
 * same call as a start-up. */
void vignette_output_update(struct wm *wm, struct output *output);

/* ...and every screen's, with the raise that keeps it above the windows (see
 * arrange()). */
void vignette_refresh(struct wm *wm);
/* Back over the windows, under the plates: what restack() says after it raised
 * them, so the frame is the same whichever pass ran last. */
void vignette_raise(struct wm *wm);
void add_output(struct wm *wm, struct wlr_output *wlr_output);
void handle_new_output(struct wl_listener *listener, void *data);
// `monitor <name> off`: out of the layout and out of the scene, still here
bool output_set_off(struct wm *wm, struct output *output, bool off);
// The other way a screen comes back: a mode commit with the mode it has, which
// is what a panel coming out of `monitor off` or out of `idle_dpms` needs
void output_enable(struct wm *wm, struct output *output);

/* The screens over the socket (src/output_management.c): the global, the
 * configuration a client reads, and what a client's configuration does. Publishes
 * when an output comes or goes, or when a mode, a scale, a transform or an
 * enabled state changes. */
bool output_management_init(struct wm *wm);
void output_management_fini(struct wm *wm);
void output_management_publish(struct wm *wm);
// Whether that name is one the session keeps switched off, on this run or in
// the config file. An output that comes back on a cable starts from here
bool monitor_off_named(struct wm *wm, const char *name);
void monitor_off_name_set(struct wm *wm, const char *name, bool off);
// Switches off the outputs the names above ask for, as far as another screen is
// left to draw: what a config line does at startup and on a reload, and what a
// `monitor on` does not undo
void monitors_off_apply(struct wm *wm);
/* Nothing is drawing and a panel was switched off: it comes back, unless the
 * session is dark on purpose — see the comment in output.c. A wake asks again,
 * because the dark may have taken the last screen with it. */
void outputs_revive(struct wm *wm);
/* The file's `monitor = <name> <WxH>...` lines, for the screens that draw: at
 * startup and on `reload`, and only where the screen is not already that. */
void monitors_mode_apply(struct wm *wm);
// The file's `pos` for the screens that are drawing, at startup and on a reload:
// a screen whose line has not moved is left alone
void monitors_place_apply(struct wm *wm);
// The first output that draws: what a command reaches for when nothing names
// one, because an output that is off commits no frames
struct output *first_output(struct wm *wm);

/* shoot.c */
// A screenshot of the screen the focused window is on, or of that window with
// its frame, written when the next frame commits. `path` of NULL builds the name
// from `shot_dir` and the second it was taken; `command` is what the control
// channel answers under, and NULL is a binding, which has nobody waiting
bool shot_request(struct wm *wm, enum shot_target target, const char *path,
		const char *command);

/* effects.c */
void client_clear_border(struct client *client);
void client_clear_effects(struct client *client);
void client_apply_focus(struct client *client);
void restack(struct wm *wm);

/* client.c */
bool client_visible(struct wm *wm, struct client *client);
// The window is off the screen before it acked the configure the layout gave it:
// the ack is dropped, or the arrange the commands wait for never settles
void client_arrange_abandon(struct client *client);
// The window is (or is no longer) one that asked for the screen while it was
// on another workspace: the infobar's cell follows
void client_set_urgent(struct wm *wm, struct client *client, bool urgent);
// The window goes off the screen (or comes back): a float only, and only while
// there is a bar to bring it back from
/* Whether the window is minimized now: a tiled window is the layout's, a
 * session with no infobar has no way back, and the bar's ceiling is its own —
 * each of those says so in the log and answers false, which is what a press on
 * the title bar's minimize button flashes for */
// Whether a press that minimizes this window would work: the window floats and
// the infobar is on, with a cell free for it. The bar draws the button only on a
// yes, which is why it is here and not inside the press
bool client_can_minimize(struct wm *wm, struct client *client);
bool client_set_sticky(struct wm *wm, struct client *client, bool sticky);
bool client_set_minimized(struct wm *wm, struct client *client,
		bool minimized);
void client_schedule_configure(struct client *client);
bool cursor_manager_apply(struct wm *wm);
// Whether the layout draws this window in the master column (a floating one is
// never there, whatever the head of the list is)
bool client_is_master(struct wm *wm, struct client *client);
// The cursor image a client sets for itself, from the seat: called where the
// seat is made, in a session and in the fixture alike
void cursor_image_init(struct wm *wm);
/* The window wherever it lives: the xdg toplevel's surface or the X11 one's, and
 * the name a rule matches and a bar shows, from the app_id or from the X11 class
 * (the instance when the class is missing, which is what dwl's appid does). A
 * window that has said neither answers "" */
struct wlr_surface *client_surface(struct client *client);
const char *client_app_id(struct client *client);
const char *client_title(struct client *client);
/* The one place a size goes to a client: xdg-shell's set_size for a Wayland
 * window, a configure carrying the window's place for an X11 one — X11 has no
 * "size only", and the place is where the scene moved it */
void client_set_size(struct client *client, int width, int height);
/* Closing a window: the protocol's own, which is what lets the client save
 * whatever it has open */
void client_send_close(struct client *client);

/* wm.c */
void spawn_command(const char *command);

/* The theme the session's pictures come from: the config's `icon_theme`, then the
 * one the desktop is set to (`gtk-icon-theme-name` in GTK's settings.ini), then
 * `hicolor`, which every theme inherits. The bar, the message plate and the
 * menu's rows read it the same way, so a session's icons are one theme's */
void wm_icon_theme_name(struct wm *wm, char *out, size_t len);

/* The same, with one variable added to the child's environment: the launcher's
 * activation token is the one thing a command started from here has to tell the
 * program it starts (`XDG_ACTIVATION_TOKEN`, src/protocols/activation.c) */
void spawn_command_env(const char *command, const char *name,
		const char *value);
int workspace_top(struct wm *wm);
void wm_set_focus(struct wm *wm, int id);
// ...and the same focus from a pointer that entered a window: no raise, because a
// hover says what the keys type into and not whose window covers whose
void wm_hover_focus(struct wm *wm, int id);
// dwl's client_decorated(): whether a window is drawn with a frame at all, which
// is the border, the corner radius and the shadow together
bool client_decorated(struct client *client);
// The width of that frame: the configured border, or none for a window that has
// no decorations — and the layout gives an undecorated window the space
int client_border(struct client *client);
/* ...and the bar above a floating window, 0 when it has none */
int client_titlebar(struct client *client);
// Which of the three the window asks for: the file's answer, or a rule's for
// this window. `titlebar = float` is the one whose answer depends on where the
// window is drawn, so a caller that is about to place a box asks this first
enum titlebar client_titlebar_mode(struct client *client);

/* titlebar.c */
/* The buttons at the bar's right end, in the order they are drawn from it:
 * close at the corner, then max, then minimize. `titlebar_button_part()` and
 * `titlebar_button_index()` are the two directions of that one order */
enum titlebar_part {
	TITLEBAR_PART_NONE,
	TITLEBAR_PART_BODY,
	TITLEBAR_PART_STICKY,
	TITLEBAR_PART_CLOSE,
	TITLEBAR_PART_MAX,
	TITLEBAR_PART_MINIMIZE,
};
void client_titlebar_build(struct client *client);
// The bar's box changed and nothing else about it did: the same nodes, moved and
// resized, and the title redrawn only when the bar got too narrow for the line
// it has
void client_titlebar_resize(struct client *client);
void client_titlebar_update(struct client *client);
// The icon got its picture or the sticky state changed: the slot's colour and
// the picture are set on the nodes the bar already has
void client_titlebar_icon_update(struct client *client);
void titlebar_hover_update(struct wm *wm, double lx, double ly);
void client_titlebar_focus(struct client *client);
// The band of light `titlebar_sweep` starts, from the bar's left end: the window
// arriving and the window taking the focus are the same answer
void client_titlebar_sweep(struct client *client);
// Every band that is still moving, on the animation clock: the caller keeps
// drawing frames while this says true
bool titlebar_sweep_update(struct wm *wm);
// The colour a sweep's band is drawn with, in the form the scene rects take:
// white at 30%, premultiplied. A plain `{ 1, 1, 1, 0.30 }` is not a light over
// the plate, it is a white slab on top of it, because the scene blends what it
// is given as premultiplied already
#define SWEEP_BAND_COLOUR { 0.30f, 0.30f, 0.30f, 0.30f }
enum titlebar_part titlebar_at(struct wm *wm, double lx, double ly,
		struct client **client);
struct client *client_group_at(struct wm *wm, struct wlr_scene_node *node);
void color_rgba(uint32_t color, float out[4]);

/* client.c */
void notify_preferred_scale(struct wm *wm, struct wlr_surface *surface);

/* effects.c */
struct wlr_box client_box(struct client *client);
struct wlr_box client_frame_box(struct client *client);
void client_apply_effects(struct client *client);
// The box moved or changed size and nothing about the decorations did: the nodes
// are resized and moved rather than rebuilt. Answers false when the frame would
// not come out the same (a state change, a reload that changed a width), and the
// caller rebuilds through client_apply_effects()
bool client_frame_follow(struct client *client);
void client_apply_corner_radii(struct client *client);
void effects_refresh_frames(struct wm *wm);
uint32_t wm_border_focus(struct wm *wm);
void client_paint_titlebar(struct client *client);
void client_paint_border(struct client *client);
float client_opacity_target(struct client *client);
void client_opacity_apply(struct client *client);

/* The colour filter of this window: `filter_unfocused` for the windows without
 * the focus, and the identity for the one with it. Every buffer of the tree
 * comes along, so a menu over a quiet window is filtered with it. */
void client_filter_apply(struct client *client);
/* The black card under a window in the theater mode, on or off. Not part of the
 * opacity ramp: the card is opaque, and the alpha over it is the window's */
void client_dim_apply(struct client *client);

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
struct popup_watch *watch_popup(struct wm *wm, struct client *client,
		struct layer_surface *layer_surface, struct wlr_scene_tree *parent,
		struct wlr_xdg_popup *popup);
/* Places every popup of a window again, with the output's box moved into the
 * window's coordinates: a popup's place is computed once, from where the window
 * was, and a window that moves afterwards leaves the menu behind. */
void popups_unconstrain(struct client *client);
/* The same for a panel: a layer surface is moved by an arrange (another panel
 * asked for space), and its menu has to follow it */
void popups_unconstrain_layer(struct layer_surface *layer_surface);
void handle_new_popup(struct wl_listener *listener, void *data);
void handle_popup_new_child(struct wl_listener *listener, void *data);

/* client.c */
void handle_client_commit(struct wl_listener *listener, void *data);
struct client *client_for_toplevel(struct wm *wm,
		struct wlr_xdg_toplevel *toplevel);
/* X11: a window Xwayland made. It is a client like any other once its surface
 * exists (the associate event), which is when the public part of it is known */
void handle_xwayland_new_surface(struct wl_listener *listener, void *data);
/* How urgent a message is, as the bus says it: the numbers are the hint's own.
 * A critical one is drawn in the critical colours — red by default — because a
 * notification a person must not miss has to be different from a clock. A
 * message of the WM's own is normal */
enum notify_urgency {
	NOTIFY_LOW = 0,
	NOTIFY_NORMAL = 1,
	NOTIFY_CRITICAL = 2,
};

/* What a client said about a message besides its text: the name it goes by
 * (where the icon comes from) and the sound it asked for. A message of the WM's
 * own has none of it, which is a NULL detail */
struct notify_detail {
	// A bus notification's summary and body: when the body is not empty the
	// plate is a card — the title in bold on its first row, the body wrapped
	// under it and the icon enlarged at the left. `notify_show()`'s `text` is
	// still the one line (`summary — body`) for the history and the log
	const char *title;
	const char *body;
	const char *app_id;
	// The `app_icon` argument: a file the client hands over, or the name it
	// uses for its icon in the theme. Read after `app_id`, which is the entry
	// and so the better answer when both are there
	const char *app_icon;
	// `image-data`: the pixels the client handed over, premultiplied ARGB8888
	// and the client's own size — the first picture the plate tries, because a
	// client that sends pixels means those and not what a theme has. The
	// caller owns them (freed as soon as the message is drawn)
	uint32_t *image;
	int image_width, image_height;
	// `sound-file`: a file to play, and `sound-name`: a name in the freedesktop
	// sound theme. Both is the file, and `suppress_sound` is neither
	const char *sound_file;
	const char *sound_name;
	bool suppress_sound;
};

/* The toast: the WM saying something of its own, with a font if the build has
 * one. `notify_show()` replaces the message on screen and restarts the clock;
 * `notify_timeout = 0` makes it a log line only. `app_id` is the client's name
 * for itself (`desktop-entry` on the bus): it is what the plate's icon comes
 * from, and NULL for a message of our own */
bool notify_init(struct wm *wm);
void notify_fini(struct wm *wm);
void notify_show(struct wm *wm, const char *text, enum notify_urgency urgency,
		const struct notify_detail *detail);
/* The OSD: a value plate of the WM's own (volume, brightness) at the top of the
 * output the pointer is on, for `osd_timeout` ms, with a bar under the text for
 * `value` 0..OSD_VALUE_MAX. It is not a notification — no history entry, no bus,
 * no sound — and `osd_timeout = 0` draws nothing. A second call replaces the
 * plate and restarts its clock */
#define OSD_VALUE_MAX 150
void notify_osd(struct wm *wm, const char *name, const char *text, int value);
/* An error of the WM's own (a config line that does not parse): a plate like
 * the toast but with no clock — it stays until a click on it or a message that
 * replaces it — and one copy on every enabled output. Never recorded in the
 * history and never on the bus */
void notify_error(struct wm *wm, const char *text);
/* The config parsed this time: the error plate goes, if there was one */
void notify_error_clear(struct wm *wm);
/* Put the error plates where the outputs are now: a new output, a mode change, a
 * monitor switched off or on. A no-op when no error is on screen */
void notify_error_refresh(struct wm *wm);
/* An output is gone: its error plate goes with it */
void notify_output_gone(struct wm *wm, struct output *output);

/* Shows the message notify_show() had to hold back because the layout had no box
 * to place a plate in yet — the first output is the first chance. A no-op when
 * there is none. */
void notify_pending_show(struct wm *wm);

/* The sound a message asked for, played by the player already on the machine:
 * the config's `notify_sound_command`, or the first of canberra-gtk-play,
 * pw-play, paplay and aplay. No player is a log line once and a silent
 * notification, never a failed start */
bool sound_init(struct wm *wm);
void sound_fini(struct wm *wm);
void sound_play(struct wm *wm, const char *file, const char *name);
/* Off the screen now, and the clock with it: what a client on the bus asks for
 * with CloseNotification, and what the timer does when it fires */
void notify_hide(struct wm *wm);
/* A click on the plate, when the point lands inside it: the notification's
 * default action, and then the message goes. True when the click was the
 * plate's and nothing under it should hear about it */
bool notify_click(struct wm *wm, double x, double y);
/* The name `org.freedesktop.Notifications` on the session bus, when the build
 * has libdbus-1 and no other daemon owns it. Both are no-ops otherwise, and a
 * bus that is not there is a log line: the channel's `notify` needs neither */
bool notify_bus_init(struct wm *wm);
void notify_bus_fini(struct wm *wm);
/* The action a click on the plate means: `ActionInvoked` with the key the client
 * called `default`. Nothing is sent when the notification offered none */
void notify_bus_activate(struct wm *wm);
/* The message on screen is gone at the bus's request, or by its clock: the
 * clients that sent it are told (the interface's NotificationClosed) */
void notify_bus_closed(struct wm *wm, uint32_t reason);
/* The surface of an override-redirect X11 window under a point, if any: what the
 * pointer goes to when no window and no layer surface is there. NULL when the
 * point is on none of them, or inside the window but outside its input region */
struct wlr_surface *x11_unmanaged_surface_at(struct wm *wm, double lx,
		double ly, double *sx, double *sy);
void handle_xwayland_ready(struct wl_listener *listener, void *data);
void handle_xwayland_destroy(struct wl_listener *listener, void *data);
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

/* Effects: the blur of the backdrop behind a layer surface, sized from it */
void layer_surface_update_blur(struct layer_surface *layer_surface);
void layer_surface_update_shadow(struct layer_surface *layer_surface);
void layer_surface_apply_effects(struct layer_surface *layer_surface);
/* The surface of a layer surface under a point, for the pointer */
struct wlr_surface *layer_surface_at(struct wm *wm, double lx, double ly,
		double *sx, double *sy, struct layer_surface **out);

/* layer.c */
void arrange_layers(struct wm *wm, struct wlr_output *output);
/* The keyboard goes to a layer surface (dwl's focusclient(NULL, l, 0)): the
 * window keeps the focus it had, and gets the keyboard back when the surface
 * goes or stops asking for it */
void layer_set_focus(struct wm *wm, struct layer_surface *layer_surface);
/* ...and back to the window, when a layer surface that had it goes */
void layer_release_focus(struct wm *wm);
void handle_layer_surface_map(struct wl_listener *listener, void *data);
void handle_layer_surface_unmap(struct wl_listener *listener, void *data);
void handle_layer_surface_commit(struct wl_listener *listener,
		void *data);
void handle_layer_surface_destroy(struct wl_listener *listener,
		void *data);
void handle_layer_new_popup(struct wl_listener *listener, void *data);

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
void cmd_theater(struct control *control, int argc, char **argv, void *data);
void cmd_transparency(struct control *control, int argc, char **argv, void *data);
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
void cmd_scene_dump(struct control *control, int argc, char **argv,
		void *data);
void cmd_render_log(struct control *control, int argc, char **argv,
		void *data);
void cmd_frame_stats(struct control *control, int argc, char **argv,
		void *data);
void cmd_focus(struct control *control, int argc, char **argv, void *data);
void cmd_add_output(struct control *control, int argc, char **argv,
		void *data);
void cmd_dump_common(struct control *control, int argc, char **argv,
		struct wm *wm, bool natural);
void cmd_dump(struct control *control, int argc, char **argv, void *data);
void cmd_shoot(struct control *control, int argc, char **argv, void *data);
void cmd_dump_partial(struct control *control, int argc, char **argv,
		void *data);
void cmd_peek(struct control *control, int argc, char **argv, void *data);
void cmd_set_effects(struct control *control, int argc, char **argv,
		void *data);

/* animation.c */
void client_start_animation(struct wm *wm, struct client *client,
		bool closing, int duration_ms);
void client_animation_start(struct client *client, struct wlr_box from,
		struct wlr_box to);
void client_animation_stop(struct client *client);
// A window leaving the screen with its workspace: the same slide, and at the end
// the group is not drawn — nothing has to be arranged to get it out of the way
void client_animation_leave(struct client *client, struct wlr_box from,
		struct wlr_box to);
// A window going into its infobar cell (and the other way out): a slide the
// length of `animations[minimize]`, ending off the scene on the way in
bool client_animation_minimize(struct client *client, struct wlr_box from,
		struct wlr_box to);
bool client_animation_restore(struct client *client, struct wlr_box from,
		struct wlr_box to);
bool client_animation_update(struct wm *wm);
// A workspace switch through black: called with the two workspace numbers after
// the layout has run; the clock is `animations[slide]`, and 0 or a renderer
// without the pass leaves the incoming workspace on screen at once.
void workspace_fade_begin(struct wm *wm, int from, int to);
// Settle a running fade immediately, for a switch that comes before the fade
// ends or a session that is going away.
void workspace_fade_cancel(struct wm *wm);
bool workspace_fade_update(struct wm *wm);

/* control.c */
void cmd_animate(struct control *control, int argc, char **argv, void *data);
void cmd_animation_clock(struct control *control, int argc, char **argv,
		void *data);
void cmd_outputs(struct control *control, int argc, char **argv, void *data);
void cmd_xwayland(struct control *control, int argc, char **argv, void *data);
void cmd_notify(struct control *control, int argc, char **argv, void *data);
void cmd_osd(struct control *control, int argc, char **argv, void *data);
void cmd_output_dpms(struct control *control, int argc, char **argv, void *data);
void cmd_quit(struct control *control, int argc, char **argv, void *data);

/* wm.c */
void seat_set_focus_keyboard(struct wm *wm, struct client *client);
/* The keyboard's focus is a surface, whoever owns it: a window's or a layer
 * surface's. NULL clears it. */
void seat_focus_surface(struct wm *wm, struct wlr_surface *surface);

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
// A scroll as the seat hears it: the one place it is scaled and the one place it
// can take the focus, so a pointer event and the channel's command are one rule
void seat_scroll(struct wm *wm, uint32_t time_msec,
		enum wl_pointer_axis orientation, double delta,
		int32_t delta_discrete, enum wl_pointer_axis_source source,
		enum wl_pointer_axis_relative_direction relative_direction);
// The config's autorepeat, on every keyboard that exists: at its creation and on
// a reload, since the numbers are the keyboard's and not the file's
void keyboards_repeat_apply(struct wm *wm);
void pointer_devices_apply(struct wm *wm);
void handle_cursor_frame(struct wl_listener *listener, void *data);
// `ext-idle-notify-v1`: the global, and the one place that says "somebody
// touched something" — every input path calls this, and a client that asked
// for an idle notification gets its clock back to zero
bool idle_init(struct wm *wm);
void idle_activity(struct wm *wm);
// Whether the session is quiet is one answer for the clock, the panels and the
// `ext-idle-notify-v1` clients alike: called wherever it can change — a window
// mapping, a workspace switch, a focus, a fullscreen, input. Idempotent.
void idle_sync(struct wm *wm);
// The file's `idle` and `idle_dpms` lines, made into timers: at startup and on
// a reload, which is also where a screen the idle timer put out comes back if
// the file no longer asks for it
void idle_reload(struct wm *wm);
// The switch the bar's dot and `inhibit_idle` both move: on keeps every idle
// notification quiet, and it goes out by itself after `idle_inhibit` ms
void idle_inhibit_toggle(struct wm *wm);
void idle_inhibit_set(struct wm *wm, bool on);
// `ext-session-lock-v1`: the global a locker asks for, and the tree its surfaces
// are drawn in — the last child of the scene, above the windows and the bars.
// While `wm->lock` is set nothing else hears the keyboard or the pointer: the
// bindings, the drags, the focus, the bar and the wheel all test it first
bool lock_init(struct wm *wm);
// The lock surface under a point of the layout, in the surface's own coordinates
struct wlr_surface *lock_surface_at(struct wm *wm, double lx, double ly,
		double *sx, double *sy);
// The lock's tree back on top, after anything raised above it
void lock_raise(struct wm *wm);
/* The lock's tree when a lock is in force, NULL otherwise: what a node that has
 * to stay under the lock places itself below. */
struct wlr_scene_tree *lock_tree(struct wm *wm);
// An output's box moved or changed size: its lock surface, and the black the
// lock falls back to, follow it
void lock_output_resized(struct wm *wm, struct output *output);
void workspace_switch(struct wm *wm, int index);
void workspace_move(struct wm *wm, struct client *client, int index);
// The config's rules, applied to a window: at map, and again on title/app_id
// changes. Before the one-shot decision settles all matching rules apply; after
// that only the rules marked `follow` do.
void rules_apply(struct wm *wm, struct client *client);
// Whether a window's app_id/title match a rule, honouring `exact` and `*`
bool rule_matches(const struct rule *rule, const char *app_id,
		const char *title);
// Whether a rule that names this window's app_id is waiting for a title it has
// not given: such a window is placed as a float and kept out of the layout
bool rules_await_title(struct wm *wm, struct client *client);
bool rules_title_moves_workspace(struct wm *wm, struct client *client);
// The wait has an end: it is armed at map (rules_wait_start()) and ended by the
// title, by the timer, or by nothing arriving at all (rules_wait_end())
void rules_wait_start(struct wm *wm, struct client *client);
void rules_wait_end(struct wm *wm, struct client *client);
// Arms the 500 ms settle deadline for the one-shot rules of a window that has
// not given both its app_id and its title yet
void rules_settle_start(struct wm *wm, struct client *client);
// How long after a rule's `spawn` the next matching window is taken to be the
// one the script opened and does not start it again (`rule_spawned`). A launch
// after that is a new window and runs the script again: one spawn per launch
#define RULE_SPAWN_GRACE_MS 10000
// The compositor's `.../rules` file: read and merged after the config file's
// rules, and called again by config_apply() so a `reload` keeps them (src/runtime.c)
bool rules_runtime_apply(struct wm *wm, char *err, size_t errlen);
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

/* "tile", "float", "monocle": the layout a name means, for the config file, the
 * `layout` action and the channel's command alike */

/* control.c */
void cmd_key(struct control *control, int argc, char **argv, void *data);
void cmd_type(struct control *control, int argc, char **argv, void *data);
void cmd_key_press(struct control *control, int argc, char **argv, void *data);
void cmd_key_release(struct control *control, int argc, char **argv,
		void *data);
/* A key the compositor did not bind, delivered to whoever has the keyboard: the
 * half of a keyboard's job the bindings leave over */
void cmd_key_send(struct control *control, int argc, char **argv, void *data);

/* wm.c */
void handle_keyboard_modifiers(struct wl_listener *listener,
		void *data);
void handle_keyboard_key(struct wl_listener *listener, void *data);
void handle_keyboard_destroy(struct wl_listener *listener, void *data);
void keyboard_create(struct wm *wm, struct wlr_input_device *device);
void pointer_device_create(struct wm *wm, struct wlr_input_device *device);
void handle_new_input(struct wl_listener *listener, void *data);
bool wm_input_init(struct wm *wm);
void place_client(struct wm *wm, struct client *client);
// The box the window is drawn in now: where its node is and the size it has,
// the configure's or the surface's when nothing configured it
struct wlr_box drawn_box(struct client *client);
void float_box_apply(struct wm *wm, struct client *client);
// The box the window is drawn in, kept as the float box it comes back to
void float_box_remember(struct client *client);
void client_keep_float_box(struct client *client);
// A window that leaves `float` joins the tiling order at its end, so the rest
// keep the slots they had (see toggle_floating())
void client_join_layout(struct wm *wm, struct client *client);
/* Where a window's box starts, and its popups with it: the one place the group
 * is moved, so that a menu is never left where the window used to be */
void client_set_position(struct client *client, int x, int y);
struct output *output_of_client(struct wm *wm, struct client *client);
/* A fullscreen window has this output: the bars' strips do not answer over it */
bool output_fullscreen(struct wm *wm, const struct output *output);
/* The screen a new window is born on: the pointer's, a dialog's parent's. The
 * tile itself comes from the layout; this only moves the corner into the box of
 * the screen the layout then reads the window's output from */
void client_open_on_pointer_screen(struct wm *wm, struct client *client);
/* One window, given its tile: the configure and the node, for the layouts under
 * src/layout/ — the one place a box becomes a window on screen */
void client_place_tile(struct wm *wm, struct client *client,
		struct wlr_box tile);

/* control.c */
void cmd_workspace(struct control *control, int argc, char **argv,
		void *data);
void cmd_gaps(struct control *control, int argc, char **argv, void *data);
void cmd_focused(struct control *control, int argc, char **argv, void *data);
void cmd_out_gaps(struct control *control, int argc, char **argv, void *data);

/* wm.c */
void toggle_floating(struct wm *wm);
/* Whether a window floats: the session file sets it without needing the focus */
void client_set_floating(struct wm *wm, struct client *client, bool floating);
/* Moves a window to an output by name: a tile gets that output's layout, a
 * float is centered in its usable area. False for an unknown or disabled screen */
bool client_move_output(struct wm *wm, struct client *client, const char *name);

/* A window no layout can hold: one another window opened, or one that asked for
 * a size it cannot be given. Both float, and both are placed over their parent
 * instead of in the corner
 */
bool client_is_dialog(struct client *client);
struct client *client_parent(struct wm *wm, struct client *client);

/* The list of windows a bar reads (src/protocols/foreign_toplevel.c): a handle
 * per mapped window, made at the map and destroyed with it; the same window in
 * the ext list a screenshot program reads is made and destroyed there too
 * (src/protocols/capture.c)
 * per mapped window, updated while it lives, gone with it */
void foreign_toplevel_add(struct client *client);
void foreign_toplevel_update(struct client *client);
void foreign_toplevel_sync_output(struct client *client);
void foreign_toplevel_remove(struct client *client);

/* The window in ext-foreign-toplevel-list (src/protocols/capture.c), in step
 * with the bar's handle: same lifecycle, same moments. */
void capture_toplevel_add(struct client *client);
void capture_toplevel_update(struct client *client);
void capture_toplevel_remove(struct client *client);
void client_set_fullscreen(struct wm *wm, struct client *client,
		bool fullscreen);
void client_set_tiled(struct client *client, bool tiled);
/* The configure the window's state asks for: the output's usable area for
 * maximize, the whole output for fullscreen. A window that maps in one of them
 * asks again here — the configure sent before its first commit is one it may
 * have drawn past, and the layout does not place what a state owns */
void client_apply_state(struct wm *wm, struct client *client);
void client_set_state(struct wm *wm, struct client *client,
		enum window_state state);
void client_apply_configure_request(struct wm *wm, struct client *client,
		struct wlr_box box);
void toggle_fullscreen(struct wm *wm);
void toggle_maximize(struct wm *wm);
void arrange(struct wm *wm);

/* effects.c */
void effects_refresh(struct wm *wm);

// The wobbly window (see effects.c): begun on the press that moves a window,
// fed the window's own displacement while it is dragged, released at the end of
// the drag, and stepped once per frame until the springs have settled
void warp_begin(struct wm *wm, struct client *client, double lx, double ly);
void warp_motion(struct wm *wm, struct client *client);
void warp_release(struct wm *wm);
bool warp_update(struct wm *wm);
bool warp_fade_update(struct wm *wm);
// The gap between a client's drawn frame edge and a seam line, read through
// the warp model when one is on it: the logical frame has snapped to the line
// but the grid can still trail. Positive while a gap remains, zero or less
// once the drawn edge reaches the line; 0 with no model on the client
double warp_seam_gap(struct wm *wm, struct client *client, bool vertical,
		int line, int start, int end);
// The window the model belongs to is gone: the model is dropped with it
void warp_forget(struct wm *wm, struct client *client);

/* weld.c: the seam drawn when a dragged window sticks to another one. A drag
 * clears the contact it tracked, each motion reports the seam it is on (or no
 * seam), and the frame loop asks for the next frame until `animations[snap] +
 * weld_trail` has passed and the nodes are gone */
void weld_drag_begin(struct wm *wm);
void weld_drag_contact(struct wm *wm, const struct weld_contact *contact);
void weld_clear(struct wm *wm);
bool weld_update(struct wm *wm);
bool blur_cache_set(struct wm *wm, bool enable);
// The backdrop and the cached blur were cut for the box the output had; an
// output that changed size asks for them again
void output_effects_resized(struct wm *wm, struct output *output);

/* runtime.c */
/* The directory, the first write and the watch on the settings file: after the
 * config is applied and the outputs are there, so the files describe a session
 * and not a half-built one */
void runtime_start(struct wm *wm);
void runtime_watch_fini(struct wm *wm);
void runtime_osd_fini(struct wm *wm);
/* A change one of the two files describes: a window, the focus, a workspace, a
 * setting. Writing is cheap and idempotent, so the calls are wherever the change
 * happens rather than in a frame */
void runtime_changed(struct wm *wm);
void runtime_state_changed(struct wm *wm);
void runtime_session_changed(struct wm *wm);
/* Where the state file is: the same name the compositor writes, for a reader that
 * is not a compositor */
bool runtime_state_path(char *buffer, size_t size);

/* ls.c */
/* `--ls`: the state file read back as a tree — the outputs, the workspaces and
 * the windows on them — which is what the flat file cannot say by itself. No
 * display and no channel: it prints the file, and exits 1 if there is none */
int ls_main(void);

/* config.c */
void config_start(struct wm *wm);
void config_apply(struct wm *wm, const struct config *config, bool startup);
bool config_reload(struct wm *wm, char *err, size_t errlen);
/* The settings file as the live config: the whole of it, applied the way a
 * `reload` is — it is a config, so a knob it names is a knob that moves */
bool config_apply_settings(struct wm *wm, const char *path, char *err,
		size_t errlen);
/* A file as it is now, and whether two of those are the same: the watcher's
 * comparison, and the reason it is a `stat` and not a descriptor */
void config_stamp_get(const char *path, struct config_stamp *stamp);
void config_stamp_set(struct config_stamp *stamp, const char *data,
		size_t length);
bool config_stamp_same(const struct config_stamp *a,
		const struct config_stamp *b);
void config_autostart(struct wm *wm);
const struct keybinding *keybinding_find(struct wm *wm, xkb_keysym_t sym,
		uint32_t mods);

/* "super+shift" to the bits a binding stores: any combination of the four
 * modifiers, in any order, and nothing else. */

/* control.c */
void cmd_animations(struct control *control, int argc, char **argv,
		void *data);
void cmd_rules(struct control *control, int argc, char **argv, void *data);
void cmd_reload(struct control *control, int argc, char **argv, void *data);
void cmd_layout(struct control *control, int argc, char **argv,
		void *data);
void cmd_scroll(struct control *control, int argc, char **argv, void *data);
void cmd_pointer(struct control *control, int argc, char **argv,
		void *data);

/* main.c */
int main(int argc, char **argv);

#endif
