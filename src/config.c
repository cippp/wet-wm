/*
 * The config file: what a person changes without recompiling — the space between
 * tiles, the names of the workspaces, what the keys do, the effects, and the
 * programs that start with the compositor. It is
 * a flat list of `key = value` lines, parsed here by hand: a format this small
 * does not need a dependency, and the parse is strict so that a typo is a
 * message and not a setting that quietly did nothing.
 *
 * The file is read once at startup and again on `reload` (a key, or the channel),
 * and it is read line by line: a line that does not read keeps its key at the
 * default and is reported with its number, at ERROR in the log and on the plate,
 * while the lines around it are still the file's. One typo costing the whole file
 * was a session that could not be fixed from inside it. Editing the file is not
 * what moves a running session — the live file is
 * `$XDG_RUNTIME_DIR/wet/settings`, which is watched in `runtime.c` and applied
 * through `config_apply_settings()` below. One watcher, so there is one answer to
 * which file is in effect: the runtime one, until a `reload` says otherwise.
 *
 * Path: $WET_CONFIG if it is set, else $XDG_CONFIG_HOME/wet/config, else
 * $HOME/.config/wet/config. A missing file is not an error — the defaults are
 * a working compositor — and it is not created either.
 */

#include "wm.h"
#include "bar.h"
#include "infobar.h"
#include "menu.h"
#include "modules.h"
#include "welcome.h"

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

/* At ERROR because it is the level a log always shows, and a line that has no
 * effect is not something to find out by pressing the key and watching nothing
 * happen. */
static void warnings_log(const struct warnings *warnings) {
	if (warnings == NULL) {
		return;
	}
	for (int i = 0; i < warnings->count; i++) {
		wlr_log(WLR_ERROR, "wet: config: %s", warnings->text[i]);
	}
	if (warnings->dropped > 0) {
		wlr_log(WLR_ERROR, "wet: config: and %d more like it",
			warnings->dropped);
	}
}

/* The first of them on the plate as well as in the log: a line that does nothing
 * is what a person is looking for when the session starts, and the log is behind
 * the windows by then. One plate is one line, so the rest is what it counts — the
 * log has them all. */
static void warnings_show(struct wm *wm, const struct warnings *warnings) {
	if (warnings == NULL || warnings->count == 0) {
		return;
	}
	int more = warnings->count - 1 + warnings->dropped;
	char text[CONFIG_WARNING + 32];
	if (more > 0) {
		snprintf(text, sizeof(text), "config: %s (+%d more)",
				warnings->text[0], more);
	} else {
		snprintf(text, sizeof(text), "config: %s", warnings->text[0]);
	}
	notify_error(wm, text);
}

void config_apply(struct wm *wm, const struct config *config, bool startup) {
	// Kept whole, because it is the file's half of the settings the runtime
	// directory describes: the numbers a channel command moves are read from the
	// fields below when that file is written, so nothing here is a second copy
	// of them
	// The font is only in `wm->config`, and the layout has to know whether this
	// file changed it — the bar is as tall as its line — so the old one is kept
	// across the copy
	char previous_font[sizeof(wm->config.font)];
	snprintf(previous_font, sizeof(previous_font), "%s", wm->config.font);
	// The infobar's room is the one thing about the bars the tiling can feel, and
	// the value before the copy is the old file's answer: the area the windows
	// get is computed again below only if the number changed
	int reserved_before = infobar_reserved(wm);
	wm->config = *config;
	// The gap and the border are part of the box a window is given, so a change
	// in either is a change of the layout; the rest is a change of what is drawn
	// on that box
	bool relayout = config->gaps != wm->gaps
		|| config->out_gaps != wm->out_gaps
		|| config->border_width != wm->border_width
		|| config->float_border != wm->float_border
		// `smart_border` decides whether a window has a border at all, and
		// that is room in its box, not paint on it
		|| config->smart_border != wm->smart_border
		// The bar is room at the top of the window's frame, and its height is
		// the font's when the file does not name one
		|| config->titlebar != wm->titlebar
		|| config->titlebar_height != wm->titlebar_height
		|| strcmp(config->font, previous_font) != 0;
	// `workspaces`: how many of them the digits, the wheel and the dots go up
	// to. The array is the ceiling, so the number only decides which entries are
	// in use — and a reload that lowers it is the one case that has windows to
	// answer for: a window on a workspace that goes is clamped to the last one
	// that stays, the view with it, and the arrange below puts it there. The same
	// shape as an unplugged output, whose windows come back to the screens that
	// are left, and nothing else moves: the names and layouts of the vanished
	// workspaces keep their entries, so raising the number again finds them as
	// they were left
	if (config->workspaces < wm->workspace_count) {
		int last = config->workspaces;
		struct client *client;
		wl_list_for_each(client, &wm->clients, link) {
			if (client->workspace > last) {
				client->workspace = last;
			}
		}
		if (wm->workspace > last) {
			wm->workspace = last;
		}
		if (wm->previous_workspace > last) {
			wm->previous_workspace = last;
		}
		// A dot that is not drawn cannot show a mark, but the array is longer
		// than the session: a number raised again must not bring back the red
		// dot of a message read before the workspaces were dropped
		for (int i = last; i < WORKSPACES; i++) {
			wm->workspace_urgent[i] = false;
		}
		// The windows that landed on the workspace on screen are the ones a
		// switch would have shown: `arrange()` below places them, but a node
		// the workspace they left had switched off stays off
		wl_list_for_each(client, &wm->clients, link) {
			wlr_scene_node_set_enabled(&client->group->node,
				client_visible(wm, client));
		}
		relayout = true;
	}
	wm->workspace_count = config->workspaces;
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
	wm->snap_window = config->snap_window;
	wm->snap_anim = config->snap_anim;
	wm->weld_core = config->weld_core;
	wm->weld_halo = config->weld_halo;
	wm->weld_segments = config->weld_segments;
	wm->weld_flicker = config->weld_flicker;
	wm->weld_trail = config->weld_trail;
	wm->weld_sparks = config->weld_sparks;
	if (wm->snap_anim != SNAP_ANIM_WELD) {
		weld_clear(wm);
	}
	wm->border_width = config->border_width;
	wm->float_border = config->float_border;
	wm->smart_border = config->smart_border;
	wm->float_ontop = config->float_ontop;
	wm->new_window = config->new_window;
	wm->placement = config->placement;
	// The bar: where it is drawn, how tall, and the colours of its buttons. A
	// new height or a new font is a new frame, which `relayout` above says; the
	// colours are paint on a bar that stays where it is, and `effects_refresh`
	// rebuilds them
	wm->titlebar = config->titlebar;
	wm->titlebar_height = config->titlebar_height;
	wm->titlebar_close_color = config->titlebar_close_color;
	wm->titlebar_max_color = config->titlebar_max_color;
	wm->titlebar_minimize_color = config->titlebar_minimize_color;
	// The pointer's theme: a manager is one theme at one size, so a change is a
	// new one — before the input exists the manager is made from these values,
	// and a reload makes it again
	bool cursor_changed = strcmp(wm->cursor_theme, config->cursor_theme) != 0
		|| wm->cursor_size != config->cursor_size;
	snprintf(wm->cursor_theme, sizeof(wm->cursor_theme), "%s",
			config->cursor_theme);
	wm->cursor_size = config->cursor_size;
	if (cursor_changed && wm->cursor_mgr != NULL) {
		cursor_manager_apply(wm);
	}
	// Autorepeat is the keyboard's, so a change walks the keyboards that exist;
	// one that arrives later is given the numbers where it is created
	bool repeat_changed = wm->repeat_rate != config->repeat_rate
		|| wm->repeat_delay != config->repeat_delay;
	wm->repeat_delay = config->repeat_delay;
	wm->repeat_rate = config->repeat_rate;
	if (repeat_changed) {
		keyboards_repeat_apply(wm);
	}
	// The scroll's two settings are read when a scroll happens, so there is
	// nothing to apply here: the next wheel turn is the next answer
	wm->scroll_speed = config->scroll_speed;
	wm->focus_on_scroll = config->focus_on_scroll;
	wm->sloppy_focus = config->sloppy_focus;
	// The pointer device settings are libinput's, so a reload walks the
	// pointers that exist; one that arrives later is given them where it is
	// created
	wm->tap_to_click = config->tap_to_click;
	wm->tap_and_drag = config->tap_and_drag;
	wm->natural_scroll = config->natural_scroll;
	wm->left_handed = config->left_handed;
	wm->accel_profile = config->accel_profile;
	wm->accel_speed = config->accel_speed;
	if (!startup) {
		pointer_devices_apply(wm);
	}
	wm->gradient = config->gradient;
	wm->gradient_angle = config->gradient_angle;
	wm->gradient_from = config->gradient_from;
	wm->gradient_to = config->gradient_to;
	wm->border_unfocused = config->border_unfocused;
	wm->frame = config->frame;
	// As written, `~` and all: `shot_request()` resolves it when a shot is taken
	snprintf(wm->shot_dir, sizeof(wm->shot_dir), "%s", config->shot_dir);
	wm->blur_passes = config->blur_passes;
	wm->blur_radius = config->blur_radius;
	wm->blur_style = config->blur_style;
	wm->blur_kind = config->blur_kind;
	wm->shadow_sigma = config->shadow_sigma;
	wm->glow = config->glow;
	wm->glow_range = config->glow_range;
	wm->glow_power = config->glow_power;
	wm->glow_color = config->glow_color;
	wm->warp_amplitude = config->warp_amplitude;
	wm->warp_stiffness = config->warp_stiffness;
	wm->warp_drag = config->warp_drag;
	wm->warp_move_factor = config->warp_move_factor;
	wm->warp_move_wobble = config->warp_move_wobble;
	wm->warp_resize_wobble = config->warp_resize_wobble;
	wm->warp_smoothing = config->warp_smoothing;
	wm->drag_fade = config->drag_fade;
	wm->drag_opaque = config->drag_opaque;
	wm->drag_blur_mesh = config->drag_blur_mesh;
	wm->shadow_color = config->shadow_color;
	wm->shadow_focus_color = config->shadow_focus_color;
	wm->shadow_tiled = config->shadow_tiled;
	wm->shadow_layers = config->shadow_layers;
	wm->opacity = config->opacity;
	wm->opacity_effects = config->opacity_effects;
	// The mode the file names, through the same call a key goes through: the
	// card under a theater window is built there, and a reload that changes the
	// mode would otherwise leave the windows as they were
	if (wm->opacity_mode != config->opacity_mode) {
		opacity_mode_set(wm, config->opacity_mode);
	}
	wm->opacity_unfocused = config->opacity_unfocused;
	wm->theater_focus = config->theater_focus;
	wm->corner_radii = config->corner_radii;
	wm->vignette = config->vignette;
	wm->filter_unfocused = config->filter_unfocused;
	wm->invert = config->invert;
	// Each animation at its own duration: the line the file wrote for it, or the
	// `animations` the others share. A renderer with no animation pass draws the
	// built-in fades only on Vulkan; a config that asks for one where there is
	// none keeps the compositor working and says so, instead of refusing the
	// whole file
	wm->focus_transition = config->focus_transition;
	wm->workspace_transition = config->workspace_transition;
	wm->window_transition = config->window_transition;
	wm->tile_spring = config->tile_spring;
	wm->tile_spring_speed = config->tile_spring_speed;
	wm->startup_inhibit = config->startup_inhibit;
	bool animated = false;
	for (int kind = 0; kind < ANIMATION_COUNT; kind++) {
		wm->animation_ms[kind] = config->animation_set[kind]
			? config->animation_ms[kind] : config->animations_ms;
		animated = animated || wm->animation_ms[kind] > 0;
	}
	if (animated && !wm->animation_supported) {
		wlr_log(WLR_INFO, "wet: animations = %d ignored, the renderer has "
			"no animation pass", config->animations_ms);
		wm->animations_ms = 0;
		for (int kind = 0; kind < ANIMATION_COUNT; kind++) {
			wm->animation_ms[kind] = 0;
		}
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
	// The two drags are two chords: `mod` is the layout's (the left button
	// reorders a tile, the right one moves the split), and `drag_float_mod` the
	// floating window's (move, resize, and a tile taken out of the layout). No
	// line for the second is `mod` and Shift, which is the pair that keeps them
	// apart wherever `mod` moves to. `drag_float_mod` is a chord of its own: it
	// holding *more* keys than `mod` is what keeps them apart (`mod` alone is
	// still the layout's), while a chord `mod` already holds says the two are
	// one gesture — `drag_float_mod = super` with `mod = super` holds on any
	// press `mod` makes — and then no drag ever reorders: the lines are read as
	// written and the log says so
	wm->drag_float_mod = config->drag_float_mod != 0
		? config->drag_float_mod
		: (wm->mod_key | WLR_MODIFIER_SHIFT);
	if ((wm->drag_float_mod & wm->mod_key) == wm->drag_float_mod) {
		wlr_log(WLR_INFO, "wet: drag_float_mod is held by mod alone, "
			"so a drag with mod is the float one and none reorders");
	}
	for (int i = 0; i < wm->binding_count; i++) {
		if (!wm->bindings[i].from_file) {
			wm->bindings[i].mods = (wm->bindings[i].mods
				& ~WLR_MODIFIER_LOGO) | wm->mod_key;
		}
	}
	// `default_binds = 0` leaves the file's own keys and nothing else: a key that
	// is not in the file does nothing, which is what a person who writes their
	// own table expects. The order matters — the move above has already put the
	// defaults on `mod`, so what is dropped here is the table as it would have
	// run, not the Super one
	if (!config->default_binds) {
		for (int i = 0; i < wm->binding_count; ) {
			if (wm->bindings[i].from_file) {
				i++;
				continue;
			}
			memmove(&wm->bindings[i], &wm->bindings[i + 1],
				(size_t)(wm->binding_count - i - 1) * sizeof(*wm->bindings));
			wm->binding_count--;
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
	// The id that held a `tiled_first` place means nothing against the new list:
	// the places are counted again from the windows that map after the reload
	memset(wm->rule_first, 0, sizeof(wm->rule_first));
	// ...and the rules a script put in the runtime file come after them: a
	// `reload` re-reads the config file, not the session's own file, so they
	// stay in force (`src/runtime.c`)
	rules_runtime_apply(wm, NULL, 0);
	// The file's `monitor` lines go into the same list the channel writes, so a
	// line and a `monitor off` are one state: the panel stays dark across a
	// replug, and `monitor on` is what takes its name out. A name the file no
	// longer has is left as it is — the file says what to switch off, and coming
	// back on is a command
	for (int i = 0; i < config->monitors_off.count; i++) {
		monitor_off_name_set(wm, config->monitors_off.names[i], true);
	}
	monitors_off_apply(wm);
	// The other half of the same lines: a screen the file names a mode for is
	// committed to it, and a line that the screen already is costs no modeset
	monitors_mode_apply(wm);
	// ...and the place, which is the layout's and not the panel's: a mode commit
	// that changes the box already places the screen, so this is for a line that
	// moved one to another place at the same size
	monitors_place_apply(wm);
	// The cache is a node per output, not a value the renderer reads, so turning
	// it on or off is a change to what exists; leaving it alone is not
	if (config->blur_cache != wm->blur_cache) {
		blur_cache_set(wm, config->blur_cache);
	}

	// The backdrop, as the file wrote it. The colour comes first and stays
	// underneath an image: its alpha is composited over that colour, and a path
	// that cannot be read is reported and leaves the colour — a reload is not
	// refused because of a picture, but it does not leave the previous one up as
	// if nothing had happened either
	const struct background_setting *setting = &config->background;
	struct background next = {0};
	switch (setting->kind) {
	case BACKGROUND_SOLID:
		background_solid(&next, setting->a);
		break;
	case BACKGROUND_CHECKER:
		background_checker(&next, setting->cell, setting->a, setting->b);
		break;
	case BACKGROUND_GRADIENT:
		background_gradient(&next, setting->angle, setting->a, setting->b);
		break;
	case BACKGROUND_IMAGE: {
		background_solid(&next, setting->a);
		next.fit = setting->fit;
		char detail[256];
		// A failed decode leaves the colour it started from: the picture is
		// reported, the screen is not left black
		if (!background_image(&next, setting->path, detail, sizeof(detail))) {
			wlr_log(WLR_ERROR, "wet: background: %s", detail);
		}
		break;
	}
	}
	background_apply(wm, &next);
	effects_refresh(wm);
	// The session's clock is the file's too: the timers are made again here, and
	// a file that no longer asks for `idle_dpms` gives back the screens it put
	// out
	idle_reload(wm);
	// `float_ontop` decides the stack and not the box, so a reload that flips it
	// has nothing to lay out and still has to raise the floating windows
	restack(wm);
	if (relayout) {
		arrange(wm);
	}
	// The launcher bar: the names are files, so they are resolved here and not
	// in the parse, and a list that changed is a new bar on every screen
	bar_start(wm);
	// The signpost of a session with no config file is a plate for a session
	// without one: a file read — this one — is the answer it asked for
	welcome_close(wm);
	// The menu's plate was drawn with the old colours and the old preferred
	// names, and its entries are the files it read when it opened: both are the
	// new file's now, so the plate goes and the next `menu` reads them again
	menu_close(wm);
	// The infobar is the second plate, with its dots and its slots
	infobar_start(wm);
	// The file asks for room the bar cannot take with it: a bar that comes and
	// goes would move the tiling with the pointer, so it reserves nothing
	if (wm->config.infobar_space && wm->config.infobar_shown
			&& wm->config.infobar_hover > 0) {
		wlr_log(WLR_ERROR, "wet: infobar_space needs a bar that stands: "
			"`infobar = %s %d` comes and goes, so it reserves nothing",
			bar_position_to_name(wm->config.infobar_position),
			wm->config.infobar_hover);
	}
	// The plate has its new thickness and its new edge, and the area the tiling
	// gets is what the plate just changed: `arrange_layers()` is where that is
	// computed, and it arranges on its own when the area moved
	if (infobar_reserved(wm) != reserved_before) {
		struct output *output;
		wl_list_for_each(output, &wm->outputs, link) {
			if (!output->off) {
				arrange_layers(wm, output->wlr_output);
			}
		}
	}
	// ...and the clocks of its modules, after the bar they draw on exists
	modules_start(wm);
	// The names, the bindings, the rules and the effects: `settings` says all of
	// it, and a reload is exactly when a person looks
	runtime_changed(wm);
	// The workspace count and the workspace layouts may have moved: `session`
	// is the file that lists them
	runtime_session_changed(wm);
}

/* Startup: the source from the environment or the XDG directories, the defaults,
 * and the entries if there are any. A line that does not read keeps its default
 * and says so — at ERROR in the log and on the plate — because a compositor that
 * will not start, or that throws away the whole file, over one typo is one you
 * cannot fix from inside it. Only a file that cannot be opened at all is the
 * file ignored whole. */
void config_start(struct wm *wm) {
	struct config_location location;
	config_location_get(&location);
	wm->config_inline = location.inline_text;
	// The env string has no path: the log says where the settings came from,
	// and the watcher and the stamp stay out of it
	snprintf(wm->config_path, sizeof(wm->config_path), "%s",
			location.inline_text ? "$WET_CONFIG" : location.text);

	struct config config;
	config_defaults(&config);
	struct warnings warnings = {0};
	if (wm->config_inline || wm->config_path[0] != '\0') {
		char err[256];
		if (config_parse_location(&location, &config, err, sizeof(err),
				&warnings)) {
			wlr_log(WLR_INFO, "wet: config from %s", wm->config_path);
		} else if (strstr(err, "cannot open") == NULL) {
			// Missing is the normal case; unreadable is worth saying out loud
			wlr_log(WLR_ERROR, "wet: %s", err);
			wlr_log(WLR_ERROR, "wet: keeping the defaults");
			config_defaults(&config);
		}
	}
	// A session with nothing to read at all: no source named, or a source no file
	// is at. The parse treats both as the defaults and says nothing — a compositor
	// that will not start over a missing file is one you cannot fix from inside
	// it — so the plate that says which keys work and where the file goes is the
	// one thing between a person and a screen that looks like a desktop that does
	// nothing (src/welcome.c). A file that is there is the session's whatever it
	// says: a broken one has its own toast, which names a line
	struct config_stamp stamp;
	config_stamp_get(location.inline_text ? "" : location.text, &stamp);
	wm->config_none = !location.inline_text && !stamp.present;
	config_apply(wm, &config, true);
	// After the apply, so the plate is drawn in the file's own colours and for
	// the file's own `notify_timeout`, and not in whatever the defaults are at
	// the moment the file is read
	warnings_log(&warnings);
	warnings_show(wm, &warnings);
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

/* FNV-1a over the bytes: a few kilobytes once a second is nothing, and it is
 * the content that says whether a file changed, not a timestamp two edits can
 * share. */
static unsigned long long stamp_hash(const char *data, size_t length) {
	unsigned long long hash = 1469598103934665603ULL;
	for (size_t i = 0; i < length; i++) {
		hash ^= (unsigned char)data[i];
		hash *= 1099511628211ULL;
	}
	return hash;
}

void config_stamp_set(struct config_stamp *stamp, const char *data,
		size_t length) {
	stamp->present = true;
	stamp->hash = stamp_hash(data != NULL ? data : "", length);
	stamp->size = (long long)length;
}

/* A file as it is now, for the stamp a read leaves behind and the watcher
 * compares. A file that is not there is a stamp of its own: creating one is an
 * edit, and so is the first save of a config nobody had. */
void config_stamp_get(const char *path, struct config_stamp *stamp) {
	struct stat st;
	if (path[0] == '\0' || stat(path, &st) != 0) {
		stamp->present = false;
		stamp->hash = 0;
		stamp->size = 0;
		return;
	}
	stamp->present = true;
	stamp->hash = 0;
	stamp->size = 0;
	FILE *file = fopen(path, "rb");
	if (file == NULL) {
		return;
	}
	unsigned long long hash = 1469598103934665603ULL;
	char buffer[4096];
	size_t n;
	long long size = 0;
	while ((n = fread(buffer, 1, sizeof(buffer), file)) > 0) {
		for (size_t i = 0; i < n; i++) {
			hash ^= (unsigned char)buffer[i];
			hash *= 1099511628211ULL;
		}
		size += (long long)n;
	}
	fclose(file);
	stamp->hash = hash;
	stamp->size = size;
}

bool config_stamp_same(const struct config_stamp *a,
		const struct config_stamp *b) {

	if (a->present != b->present) {
		return false;
	}
	if (!a->present) {
		return true;
	}
	return a->hash == b->hash && a->size == b->size;
}

/* `reload`: the same source, read again — the file, or the env string, which is
 * why it is looked up again rather than remembered. Nothing is applied unless all
 * of it parses, and the error says which line is wrong. The stamp is taken either
 * way: a `reload` of a file caught half-written is one report, and a `reload` of
 * the same file again is a second, because a key was pressed. */
bool config_reload(struct wm *wm, char *err, size_t errlen) {
	struct config_location location;
	config_location_get(&location);
	if (location.text[0] == '\0') {
		snprintf(err, errlen, "no config: $WET_CONFIG and "
			"$XDG_CONFIG_HOME are empty");
		notify_error(wm, err);
		return false;
	}
	if (!location.inline_text) {
		config_stamp_get(location.text, &wm->config_stamp);
	}
	struct config config;
	config_defaults(&config);
	struct warnings warnings = {0};
	if (!config_parse_location(&location, &config, err, errlen, &warnings)) {
		// On screen as well as in the log: `reload` is a key, and the terminal
		// the compositor was started from is behind the windows by then. Both
		// callers — the key and the channel — go through here, so the message
		// is in one place
		notify_error(wm, err);
		return false;
	}
	config_apply(wm, &config, false);
	notify_error_clear(wm);
	warnings_log(&warnings);
	warnings_show(wm, &warnings);
	return true;
}

/* The live config: `$XDG_RUNTIME_DIR/wet/settings`, as `runtime.c` hands it over
 * when it changed. It is a whole config — the dump of a session parses back into
 * the struct it came from — so it is applied the way a `reload` is and differs
 * from one in where it came from and not in what it may say: effects, gaps,
 * layouts, names, binds, the backdrop. A `reload` is still the config file, which
 * is the answer to "put it back the way the file says". */
bool config_apply_settings(struct wm *wm, const char *path, char *err,
		size_t errlen) {
	struct config config;
	config_defaults(&config);
	// Strict, unlike the config file: this one is a whole state the compositor
	// dumped, so a line that does not read is the file not being that state
	// (`src/runtime.c` says so and leaves the screen as it was). The file a
	// person writes is the lenient one — a typo there is a line, and the other
	// lines are still theirs
	if (!config_parse_settings(path, &config, err, errlen)) {
		return false;
	}
	config_apply(wm, &config, false);
	return true;
}
