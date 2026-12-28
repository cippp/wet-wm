/*
 * New-wm's own file: the backend, the display, the seat's devices' first
 * setup, and the loop. Everything with a policy is in another file; this one only
 * starts things and stops them.
 */
#include "wm.h"

#include "modules.h"
#include "protocols/protocols.h"
#include "welcome.h"

#include <wlr/types/wlr_presentation_time.h>

#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

/* Destroys whatever exists, in the order wlroots wants: no listener may be left
 * on an object that is being freed. */
void wm_fini(struct wm *wm) {
	// The display destroys the clients below, and each one re-arranges
	wm->shutting_down = true;
	// XWayland first: it is a client of this display like any other, and its X11
	// windows go through the same destroy path (this also ends the process)
	if (wm->xwayland != NULL) {
		wlr_xwayland_destroy(wm->xwayland);
	}
	// The windows that are closing are copies of clients the display is about
	// to destroy: the nodes go with the scene, the entries are ours
	struct fading_window *fading, *next;
	wl_list_for_each_safe(fading, next, &wm->fading, link) {
		wl_list_remove(&fading->link);
		free(fading);
	}
	if (wm->settings_watch != NULL) {
		// The source belongs to the display's loop, so it goes before the loop
		wl_event_source_remove(wm->settings_watch);
		wm->settings_watch = NULL;
	}
	runtime_osd_fini(wm);
	if (wm->revive_timer != NULL) {
		// Same loop, same reason: a panel that is waiting for its grace
		wl_event_source_remove(wm->revive_timer);
		wm->revive_timer = NULL;
	}
	if (wm->new_output_added) {
		wl_list_remove(&wm->new_output.link);
	}
	if (wm->new_toplevel_added) {
		wl_list_remove(&wm->new_toplevel.link);
	}
	if (wm->decoration_manager != NULL) {
		// The manager asserts on the way out that nobody listens any more
		wl_list_remove(&wm->new_decoration.link);
	}
	if (wm->new_layer_surface_added) {
		wl_list_remove(&wm->new_layer_surface.link);
	}
	if (wm->new_input_added) {
		wl_list_remove(&wm->new_input.link);
	}
	if (wm->seat != NULL) {
		wl_list_remove(&wm->request_set_cursor.link);
	}
	if (wm->clipboard.started) {
		// The seat asserts on the way out that nobody listens any more
		wl_list_remove(&wm->clipboard.request_selection.link);
		wl_list_remove(&wm->clipboard.request_primary_selection.link);
	}
	// The same for the managers of src/protocols/: each one asserts on its way
	// out that nothing is left listening to it
	if (wm->activation.manager != NULL) {
		wl_list_remove(&wm->activation.request_activate.link);
	}
	if (wm->cursor_shape.manager != NULL) {
		wl_list_remove(&wm->cursor_shape.request_set_shape.link);
	}
	if (wm->system_bell.manager != NULL) {
		wl_list_remove(&wm->system_bell.ring.link);
	}
	if (wm->capture.toplevels != NULL) {
		wl_list_remove(&wm->capture.capture_request.link);
	}
	if (wm->capture.outputs != NULL) {
		wl_list_remove(&wm->capture.output_capture_request.link);
	}
	if (wm->session_lock_manager != NULL) {
		// The manager asserts on the way out that nothing is left listening
		wl_list_remove(&wm->new_session_lock.link);
	}
	output_management_fini(wm);
	// The bus first: its fd is this event loop's, and the loop goes with it
	notify_bus_fini(wm);
	// Before the scene goes, which is what its tree and its timer belong to
	notify_fini(wm);
	sound_fini(wm);
	// The bar's clocks and the children they started go before the loop does
	modules_finish(wm);
	control_destroy(wm->control);
	if (wm->cursor_mgr != NULL) {
		wlr_xcursor_manager_destroy(wm->cursor_mgr);
	}
	if (wm->cursor != NULL) {
		// wlr_cursor_destroy() refuses a cursor that still has listeners
		wl_list_remove(&wm->cursor_motion.link);
		wl_list_remove(&wm->cursor_motion_absolute.link);
		wl_list_remove(&wm->cursor_button.link);
		wl_list_remove(&wm->cursor_axis.link);
		wl_list_remove(&wm->cursor_frame.link);
		wlr_cursor_destroy(wm->cursor);
	}
	if (wm->backend != NULL) {
		wlr_backend_destroy(wm->backend);
	}
	// After the backend: it is what opened the session
	if (wm->session != NULL) {
		wlr_session_destroy(wm->session);
	}
	if (wm->allocator != NULL) {
		wlr_allocator_destroy(wm->allocator);
	}
	// Before the renderer: the last reference deletes the GL program, and that
	// needs the context the renderer owns
	wlr_fx_effect_shader_unref(wm->animation_shader);
	wlr_fx_effect_shader_unref(wm->animation_close_shader);
	if (wm->renderer != NULL) {
		wlr_renderer_destroy(wm->renderer);
	}
	if (wm->display != NULL) {
		wl_display_destroy(wm->display);
	}
}

int env_int(const char *name, int fallback) {
	const char *value = getenv(name);
	if (value == NULL || *value == '\0') {
		return fallback;
	}
	char *end = NULL;
	long parsed = strtol(value, &end, 10);
	if (end == value || parsed <= 0 || parsed > 16384) {
		wlr_log(WLR_ERROR, "%s=%s is not a size, using %d", name, value,
			fallback);
		return fallback;
	}
	return (int)parsed;
}

/* `--dump-config`: the config that would be read, in the file's own syntax, on
 * stdout, and nothing else. No display and no backend — it is the one thing
 * about a session that can be asked for without starting one, and what the
 * harness reads when it needs to know what the WM actually took. The warnings
 * go to stderr, where a dump can be piped away from them. */
static int config_dump_main(void) {
	struct config_location location;
	config_location_get(&location);
	struct config config;
	config_defaults(&config);
	struct warnings warnings = {0};
	char err[256] = "";
	if (!config_parse_location(&location, &config, err, sizeof(err),
			&warnings)) {
		fprintf(stderr, "wet: %s\n", err);
		return 1;
	}
	for (int i = 0; i < warnings.count; i++) {
		fprintf(stderr, "wet: config: %s\n", warnings.text[i]);
	}
	config_dump(&config, &location, stdout);
	return 0;
}

/* `--tick`: ask the running session to run one pass of its watcher now and
 * wait for the reply. The socket is the session's control channel, so this is
 * one command like any other; a file that does not apply is an error, and a
 * layout that changed is answered after its windows commit. */
static int tick_main(void) {
	const char *path = getenv("UMBRELLA_CONTROL");
	char socket_path[PATH_MAX];

	if (path == NULL || path[0] == '\0') {
		const char *runtime = getenv("XDG_RUNTIME_DIR");
		if (runtime == NULL || runtime[0] != '/') {
			fprintf(stderr, "wet: --tick: no $XDG_RUNTIME_DIR and no "
				"$UMBRELLA_CONTROL\n");
			return 1;
		}
		snprintf(socket_path, sizeof(socket_path), "%s/umbrella-wm.sock",
			runtime);
		path = socket_path;
	}
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		fprintf(stderr, "wet: --tick: socket: %s\n", strerror(errno));
		return 1;
	}
	struct sockaddr_un address = {0};
	address.sun_family = AF_UNIX;
	size_t path_length = strlen(path);
	if (path_length >= sizeof(address.sun_path)) {
		fprintf(stderr, "wet: --tick: %s: path too long\n", path);
		close(fd);
		return 1;
	}
	memcpy(address.sun_path, path, path_length + 1);
	struct timeval timeout = { .tv_sec = 15 };
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
	if (connect(fd, (struct sockaddr *)&address, sizeof(address)) != 0) {
		fprintf(stderr, "wet: --tick: %s: %s\n", path, strerror(errno));
		if (getenv("UMBRELLA_CONTROL") == NULL
				|| getenv("UMBRELLA_CONTROL")[0] == '\0') {
			fprintf(stderr, "wet: --tick: a plain session has no control "
				"channel; start wet with --control\n");
		}
		close(fd);
		return 1;
	}
	const char request[] = "tick\n";
	ssize_t sent = write(fd, request, sizeof(request) - 1);
	if (sent != (ssize_t)(sizeof(request) - 1)) {
		fprintf(stderr, "wet: --tick: %s: %s\n", path,
			sent < 0 ? strerror(errno) : "the command was not sent");
		close(fd);
		return 1;
	}
	char reply[4096] = "";
	size_t used = 0;
	while (used + 1 < sizeof(reply)) {
		ssize_t got = read(fd, reply + used, sizeof(reply) - 1 - used);
		if (got < 0 && errno == EINTR) {
			continue;
		}
		if (got <= 0) {
			break;
		}
		used += (size_t)got;
		reply[used] = '\0';
		char *newline = strchr(reply, '\n');
		if (newline != NULL) {
			*newline = '\0';
			break;
		}
	}
	close(fd);
	if (used == 0) {
		fprintf(stderr, "wet: --tick: no reply from %s\n", path);
		return 1;
	}
	if (strncmp(reply, "OK ", 3) == 0) {
		return 0;
	}
	if (strncmp(reply, "ERR ", 4) == 0) {
		const char *message = strstr(reply + 4, ": ");
		fprintf(stderr, "wet: --tick: %s\n",
			message != NULL ? message + 2 : reply + 4);
		return 1;
	}
	fprintf(stderr, "wet: --tick: unexpected reply: %s\n", reply);
	return 1;
}

static void usage(const char *program) {
	fprintf(stderr,
		"usage: %s [-d] [--control] [-s command] [--test] [-l | --ls] "
		"[--tick] [--dump-config] [-h | --help]\n\n"
		"With no arguments it is a session: the backend WLR_BACKENDS names "
		"(drm, wayland\n"
		"or x11) and the seat's input, with no control channel.\n\n"
		"  -d             the debug log: every command, client and frame\n"
		"  --control      a session with the control channel at\n"
		"                 $XDG_RUNTIME_DIR/umbrella-wm.sock (or "
		"$UMBRELLA_CONTROL)\n"
		"  -s command     a program to start once the socket is there, run "
		"the way\n"
		"                 a binding's command is (through /bin/sh, in a "
		"session of\n"
		"                 its own), like dwl's -s\n"
		"  --test         the headless fixture a scenario drives: an output "
		"of its own,\n"
		"                 no input, nothing a person can see, and a control "
		"channel\n"
		"                 at $UMBRELLA_CONTROL (default "
		"$XDG_RUNTIME_DIR/wet-test.sock)\n"
		"  -l, --ls       the state of the running session — "
		"$XDG_RUNTIME_DIR/wet/state\n"
		"                 — as the screens, their workspaces and their "
		"windows, then\n"
		"                 exits\n"
		"  --tick         read settings and session now, as the second timer "
		"would,\n"
		"                 then exits; fails if a file does not apply\n"
		"  --dump-config  the config that would be read, in the file's own "
		"syntax, then\n"
		"                 exits\n",
		program);
}

/* One row per channel command: the name it is called by, the handler and the
 * usage `help` prints. A table and not one `control_add_command()` call per
 * command, so a command cannot be added and left out of `help` (and the test
 * under wet-wm reads this list back). */
struct control_entry {
	const char *name;
	control_command_func_t run;
	const char *usage;
};

static void cmd_help(struct control *control, int argc, char **argv,
		void *data);

static const struct control_entry control_commands[] = {
	{ "outputs", cmd_outputs, "outputs" },
	{ "xwayland", cmd_xwayland, "xwayland" },
	{ "notify", cmd_notify, "notify <text...>" },
	{ "osd", cmd_osd, "osd <name> <value 0..100> [text...]" },
	{ "output_dpms", cmd_output_dpms, "output_dpms <name>" },
	{ "spawn_client", cmd_spawn_client, "spawn_client <command>" },
	{ "settle", cmd_settle, "settle" },
	{ "move", cmd_move, "move <id> <x> <y>" },
	{ "layout", cmd_layout, "layout <tile|float|monocle|grid|deck>" },
	{ "animations", cmd_animations, "animations <ms>" },
	{ "workspace", cmd_workspace, "workspace [n]" },
	{ "tick", cmd_tick, "tick" },
	{ "rules", cmd_rules, "rules [<client id>]" },
	{ "reload", cmd_reload, "reload" },
	{ "gaps", cmd_gaps, "gaps <px>" },
	{ "out_gaps", cmd_out_gaps, "out_gaps <px>" },
	{ "card", cmd_card, "card <id> <x> <y> <width> <height>" },
	{ "card_clear", cmd_card_clear, "card_clear" },
	{ "card_clip", cmd_card_clip, "card_clip <0|1>" },
	{ "card_outputs", cmd_card_outputs, "card_outputs" },
	{ "signal_client", cmd_signal_client, "signal_client <id> <signal> [commit]" },
	{ "focus", cmd_focus, "focus <id>" },
	{ "focused", cmd_focused, "focused" },
	{ "key", cmd_key, "key [mods+]<key>" },
	{ "type", cmd_type, "type <text>" },
	{ "key_press", cmd_key_press, "key_press <keycode> [mods]" },
	{ "key_release", cmd_key_release, "key_release <keycode> [mods]" },
	{ "key_send", cmd_key_send, "key_send <keycode> [commit]" },
	{ "pointer", cmd_pointer, "pointer <x> <y> [button]" },
	{ "scroll", cmd_scroll, "scroll <vertical|horizontal> <delta> [discrete]" },
	{ "pointer_press", cmd_pointer_press, "pointer_press <x> <y> <left|right> [mods] [commit]" },
	{ "pointer_motion", cmd_pointer_motion, "pointer_motion <x> <y>" },
	{ "pointer_release", cmd_pointer_release, "pointer_release <left|right>" },
	{ "wait_mapped", cmd_wait_mapped, "wait_mapped <id>" },
	{ "wait_committed", cmd_wait_committed, "wait_committed <id>" },
	{ "wait_popups", cmd_wait_popups, "wait_popups <count>" },
	{ "add_output", cmd_add_output, "add_output <width> <height>" },
	{ "set_effects", cmd_set_effects, "set_effects [blur <passes> <radius>] [shadow <sigma>] [radius <pixels>]" },
	{ "animate", cmd_animate, "animate" },
	{ "animation_clock", cmd_animation_clock, "animation_clock <ms>" },
	{ "set_wallpaper", cmd_set_wallpaper, "set_wallpaper solid <RRGGBB> | checker <cell> <RRGGBB> <RRGGBB>" },
	{ "kill_wallpaper", cmd_kill_wallpaper, "kill_wallpaper" },
	{ "blur_cache", cmd_blur_cache, "blur_cache [<0|1>]" },
	{ "border", cmd_border, "border <px>" },
	{ "blur_rect", cmd_blur_rect, "blur_rect <width> <height>" },
	{ "perf_start", cmd_perf_start, "perf_start" },
	{ "perf_frame", cmd_perf_frame, "perf_frame <x> <y> <w> <h>" },
	{ "perf_stop", cmd_perf_stop, "perf_stop <path>" },
	{ "corner_radii", cmd_corner_radii, "corner_radii <tl> <tr> <br> <bl>" },
	{ "theater", cmd_theater, "theater [<0|1>]" },
	{ "transparency", cmd_transparency, "transparency [<0|1>]" },
	{ "scene_dump", cmd_scene_dump, "scene_dump" },
	{ "render_log", cmd_render_log, "render_log [<0|1>]" },
	{ "frame_stats", cmd_frame_stats, "frame_stats" },
	{ "output_transform", cmd_output_transform, "output_transform <normal|90|180|270|flipped...>" },
	{ "output_mode", cmd_output_mode, "output_mode <name> <width> <height>" },
	{ "remove_output", cmd_remove_output, "remove_output <name>" },
	{ "place", cmd_place, "place <id>" },
	{ "monitor", cmd_monitor, "monitor <name> <on|off>" },
	{ "output_scale", cmd_output_scale, "output_scale <scale>" },
	{ "dump_framebuffer", cmd_dump, "dump_framebuffer <output|-> <path>" },
	{ "dump", cmd_dump, "dump <output|-> <path>" },
	{ "dump_partial", cmd_dump_partial, "dump_partial <output|-> <path>" },
	{ "peek", cmd_peek, "peek <output|-> <path>" },
	{ "shoot", cmd_shoot, "shoot <window|screen> <path>" },
	{ "quit", cmd_quit, "quit" },
	{ "help", cmd_help, "help [<command>]" },
};

/* help [<command>]: the commands and their usage, one per line. Without an
 * argument the whole table; with one name only that line, so a script can ask
 * whether a build has a command it wants. */
static void cmd_help(struct control *control, int argc, char **argv, void *data) {
	(void)data;

	if (argc > 2) {
		control_reply_err(control, argv[0], "usage: help [<command>]");
		return;
	}
	const char *only = argc == 2 ? argv[1] : NULL;
	bool found = false;
	for (size_t i = 0;
			i < sizeof(control_commands) / sizeof(control_commands[0]);
			i++) {
		if (only != NULL && strcmp(control_commands[i].name, only) != 0) {
			continue;
		}
		control_reply(control, "%s\n", control_commands[i].usage);
		found = true;
	}
	if (!found) {
		control_reply_err(control, argv[0], "unknown command `%s`", only);
		return;
	}
	control_reply_ok(control, argv[0]);
}

int main(int argc, char **argv) {
	bool debug = false;
	bool test_mode = false;
	bool control_flag = false;
	bool dump_config = false;
	bool ls = false;
	bool tick = false;
	// dwl's -s: a program started with the session, once the socket a client
	// needs is listening
	const char *startup_command = NULL;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-d") == 0) {
			debug = true;
		} else if (strcmp(argv[i], "-h") == 0
				|| strcmp(argv[i], "--help") == 0) {
			usage(argv[0]);
			return 0;
		} else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
			startup_command = argv[++i];
		} else if (strcmp(argv[i], "--test") == 0) {
			test_mode = true;
		} else if (strcmp(argv[i], "--control") == 0) {
			control_flag = true;
		} else if (strcmp(argv[i], "--dump-config") == 0) {
			dump_config = true;
		} else if (strcmp(argv[i], "--ls") == 0 || strcmp(argv[i], "-l") == 0) {
			ls = true;
		} else if (strcmp(argv[i], "--tick") == 0) {
			tick = true;
		} else {
			usage(argv[0]);
			return 1;
		}
	}
	if (dump_config) {
		return config_dump_main();
	}
	if (ls) {
		return ls_main();
	}
	if (tick) {
		return tick_main();
	}
	// The argument decides, not the environment: a nested session a scenario
	// starts (test/nested.py) has a control channel too, and it is not a fixture
	const bool wm_mode = !test_mode;
	const bool with_control = test_mode || control_flag;
	wlr_log_init(debug ? WLR_DEBUG : WLR_INFO, NULL);

	// Someone who asked for the fixture is told what it is, and what the
	// compositor they want is called: the harness always names its channel, so
	// this line only ever reaches a person
	if (test_mode && getenv("UMBRELLA_CONTROL") == NULL) {
		wlr_log(WLR_INFO, "wet: headless fixture, no window and no input; "
			"run `wet` for a session (WLR_BACKENDS=wayland, x11 or "
			"drm)");
	}

	struct wm wm = {0};
	wm.wm_mode = wm_mode;
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.clients);
	wl_list_init(&wm.unmanaged);
	wl_list_init(&wm.focus_order);
	wl_list_init(&wm.keyboards);
	wl_list_init(&wm.layer_surfaces);
	wl_list_init(&wm.popup_watches);
	wl_list_init(&wm.fading);
	wm.popup_wait = -1;
	// Solid green, as the rect this replaced was: a scenario that wants a
	// backdrop with something to blur asks for the checker
	wm.background = (struct background){ .cell = 0, .a = 0xff00ff00,
		.b = 0xffffffff };
	wm.background_set = true;
	wm.border_width = BORDER_WIDTH;
	// dwl's numbers: the master column is 55% of the width and holds one window,
	// which is also what the layout had before the two were adjustable. Each
	// workspace keeps its own, so they all start here, and the layout is FLOAT
	// (zero) until the file's `layout` or a key says otherwise
	for (int i = 0; i < WORKSPACES; i++) {
		wm.workspaces[i].mfact = 0.55f;
		wm.workspaces[i].nmaster = 1;
	}
	// The workspace that is on screen when it starts, and the only one anything
	// is on until a keybinding moves a window. `previous_workspace` starts on the
	// same one, which is what makes the first press of its digit a no-op instead
	// of a jump to a workspace nobody has seen
	wm.workspace = 1;
	wm.previous_workspace = 1;
	// The session's own start, in the animations' clock: `startup_inhibit`
	// measures from here, and it is taken before anything pins the clock
	wm.startup_ms = animation_now(&wm);

	wm.display = wl_display_create();
	if (wm.display == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create a display");
		return 1;
	}

	if (wm_mode) {
		// The backend the user runs it on: a nested Wayland window, an X11 window,
		// or the seat itself (drm), chosen with WLR_BACKENDS as usual
		wm.backend = wlr_backend_autocreate(wl_display_get_event_loop(wm.display),
			&wm.session);
	} else {
		wm.backend = wlr_headless_backend_create(
			wl_display_get_event_loop(wm.display));
	}
	if (wm.backend == NULL) {
		if (wm_mode) {
			wlr_log(WLR_ERROR, "wet: cannot create a backend (see "
				"WLR_BACKENDS)");
		} else {
			wlr_log(WLR_ERROR, "wet: cannot create the headless backend");
		}
		goto error_display;
	}

	wm.renderer = wlr_renderer_autocreate(wm.backend);
	if (wm.renderer == NULL) {
		wlr_log(WLR_ERROR, "wet: no renderer (is a DRM node available?)");
		goto error_backend;
	}
	wlr_renderer_init_wl_display(wm.renderer, wm.display);

	// The open animation's program, compiled here: an effect program needs the
	// renderer's context, and the one the renderer just made current is still
	// this thread's. There is no program on a renderer without the pass, and then
	// `animate` refuses instead of drawing nothing.
	if (wlr_renderer_is_gles2(wm.renderer)) {
		wm.animation_shader = wlr_fx_effect_shader_create(wm.renderer,
			FX_EFFECT_WINDOW, animation_source, "wet: open");
		wm.animation_close_shader = wlr_fx_effect_shader_create(wm.renderer,
			FX_EFFECT_WINDOW, animation_close_source, "wet: close");
		if (wm.animation_shader == NULL || wm.animation_close_shader == NULL) {
			wlr_log(WLR_ERROR, "wet: the animations' programs did not "
				"build");
			goto error_renderer;
		}
	}
	// Vulkan draws the built-in fades from the pass, with no program at all
	wm.animation_supported = wm.animation_shader != NULL ||
		wlr_renderer_is_vk(wm.renderer);

	wm.allocator = wlr_allocator_autocreate(wm.backend, wm.renderer);
	if (wm.allocator == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the allocator");
		goto error_renderer;
	}

	// Version 6: the surface role and the buffer release events the effects'
	// tests use
	struct wlr_compositor *compositor = wlr_compositor_create(wm.display, 6,
		wm.renderer);
	if (compositor == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create wl_compositor");
		goto error_allocator;
	}

	// A window can be more than one surface: without the global a client cannot
	// make a subsurface, and the scene's subsurface trees never have anything to
	// draw (`--subsurface` on the test client, and a card has to cover them)
	if (wlr_subcompositor_create(wm.display) == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create wl_subcompositor");
		goto error_allocator;
	}

	// A capture is only worth comparing if it is the composed frame. With direct
	// scanout on, the committed buffer is the client's, whose size can differ
	// from the output's — the headless backend accepts any size, so a 800x600
	// window ends up as the "output" buffer of a 400x300 screen. An existing
	// value wins, so a scenario can still ask for the scanout path.
	if (getenv("WLR_SCENE_DISABLE_DIRECT_SCANOUT") == NULL) {
		setenv("WLR_SCENE_DISABLE_DIRECT_SCANOUT", "1", 0);
	}

	wm.output_layout = wlr_output_layout_create(wm.display);
	wm.scene = wlr_scene_create();
	if (wm.output_layout == NULL || wm.scene == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the scene");
		goto error_allocator;
	}
	wm.scene_layout = wlr_scene_attach_output_layout(wm.scene, wm.output_layout);
	// The font for the WM's own messages, once, before anything can ask for one:
	// a build without it says so here and the message stays a log line
	if (!notify_init(&wm)) {
		wlr_log(WLR_INFO, "wet: no text for messages (built without fcft, or no "
			"font matches)");
	}
	// The list of signpost plates, before a config read can try to clear it
	welcome_init(&wm);
	// The players the notifications start, and the one signal source that
	// reaps them
	sound_init(&wm);
	// The bus a notification arrives on, if this session has one and no daemon
	// already answers for the name: the log line is the whole of what a session
	// without either loses
	notify_bus_init(&wm);

	// One tree per layer, in the order the protocol names them. The windows come
	// after these, so the top and the overlay layers are raised when they are
	// used (layer_tree_raise())
	for (int i = 0; i <= ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY; i++) {
		wm.layer_trees[i] = wlr_scene_tree_create(&wm.scene->tree);
		if (wm.layer_trees[i] == NULL) {
			wlr_log(WLR_ERROR, "wet: cannot create the layer trees");
			goto error_allocator;
		}
	}

	wm.seat = wlr_seat_create(wm.display, "seat0");
	if (wm.seat == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the seat");
		goto error_allocator;
	}
	// ext-idle-notify-v1, which is what a locker's daemon asks for: the global
	// and the timer the inhibitor goes out on (src/idle.c)
	if (!idle_init(&wm)) {
		goto error_allocator;
	}
	// ext-session-lock-v1: the global a locker asks for, and the gate every input
	// path below it tests (src/lock.c)
	if (!lock_init(&wm)) {
		wlr_log(WLR_ERROR, "wet: cannot create the session lock manager");
		goto error_allocator;
	}
	if (!wm_mode) {
		// The fixture has no input device, but the channel drives input: the seat
		// says it has a keyboard and a pointer, so a client asks for them and
		// `key_send` has a surface to put a key on. A session sets its own, from
		// the devices the backend announces
		wlr_seat_set_capabilities(wm.seat,
			WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
	}
	// The image a client draws for its own pointer: the event is the seat's, and
	// a session and the fixture both have one
	cursor_image_init(&wm);

	// XWayland, started with the compositor: dwl's choice, and the one that keeps
	// the two clipboards in step. Lazy would spare a Wayland-only session one
	// process, and it loses what was copied before the first X11 client connected:
	// the xwm only learns about a Wayland selection from the seat's change, and
	// there is no xwm to hear it while the server is not running. A wlroots built
	// without XWayland answers NULL, and the compositor goes on without it — an
	// X11 program then says it cannot open the display, which is the truth
	wm.xwayland = wlr_xwayland_create(wm.display, compositor, false);
	if (wm.xwayland != NULL) {
		// The environment gets it before the server is up: a program this
		// compositor starts inherits it, and every one of them is a client of this
		// session's Xwayland (a lazy server would never start otherwise, which is
		// what `xterm: DISPLAY is not set` was)
		const char *display = wm.xwayland->display_name;
		if (display != NULL && setenv("DISPLAY", display, 1) != 0) {
			wlr_log(WLR_ERROR, "wet: cannot set DISPLAY for Xwayland");
		}
		wm.xwayland_ready.notify = handle_xwayland_ready;
		wl_signal_add(&wm.xwayland->events.ready, &wm.xwayland_ready);
		wm.xwayland_new_surface.notify = handle_xwayland_new_surface;
		wl_signal_add(&wm.xwayland->events.new_surface,
			&wm.xwayland_new_surface);
		wm.xwayland_destroy.notify = handle_xwayland_destroy;
		wl_signal_add(&wm.xwayland->events.destroy, &wm.xwayland_destroy);
		// The clipboard and the primary selection travel through the seat, and
		// so does the input focus: Xwayland is told which X window has it
		wlr_xwayland_set_seat(wm.xwayland, wm.seat);
	} else {
		wlr_log(WLR_INFO, "wet: no XWayland in this build: X11 programs will "
			"not start");
	}

	// The clipboard and the primary selection, which the seat holds: a terminal
	// asks for the global before it draws anything (`foot`: "no clipboard
	// available"), and a copy is only a copy once the seat has the source
	if (!clipboard_init(&wm)) {
		goto error_allocator;
	}

	// The rest of what a terminal asks for before it draws, one global each: a
	// client that finds none of them says so on its first line, and a warning in
	// the window a person just opened is the kind of thing that makes them read
	// the compositor's log instead of their shell. None of these is decoration:
	// the activation is a focus, the cursor shapes are the cursor's, the text
	// input is which field the keyboard is in, the icon and the bell are things
	// this compositor has no place to show yet (src/protocols/ says why each one
	// is a global and nothing more)
	if (!activation_init(&wm) || !cursor_shape_init(&wm)
			|| !toplevel_icon_init(&wm) || !text_input_init(&wm)
			|| !foreign_toplevel_init(&wm) || !system_bell_init(&wm)) {
		goto error_allocator;
	}

	struct wlr_xdg_shell *xdg_shell = wlr_xdg_shell_create(wm.display, 6);
	if (xdg_shell == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create xdg-shell");
		goto error_allocator;
	}
	wm.new_toplevel.notify = handle_new_toplevel;
	wl_signal_add(&xdg_shell->events.new_toplevel, &wm.new_toplevel);
	wm.new_toplevel_added = true;

	// Server-side decorations, both protocols. xdg-decoration is the one foot
	// and alacritty speak; GTK never adopted it and asks through the obsolete
	// KDE protocol instead, which is why both are here (see docs/wet-wm.md). The
	// KDE one has no answer to give: its default mode is what a client is told
	// when it creates the object, and a later request from the client is what
	// the client gets.
	wm.decoration_manager = wlr_xdg_decoration_manager_v1_create(wm.display, 1);
	if (wm.decoration_manager == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the decoration manager");
		goto error_allocator;
	}
	wm.new_decoration.notify = handle_new_decoration;
	wl_signal_add(&wm.decoration_manager->events.new_toplevel_decoration,
		&wm.new_decoration);
	wm.kde_decoration_manager = wlr_server_decoration_manager_create(wm.display);
	if (wm.kde_decoration_manager == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the KDE decoration manager");
		goto error_allocator;
	}
	wlr_server_decoration_manager_set_default_mode(wm.kde_decoration_manager,
		WLR_SERVER_DECORATION_MANAGER_MODE_SERVER);

	// 4 is what this compositor arranges: the layers, the anchor, the margin,
	// the size, the exclusive zone and the keyboard interactivity
	struct wlr_layer_shell_v1 *layer_shell = wlr_layer_shell_v1_create(wm.display,
		4);
	if (layer_shell == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the layer shell");
		goto error_allocator;
	}
	wm.new_layer_surface.notify = handle_new_layer_surface;
	wl_signal_add(&layer_shell->events.new_surface, &wm.new_layer_surface);
	wm.new_layer_surface_added = true;

	// ext-background-effect-v1: the capability says this compositor blurs a
	// backdrop. The effect is applied here by hand from the committed region
	// (surface_blur_region()); F3 is wlroots doing it for the common case.
	if (wlr_ext_background_effect_manager_v1_create(wm.display, 1,
			EXT_BACKGROUND_EFFECT_MANAGER_V1_CAPABILITY_BLUR) == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the background-effect manager");
		goto error_allocator;
	}

	// wp-fractional-scale-v1: the client speaks it, and the preferred scale it
	// hears is the one output_scale sets. Without this global a client that asks
	// for it has nothing to bind
	(void)wlr_fractional_scale_manager_v1_create(wm.display, 1);
	// ...and wp-viewporter, without which the scale above is a number nobody may
	// draw with: a buffer at another scale is shown through a viewport, and foot
	// checks for the two together ("compositor does not implement fractional
	// scaling" when either is missing)
	if (wlr_viewporter_create(wm.display) == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the viewporter");
		goto error_allocator;
	}

	// xdg-output: an output's position and size in the layout, which a screengrab
	// or a bar asks for instead of assuming `wayland-0` is the whole screen. grim
	// without it guesses the layout, guesses 0x0, and writes an empty file
	if (wlr_xdg_output_manager_v1_create(wm.display, wm.output_layout) == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the xdg-output manager");
		goto error_allocator;
	}

	// wlr-screencopy-v1: what a screenshot (grim) or a recorder binds, and the
	// only protocol these clients can ask through instead of reading the
	// seat's `capture` on the control channel. wlroots answers it out of the
	// buffer the output committed, so what comes out is what this renderer drew,
	// effects included — a capture that went through the scene again would be a
	// second renderer with a second opinion
	if (wlr_screencopy_manager_v1_create(wm.display) == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the screencopy manager");
		goto error_allocator;
	}

	// wp-presentation: the feedback a client gets on a frame it committed — when
	// the buffer was on the panel and how many of them went by before it was.
	// Nothing here calls the feedback path by hand: the scene reports it from the
	// commit that drew the surface (types/scene/surface.c, scanned out or
	// textured), so creating the global is the whole change, and a client that
	// does not ask for it (a terminal) sees nothing new. Chromium binds it as
	// soon as it is in the registry, which is how this was noticed missing
	if (wlr_presentation_create(wm.display, wm.backend, 2) == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the presentation manager");
		goto error_allocator;
	}

	// ext-image-copy-capture: the same screenshot, over the protocol that came
	// after wlr-screencopy, and the one a program can name a *window* with
	// (`grim -T`), instead of a whole output only. Nothing here is used by the
	// compositor's own `shot`: that crops the frame it drew (src/shoot.c), which
	// needs no second render, while this one renders the window's node again
	if (!capture_init(&wm)) {
		goto error_allocator;
	}

	// wlr-output-management-v1: the screens over the socket, which is what
	// `wlr-randr` reads and changes. The protocol is wlroots'; the place a client
	// gives a screen and the refusal to leave the session with none are here
	if (!output_management_init(&wm)) {
		goto error_allocator;
	}

	wm.new_output.notify = handle_new_output;
	wl_signal_add(&wm.backend->events.new_output, &wm.new_output);
	wm.new_output_added = true;

	// The keys, the gaps and the effects: defaults, then whatever the config
	// file says. Here rather than earlier because applying them touches the
	// scene and asks the renderer what it can animate, and rather than by a
	// caller so that `wet` with no arguments is the compositor the file
	// describes
	config_start(&wm);

	if (wm_mode && !wm_input_init(&wm)) {
		wlr_log(WLR_ERROR, "wet: cannot set up the input");
		goto error_allocator;
	}

	if (!wlr_backend_start(wm.backend)) {
		wlr_log(WLR_ERROR, "wet: the backend did not start");
		goto error_allocator;
	}

	// `WLR_BACKENDS` is the list of backends to create, not a hint: naming `drm`
	// alone opens the panel and no input device at all, and every binding then
	// looks broken on a compositor that is working. The devices are announced
	// during `wlr_backend_start()`, so this is the first moment it is known.
	if (wm_mode && wl_list_empty(&wm.keyboards)) {
		wlr_log(WLR_ERROR, "wet: no keyboard: WLR_BACKENDS names the "
			"backends to create, so it needs libinput as well "
			"(WLR_BACKENDS=drm,libinput)");
	}

	// The control channel is not part of a plain session: only the test
	// fixture and a session started with --control get it. A session's socket
	// is the one a person's scripts use; the fixture's (or $UMBRELLA_CONTROL)
	// is the harness's, so a scenario and a running WM do not share a socket
	if (with_control) {
		const char *control_path = getenv("UMBRELLA_CONTROL");
		char control_buf[PATH_MAX];
		if (control_path == NULL || control_path[0] == '\0') {
			const char *runtime = getenv("XDG_RUNTIME_DIR");
			const char *name = wm_mode ? "umbrella-wm.sock" : "wet-test.sock";
			if (runtime != NULL && runtime[0] == '/') {
				snprintf(control_buf, sizeof(control_buf), "%s/%s", runtime, name);
			} else {
				snprintf(control_buf, sizeof(control_buf), "/tmp/wet-%s-%u.sock",
					wm_mode ? "control" : "test", (unsigned)getuid());
			}
			control_path = control_buf;
		}
		wm.control = control_create(wm.display, control_path);
		if (wm.control == NULL) {
			wlr_log(WLR_ERROR, "wet: cannot start the control channel");
			goto error_allocator;
		}
		chmod(control_get_socket_path(wm.control), 0600);
		for (size_t i = 0;
				i < sizeof(control_commands) / sizeof(control_commands[0]);
				i++) {
			control_add_command(wm.control, control_commands[i].name,
				control_commands[i].run, &wm);
		}
	}

	// The output is created after the listeners, so it goes through add_output().
	// A session's backend brings its own, drawn in a window or on a connector
	if (!wm_mode) {
		struct wlr_output *wlr_output = wlr_headless_add_output(wm.backend,
			env_int("UMBRELLA_WIDTH", DEFAULT_WIDTH),
			env_int("UMBRELLA_HEIGHT", DEFAULT_HEIGHT));
		if (wlr_output == NULL) {
			wlr_log(WLR_ERROR, "wet: cannot create the headless output");
			goto error_allocator;
		}
	}

	const char *socket = wl_display_add_socket_auto(wm.display);
	if (socket == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the wayland socket");
		goto error_allocator;
	}
	// A client started from here connects to this compositor, also when it was
	// started inside another session and inherited that one's socket name
	if (setenv("WAYLAND_DISPLAY", socket, 1) != 0) {
		wlr_log(WLR_ERROR, "wet: cannot set WAYLAND_DISPLAY");
		goto error_allocator;
	}
	// The harness reads this line to know where to connect
	if (wm.control != NULL) {
		printf("wet: wayland %s, control %s\n", socket,
			control_get_socket_path(wm.control));
	} else {
		printf("wet: wayland %s\n", socket);
	}
	fflush(stdout);

	// `state` and `settings` in the runtime directory: the config is applied and
	// the outputs are there, so the first write describes a session rather than a
	// compositor still being built
	runtime_start(&wm);

	// The config's `exec` lines: after the socket, because a program that starts
	// with the compositor has to be able to connect to it. `-s` is the same
	// thing from the command line, and goes after them, the way a line appended
	// to the file would
	config_autostart(&wm);
	if (startup_command != NULL) {
		spawn_command(startup_command);
	}

	wl_display_run(wm.display);

	wm_fini(&wm);
	return 0;

error_allocator:
	wm_fini(&wm);
	return 1;

error_renderer:
	wm_fini(&wm);
	return 1;

error_backend:
	wm_fini(&wm);
	return 1;

error_display:
	return 1;
}
