/*
 * The control channel's commands, one function per command: the fixture's
 * remote control. A command parses its arguments, asks the WM to do something and
 * answers on the channel; the policy it asks for lives in the other files.
 */
#include "wm.h"
#include "menu.h"

// Defined with the other output commands at the bottom; a capture and the first
// render of the fixture ask for an output by name before that
static struct output *output_by_name(struct wm *wm, const char *name);

// Defined with the commands that take an id: the commands that produce the event
// a scenario waits for arm it themselves, before the event goes out
static bool commit_wait_arm(struct control *control, struct wm *wm, int id,
		const char *cmd);

/* Starts a program the way a scenario needs it: its own process group, so it can
 * be killed as a tree, and Wayland backends pinned for the toolkits that would
 * otherwise pick X11 underneath a test compositor. */
void cmd_spawn_client(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc < 2) {
		control_reply_err(control, argv[0], "usage: spawn_client <command>");
		return;
	}

	char command[4096] = {0};
	size_t len = 0;
	for (int i = 1; i < argc; i++) {
		int n = snprintf(command + len, sizeof(command) - len, "%s%s",
			i > 1 ? " " : "", argv[i]);
		if (n < 0 || (size_t)n >= sizeof(command) - len) {
			control_reply_err(control, argv[0], "command too long");
			return;
		}
		len += (size_t)n;
	}

	pid_t pid = fork();
	if (pid < 0) {
		control_reply_err(control, argv[0], "fork failed");
		return;
	}
	if (pid == 0) {
		setsid();
		setenv("GDK_BACKEND", "wayland", 1);
		setenv("MOZ_ENABLE_WAYLAND", "1", 1);
		execl("/bin/sh", "/bin/sh", "-c", command, NULL);
		_exit(127);
	}

	wm->spawn_pending = true;
	wm->spawn_pgid = pid;
	// No reply here: the ACK is the id, and only the window knows it
}

/* Answers at the next committed frame: when the ACK arrives, everything the
 * harness asked for before it is on screen. */
void cmd_settle(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (wm->settle_pending) {
		control_reply_err(control, argv[0], "a settle is already pending");
		return;
	}
	struct output *output = first_output(wm);
	if (output == NULL) {
		control_reply_err(control, argv[0], "no output is drawing");
		return;
	}

	// Damage the whole output: a frame with nothing damaged is not committed at
	// all, so "wait for the next commit" would never answer. The damage is also
	// what the harness wants — when the ACK arrives, everything before it has
	// been rendered.
	pixman_region32_t whole;
	pixman_region32_init_rect(&whole, 0, 0, output->wlr_output->width,
		output->wlr_output->height);
	wlr_scene_output_damage(output->scene_output, &whole);
	pixman_region32_fini(&whole);

	wm->settle_pending = true;
	wm->settle_output = output->wlr_output;
	wlr_output_schedule_frame(output->wlr_output);
}

struct client *find_client(struct wm *wm, int id) {
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (client->id == id) {
			return client;
		}
	}
	return NULL;
}

/*
 * signal_client <id> <USR1|USR2|HUP|TERM|number> [commit]
 *
 * The test client commits a buffer of another color on SIGUSR1: this is how a
 * scenario changes the content of a window without depending on time. The
 * signal goes to the process, not to its group, so a client that forked keeps
 * its own handler.
 *
 * `commit` makes the command answer at the client's next commit instead of
 * immediately. A separate `wait_committed` is a race: the commit that the
 * signal triggers can reach the compositor between the reply and the next
 * command, and the wait would then be for a commit that has already happened.
 */
void cmd_signal_client(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 3 && argc != 4) {
		control_reply_err(control, argv[0],
			"usage: %s <id> <USR1|USR2|HUP|TERM|number> [commit]", argv[0]);
		return;
	}
	bool wait_commit = argc == 4 && strcmp(argv[3], "commit") == 0;
	if (argc == 4 && !wait_commit) {
		control_reply_err(control, argv[0], "unknown argument: %s", argv[3]);
		return;
	}
	// A panel or a launcher is an id the channel knows and a process like any
	// other, so the same command ends it: without this a layer surface that was
	// opened by a scenario could only be closed by killing the process by name
	struct client *client = find_client(wm, atoi(argv[1]));
	struct layer_surface *layer_surface = client == NULL
		? find_layer_surface(wm, atoi(argv[1])) : NULL;
	if (client == NULL && layer_surface == NULL) {
		control_reply_err(control, argv[0], "no client %s", argv[1]);
		return;
	}
	pid_t pid = client != NULL ? client->pid : layer_surface->pid;

	int signo;
	if (strcmp(argv[2], "USR1") == 0) {
		signo = SIGUSR1;
	} else if (strcmp(argv[2], "USR2") == 0) {
		signo = SIGUSR2;
	} else if (strcmp(argv[2], "HUP") == 0) {
		signo = SIGHUP;
	} else if (strcmp(argv[2], "TERM") == 0) {
		signo = SIGTERM;
	} else {
		signo = atoi(argv[2]);
	}
	if (signo <= 0) {
		control_reply_err(control, argv[0], "unknown signal: %s", argv[2]);
		return;
	}
	if (pid <= 0) {
		control_reply_err(control, argv[0], "client %s has no pid", argv[1]);
		return;
	}
	if (wait_commit) {
		// Armed before the signal, and answered by handle_client_commit()
		if (!commit_wait_arm(control, wm, client != NULL ? client->id
				: layer_surface->id, argv[0])) {
			return;
		}
	}
	if (kill(pid, signo) != 0) {
		wm->commit_wait = 0;
		control_reply_err(control, argv[0], "%d: %s", pid, strerror(errno));
		return;
	}
	if (!wait_commit) {
		control_reply_ok(control, argv[0]);
	}
}

/* Puts a window at a position, decorations included: they are children of the
 * client's group, so they follow without a second command. */
void cmd_move(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 4) {
		control_reply_err(control, argv[0], "usage: move <id> <x> <y>");
		return;
	}
	struct client *client = find_client(wm, atoi(argv[1]));
	if (client == NULL) {
		control_reply_err(control, argv[0], "no client %s", argv[1]);
		return;
	}

	// The same call a drag makes: the window's box, and the menus with it
	client_set_position(client, atoi(argv[2]), atoi(argv[3]));
	// A move is a box `state` reports, and nothing else writes it out: the
	// file a live tool reads would keep the box the window had before the
	// command until the next arrange happened to write one
	runtime_state_changed(wm);
	control_reply_ok(control, argv[0]);
}

/* Rounding towards the nearest pixel, symmetric for negative offsets: at scale
 * 1 (from == to) it is the identity, which is what makes a card at the window's
 * own rect exact rather than nearly exact. */
int scale_round(int value, int from, int to) {
	if (from <= 0) {
		return value;
	}
	int64_t scaled = (int64_t)value * to;
	if (scaled >= 0) {
		return (int)((scaled + from / 2) / from);
	}
	return (int)-((-scaled + from / 2) / from);
}

/* `card <id> <x> <y> <w> <h>`: the window's content at that rect, with the
 * window itself hidden — the overview's primitive. At `w`x`h` equal to the
 * window's own size the card is the window picture for picture, and it stays
 * live: every commit of the window rebuilds it at the same rect. This is what
 * makes a zoom of cards a zoom of live content. */
void cmd_card(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 6) {
		control_reply_err(control, argv[0],
			"usage: card <id> <x> <y> <w> <h>");
		return;
	}
	struct client *client = find_client(wm, atoi(argv[1]));
	if (client == NULL) {
		control_reply_err(control, argv[0], "no client %s", argv[1]);
		return;
	}
	int width = atoi(argv[4]);
	int height = atoi(argv[5]);
	if (width <= 0 || height <= 0) {
		control_reply_err(control, argv[0],
			"usage: card <id> <x> <y> <w> <h>");
		return;
	}

	// The window's own extent is what the card's rect scales from: `--size` on
	// the client, not the buffer, which a scaled surface makes larger
	struct wlr_surface *surface = client_surface(client);
	int window_width = surface->current.width;
	int window_height = surface->current.height;
	if (window_width <= 0 || window_height <= 0) {
		control_reply_err(control, argv[0],
			"client %s has no size to make a card of", argv[1]);
		return;
	}

	card_clear(wm);
	wm->card_client = client->id;
	wm->card_x = atoi(argv[2]);
	wm->card_y = atoi(argv[3]);
	wm->card_width = width;
	wm->card_height = height;

	// The window is the card now; hiding the group hides its effects with it
	wlr_scene_node_set_enabled(&client->group->node, false);
	client_arrange_abandon(client);
	if (!card_build(wm, client)) {
		// Nothing was drawn yet, so there is no card to make
		card_clear(wm);
		control_reply_err(control, argv[0],
			"client %s has no buffer to make a card of", argv[1]);
		return;
	}
	control_reply_ok(control, argv[0]);
}

/* `card_clear`: the card goes and the window comes back as it was */
void cmd_card_clear(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 1) {
		control_reply_err(control, argv[0], "usage: card_clear");
		return;
	}
	card_clear(wm);
	control_reply_ok(control, argv[0]);
}

/* `card_outputs`: where the card's first buffer stands, as the scene reports it
 * -- how many outputs it is on, how many times that changed, and the names now.
 * This is what a client sees as enter/leave, so it is how a clip taking the card
 * off an output is checked. */
void cmd_card_outputs(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;
	struct card_track *track = &wm->card_track;

	if (argc != 1) {
		control_reply_err(control, argv[0], "usage: card_outputs");
		return;
	}
	if (track->buffer == NULL) {
		control_reply_err(control, argv[0], "no card buffer to report");
		return;
	}

	control_reply(control, "card outputs=%d updates=%d names=%s\n",
		track->outputs, track->updates, track->names);
	control_reply_ok(control, argv[0]);
}

/* `card_clip <x> <y> <w> <h>` / `card_clip off`: the card, cut to that rect in
 * its own coordinates. The card's root is a tree, so the clip goes on the tree's
 * node and the whole card follows it — the snapshot cut to an output, without a
 * node per part. The compositor keeps it, because a window commit rebuilds the
 * card and the clip has to be back on the new tree. */
void cmd_card_clip(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (wm->card == NULL) {
		control_reply_err(control, argv[0], "no card");
		return;
	}

	if (argc == 2 && strcmp(argv[1], "off") == 0) {
		wm->card_clip_set = false;
		wlr_scene_node_set_clip_region(&wm->card->node, NULL);
		control_reply_ok(control, argv[0]);
		return;
	}

	if (argc != 5 || atoi(argv[3]) <= 0 || atoi(argv[4]) <= 0) {
		control_reply_err(control, argv[0],
			"usage: card_clip <x> <y> <w> <h>|off");
		return;
	}

	struct wlr_box clip = {
		.x = atoi(argv[1]),
		.y = atoi(argv[2]),
		.width = atoi(argv[3]),
		.height = atoi(argv[4]),
	};
	wm->card_clip = clip;
	wm->card_clip_set = true;

	pixman_region32_t region;
	pixman_region32_init_rect(&region, clip.x, clip.y, clip.width,
		clip.height);
	wlr_scene_node_set_clip_region(&wm->card->node, &region);
	pixman_region32_fini(&region);
	control_reply_ok(control, argv[0]);
}

/* Answers when the client has actually mapped, not when it exists: spawn_client
 * returns on the toplevel, and a window only has pixels after its first buffer.
 * A scenario that captures straight after spawn_client would otherwise capture
 * an empty output and pass for the wrong reason. */
void cmd_wait_mapped(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: wait_mapped <id>");
		return;
	}
	int id = atoi(argv[1]);
	struct client *client = find_client(wm, id);
	// A layer surface is not a client, but a scenario waits for it the same way
	struct layer_surface *layer_surface = client == NULL
		? find_layer_surface(wm, id) : NULL;
	if (client == NULL && layer_surface == NULL) {
		control_reply_err(control, argv[0], "no client %s", argv[1]);
		return;
	}
	if ((client != NULL && client->mapped)
			|| (layer_surface != NULL && layer_surface->mapped)) {
		control_reply_ok(control, argv[0]);
		return;
	}
	if (wm->map_wait != 0) {
		control_reply_err(control, argv[0], "another window is already waited for");
		return;
	}

	wm->map_wait = id;
	// Answered at the map, by handle_client_map()
}/* Answers at the client's next surface commit. `signal_client` returns when the
 * signal has been sent, not when the client has redrawn itself — and neither does
 * a key the channel sent (`key_send`) — so a scenario that wants to look at the
 * damage of the new buffer waits for this first. A layer surface answers too: it
 * is an id the channel knows, and its repaint is what a click or a key produces. */
void cmd_wait_committed(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: wait_committed <id>");
		return;
	}
	// Answered at the commit, by handle_client_commit() or the layer's
	commit_wait_arm(control, wm, atoi(argv[1]), argv[0]);
}

/* The two buttons that mean something to a scenario, by name: the numbers are
 * the kernel's (272, 273) and nobody remembers those */
uint32_t parse_button(const char *name) {
	if (strcmp(name, "left") == 0) {
		return BTN_LEFT;
	}
	if (strcmp(name, "right") == 0) {
		return BTN_RIGHT;
	}
	return (uint32_t)atoi(name);
}

void cmd_pointer_press(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc < 4 || argc > 8) {
		control_reply_err(control, argv[0],
			"usage: %s <x> <y> <left|right|button> [super|alt|ctrl|shift...]"
			" [commit]", argv[0]);
		return;
	}
	int lx = atoi(argv[1]), ly = atoi(argv[2]);
	uint32_t button = parse_button(argv[3]);
	// The words are the keys they name, and which of them is the WM's modifier
	// is the config's `mod`: `super` is Super, which is also the default `mod`,
	// but a file that moved it to `alt` wants `alt` held for `mod`'s drag and
	// `super` for the other one. `commit` answers at the frame the click
	// produced, armed before the click: see commit_wait_arm()
	bool commit = false;
	uint32_t mods = 0;
	for (int i = 4; i < argc; i++) {
		if (strcmp(argv[i], "super") == 0) {
			mods |= WLR_MODIFIER_LOGO;
		} else if (strcmp(argv[i], "alt") == 0) {
			mods |= WLR_MODIFIER_ALT;
		} else if (strcmp(argv[i], "ctrl") == 0) {
			mods |= WLR_MODIFIER_CTRL;
		} else if (strcmp(argv[i], "shift") == 0) {
			mods |= WLR_MODIFIER_SHIFT;
		} else if (strcmp(argv[i], "commit") == 0) {
			commit = true;
		} else {
			control_reply_err(control, argv[0], "unknown argument: %s",
				argv[i]);
			return;
		}
	}

	if (wm->cursor != NULL) {
		wlr_cursor_warp(wm->cursor, NULL, lx, ly);
	}
	process_cursor_motion_at(wm, lx, ly, 0);

	// The surface the click is for: the layer over the window, as `pointer` says
	if (commit) {
		int id = wm->pointer_layer != 0 ? wm->pointer_layer
			: wm->pointer_client;
		if (id == 0) {
			control_reply_err(control, argv[0],
				"nothing is under the pointer to commit");
			return;
		}
		if (!commit_wait_arm(control, wm, id, argv[0])) {
			return;
		}
	}

	bool held = wm->mod_held;
	uint32_t held_mods = wm->held_mods;
	wm->mod_held = wm->mod_key != 0 && (mods & wm->mod_key) == wm->mod_key;
	wm->held_mods = mods;
	pointer_button(wm, 0, button, WL_POINTER_BUTTON_STATE_PRESSED);
	wm->mod_held = held;
	wm->held_mods = held_mods;
	if (!commit) {
		control_reply_ok(control, argv[0]);
	}
}

void cmd_pointer_motion(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 3) {
		control_reply_err(control, argv[0], "usage: %s <x> <y>", argv[0]);
		return;
	}
	int lx = atoi(argv[1]), ly = atoi(argv[2]);
	if (wm->cursor != NULL) {
		wlr_cursor_warp(wm->cursor, NULL, lx, ly);
	}
	process_cursor_motion_at(wm, lx, ly, 0);
	control_reply_ok(control, argv[0]);
}

void cmd_pointer_release(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0],
			"usage: %s <left|right|button>", argv[0]);
		return;
	}
	pointer_button(wm, 0, parse_button(argv[1]),
		WL_POINTER_BUTTON_STATE_RELEASED);
	control_reply_ok(control, argv[0]);
}

/*
 * scroll <vertical|horizontal> <delta> [<discrete>]
 *
 * A wheel turn at the point the pointer is on: the same `seat_scroll()` a real
 * pointer event goes through, so the file's `scroll_speed` and the focus it can
 * give are testable without a device. The delta is the distance a client is told
 * — the protocol's unit, `15` for one notch — and the discrete count is in the
 * protocol's other unit, 120 per notch, which is the one `wlr_pointer_axis_event`
 * carries and libinput scales by `WLR_POINTER_AXIS_DISCRETE_STEP`. The count
 * defaults to the notches the delta would be.
 */
void cmd_scroll(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 3 && argc != 4) {
		control_reply_err(control, argv[0],
			"usage: %s <vertical|horizontal> <delta> [<discrete>]", argv[0]);
		return;
	}
	enum wl_pointer_axis orientation;
	if (strcmp(argv[1], "vertical") == 0) {
		orientation = WL_POINTER_AXIS_VERTICAL_SCROLL;
	} else if (strcmp(argv[1], "horizontal") == 0) {
		orientation = WL_POINTER_AXIS_HORIZONTAL_SCROLL;
	} else {
		control_reply_err(control, argv[0], "%s is not an axis", argv[1]);
		return;
	}
	double delta = atof(argv[2]);
	// The notches: one per 15 px, counted in the 120s the protocol counts them
	// in — a click that is not 120 is a fraction of one, and a seat that sends
	// one where a click is 120 sends nothing at all to a client that reads clicks
	int32_t discrete = argc == 4 ? (int32_t)atoi(argv[3])
		: (int32_t)(delta / 15 * WLR_POINTER_AXIS_DISCRETE_STEP);
	seat_scroll(wm, 0, orientation, delta, discrete,
		WL_POINTER_AXIS_SOURCE_WHEEL, WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL);
	control_reply_ok(control, argv[0]);
}

/*
 * wait_popups <count>
 *
 * Answers when exactly that many popups are alive: a scenario that opens or
 * closes a menu waits for the count, not for a sleep, because the client's
 * change reaches the compositor asynchronously.
 */
void cmd_wait_popups(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s <count>", argv[0]);
		return;
	}
	int count = atoi(argv[1]);
	if (count < 0) {
		control_reply_err(control, argv[0], "a popup count cannot be negative");
		return;
	}
	if (wm->popup_wait >= 0) {
		control_reply_err(control, argv[0],
			"another popup count is already waited for");
		return;
	}

	wm->popup_wait = count;
	// Answered now if the count already matches, otherwise when a popup goes or
	// arrives (check_popup_wait())
	check_popup_wait(wm);
}

/* The window's corners separately: `corner_radii <tl> <tr> <br> <bl>`. With all
 * four equal (every real window) `set_effects radius` is enough; a scenario that
 * rotates the output needs them different, since a shape with four equal corners
 * looks the same whichever way a corner is mapped. */
void cmd_corner_radii(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 5) {
		control_reply_err(control, argv[0], "usage: %s <tl> <tr> <br> <bl>",
			argv[0]);
		return;
	}
	for (int i = 1; i < 5; i++) {
		if (atoi(argv[i]) < 0) {
			control_reply_err(control, argv[0], "a radius cannot be negative");
			return;
		}
	}

	wm->corner_radii = corner_radii_new(atoi(argv[1]), atoi(argv[2]),
		atoi(argv[3]), atoi(argv[4]));
	effects_refresh(wm);

	control_reply_ok(control, argv[0]);
}

/*
 * theater [<0|1>]
 *
 * The theater mode, on or off, or toggled when the argument is left out: the
 * windows without the focus are drawn at `theater_focus` over black — quieter,
 * and nothing behind them shows — and the move to it is a ramp as long as
 * `animations`. The keyboard focus is not moved: a quiet window is still the one
 * being typed into. Turning it on turns `transparency` off, because there is one
 * mode and not two.
 */
void cmd_theater(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc > 2) {
		control_reply_err(control, argv[0], "usage: %s [<0|1>]", argv[0]);
		return;
	}
	bool on = wm->opacity_mode != OPACITY_MODE_THEATER;
	if (argc == 2) {
		if (strcmp(argv[1], "0") == 0) {
			on = false;
		} else if (strcmp(argv[1], "1") == 0) {
			on = true;
		} else {
			control_reply_err(control, argv[0], "the theater mode is 0 or 1");
			return;
		}
	}
	opacity_mode_set(wm, on ? OPACITY_MODE_THEATER : OPACITY_MODE_NONE);

	control_reply_ok(control, argv[0]);
}

/*
 * transparency [<0|1>]
 *
 * The other way of drawing the windows without the focus, and the same shape: at
 * `opacity_unfocused` they are blended with what is under the scene — the
 * wallpaper — so the desktop shows through the ones not in use. It is not the
 * theater with another number: there the window is over black and nothing behind
 * it shows. One mode at a time, so this turns `theater` off.
 */
void cmd_transparency(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc > 2) {
		control_reply_err(control, argv[0], "usage: %s [<0|1>]", argv[0]);
		return;
	}
	bool on = wm->opacity_mode != OPACITY_MODE_TRANSPARENCY;
	if (argc == 2) {
		if (strcmp(argv[1], "0") == 0) {
			on = false;
		} else if (strcmp(argv[1], "1") == 0) {
			on = true;
		} else {
			control_reply_err(control, argv[0],
				"the transparency mode is 0 or 1");
			return;
		}
	}
	opacity_mode_set(wm,
		on ? OPACITY_MODE_TRANSPARENCY : OPACITY_MODE_NONE);

	control_reply_ok(control, argv[0]);
}

/* Rotates every output. The scene is not touched: the renderer maps scene
 * coordinates into the rotated buffer, and with them the corner radii. */
bool transform_from_name(const char *name, enum wl_output_transform *out) {
	static const struct {
		const char *name;
		enum wl_output_transform transform;
	} names[] = {
		{"normal", WL_OUTPUT_TRANSFORM_NORMAL},
		{"90", WL_OUTPUT_TRANSFORM_90},
		{"180", WL_OUTPUT_TRANSFORM_180},
		{"270", WL_OUTPUT_TRANSFORM_270},
		{"flipped", WL_OUTPUT_TRANSFORM_FLIPPED},
		{"flipped-90", WL_OUTPUT_TRANSFORM_FLIPPED_90},
		{"flipped-180", WL_OUTPUT_TRANSFORM_FLIPPED_180},
		{"flipped-270", WL_OUTPUT_TRANSFORM_FLIPPED_270},
	};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (strcmp(names[i].name, name) == 0) {
			*out = names[i].transform;
			return true;
		}
	}
	return false;
}

void cmd_output_transform(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;
	enum wl_output_transform transform;

	if (argc != 2) {
		control_reply_err(control, argv[0],
			"usage: output_transform <normal|90|180|270|flipped[-90|-180|-270]>");
		return;
	}
	if (!transform_from_name(argv[1], &transform)) {
		control_reply_err(control, argv[0], "no transform %s", argv[1]);
		return;
	}

	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		wlr_output_state_set_transform(&state, transform);
		if (!wlr_output_commit_state(output->wlr_output, &state)) {
			wlr_output_state_finish(&state);
			control_reply_err(control, argv[0], "%s: the transform was rejected",
				output->wlr_output->name);
			return;
		}
		wlr_output_state_finish(&state);

		// The next frame is drawn from scratch: the transform changes every
		// coordinate in the buffer, so nothing of the last one survives
		pixman_region32_t whole;
		pixman_region32_init_rect(&whole, 0, 0, output->wlr_output->width,
			output->wlr_output->height);
		wlr_scene_output_damage(output->scene_output, &whole);
		pixman_region32_fini(&whole);
	}

	control_reply_ok(control, argv[0]);
}

/* The device pixels one logical unit of the output is worth. Everything this
 * compositor is configured with — a window's size, a corner radius, a blur
 * region — is in logical coordinates, and the capture is made of device pixels,
 * so this is what a scenario sets to make the two differ. Fractional on purpose:
 * 1.5 is the scale a high-density screen asks for, and it is where a truncation
 * shows as a corner that is a pixel short. */
void cmd_output_scale(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: output_scale <scale>");
		return;
	}
	char *end = NULL;
	double scale = strtod(argv[1], &end);
	if (end == argv[1] || *end != '\0' || scale < 0.5 || scale > 4.0) {
		control_reply_err(control, argv[0], "%s is not a scale between 0.5 and 4",
			argv[1]);
		return;
	}

	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		wlr_output_state_set_scale(&state, scale);
		if (!wlr_output_commit_state(output->wlr_output, &state)) {
			wlr_output_state_finish(&state);
			control_reply_err(control, argv[0], "%s: the scale was rejected",
				output->wlr_output->name);
			return;
		}
		wlr_output_state_finish(&state);

		// Every logical coordinate lands on a different device pixel now
		pixman_region32_t whole;
		pixman_region32_init_rect(&whole, 0, 0, output->wlr_output->width,
			output->wlr_output->height);
		wlr_scene_output_damage(output->scene_output, &whole);
		pixman_region32_fini(&whole);
	}

	// The clients that asked get told, the way a real compositor tells them: the
	// preferred scale is the output's, and the client picks its buffer scale
	// from it (test-toplevel's --fractional-scale)
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		wlr_fractional_scale_v1_notify_scale(
			client->toplevel->base->surface, scale);
	}
	struct layer_surface *layer_surface;
	wl_list_for_each(layer_surface, &wm->layer_surfaces, link) {
		wlr_fractional_scale_v1_notify_scale(
			layer_surface->layer_surface->surface, scale);
	}

	// The cached backdrop is a texture of a size it no longer has
	mark_blur_caches_dirty(wm);

	control_reply_ok(control, argv[0]);
}

/* Parses a #RRGGBB or #RRGGBBAA (the # is optional) into 0xAARRGGBB, the way
 * the config file reads one: the alpha is the last two digits, and six digits
 * are opaque. */
bool parse_rgb(const char *text, uint32_t *out) {
	const char *digits = text[0] == '#' ? text + 1 : text;
	size_t len = strlen(digits);
	if (len != 6 && len != 8) {
		return false;
	}
	char *end = NULL;
	unsigned long value = strtoul(digits, &end, 16);
	if (end == NULL || *end != '\0') {
		return false;
	}
	*out = len == 6 ? (uint32_t)value | 0xff000000
		: (uint32_t)((value & 0xff) << 24 | value >> 8);
	return true;
}

/*
 * set_wallpaper solid <RRGGBB>
 * set_wallpaper checker <cell> <RRGGBB> <RRGGBB>
 * set_wallpaper gradient <degrees> <RRGGBB> <RRGGBB>
 *
 * Replaces the backdrop of every output. A blur of a uniform colour is a uniform
 * colour: a scenario that wants to see whether the blur sampled what is behind a
 * window needs a pattern, and the 16 px checker is dwl's test wallpaper.
 *
 * The old node is destroyed instead of being redrawn into: the scene then
 * damages what it covered, and the blur sees the change as it sees any other
 * backdrop change — a cached blur that does not refresh here is the finding, not
 * something to paper over by invalidating the cache from the command.
 */
void cmd_set_wallpaper(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;
	struct background next = {0};

	if (argc == 3 && strcmp(argv[1], "solid") == 0) {
		uint32_t color;
		if (!parse_rgb(argv[2], &color)) {
			control_reply_err(control, argv[0], "%s is not #RRGGBB", argv[2]);
			return;
		}
		background_solid(&next, color);
	} else if (argc == 5 && strcmp(argv[1], "checker") == 0) {
		int cell = atoi(argv[2]);
		uint32_t a, b;
		if (cell <= 0) {
			control_reply_err(control, argv[0], "the cell must be positive");
			return;
		}
		if (!parse_rgb(argv[3], &a) || !parse_rgb(argv[4], &b)) {
			control_reply_err(control, argv[0], "the colours must be #RRGGBB");
			return;
		}
		background_checker(&next, cell, a, b);
	} else if (argc == 5 && strcmp(argv[1], "gradient") == 0) {
		// The angle is CSS's: clockwise, 0 pointing up, so 90 runs left to right
		char *end = NULL;
		double angle = strtod(argv[2], &end);
		uint32_t from, to;
		if (end == argv[2] || *end != '\0' || angle < 0.0 || angle > 360.0) {
			control_reply_err(control, argv[0],
				"the angle is 0..360 degrees");
			return;
		}
		if (!parse_rgb(argv[3], &from) || !parse_rgb(argv[4], &to)) {
			control_reply_err(control, argv[0], "the colours must be #RRGGBB");
			return;
		}
		background_gradient(&next, (float)angle, from, to);
	} else {
		control_reply_err(control, argv[0],
			"usage: %s solid <RRGGBB> | %s checker <cell> <RRGGBB> <RRGGBB> "
			"| %s gradient <degrees> <RRGGBB> <RRGGBB>",
			argv[0], argv[0], argv[0]);
		return;
	}

	background_apply(wm, &next);

	control_reply_ok(control, argv[0]);
}

/*
 * kill_wallpaper
 *
 * Removes the backdrop without replacing it, which is what a scenario needs to
 * test a blur cache: the screen goes black, and a cache that kept the old
 * wallpaper is a picture of a screen that no longer exists. dwl has the same
 * command for the same reason — its wallpaper is a layer-shell client that can
 * die, and a cached blur kept its colours.
 */
void cmd_kill_wallpaper(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 1) {
		control_reply_err(control, argv[0], "usage: %s", argv[0]);
		return;
	}

	wm->background_set = false;
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->background != NULL) {
			wlr_scene_node_destroy(output->background);
			output->background = NULL;
		}
	}
	// No nodes reference the pixels any more, so the image goes with them
	background_fini(&wm->background);
	mark_blur_caches_dirty(wm);
	// `settings` says what is drawn: no backdrop is the black the output clears
	// to, which is what the dump puts there
	runtime_changed(wm);

	control_reply_ok(control, argv[0]);
}

/*
 * perf_start
 * perf_frame <x> <y> <width> <height>
 * perf_stop <path>
 *
 * What one frame costs, measured rather than guessed. `perf_frame` damages the
 * given rectangle, schedules a frame and answers at its commit; the render time
 * of that frame is the one the renderer reports, GPU included, and it is read on
 * the frame after it. `perf_start` begins recording, `perf_stop` writes the
 * samples (nanoseconds, one per line) and answers with how many there are.
 *
 * The same three commands as dwl's control channel, because a number is only
 * comparable with another when the thing being timed is the same: a scenario
 * here and a scenario there measure the renderer, not their own harness.
 */
void cmd_perf_start(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 1) {
		control_reply_err(control, argv[0], "usage: %s", argv[0]);
		return;
	}

	// The timers of the previous workload may still be in flight: wait for them
	// and throw their readings away, so the first sample is the first frame of
	// this workload
	wm->perf_sampling = false;
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		for (int i = 0; i < PERF_TIMERS; i++) {
			perf_timer_release(wm, &output->perf_timers[i]);
		}
		output->perf_next = 0;
	}

	wm->perf_sample_count = 0;
	wm->perf_sampling = true;

	control_reply_ok(control, argv[0]);
}

void cmd_perf_frame(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 5) {
		control_reply_err(control, argv[0],
			"usage: %s <x> <y> <width> <height>", argv[0]);
		return;
	}
	if (wm->perf_pending) {
		control_reply_err(control, argv[0], "a frame is already pending");
		return;
	}
	struct output *output = first_output(wm);
	if (output == NULL) {
		control_reply_err(control, argv[0], "no output is drawing");
		return;
	}

	int x = atoi(argv[1]);
	int y = atoi(argv[2]);
	int width = atoi(argv[3]);
	int height = atoi(argv[4]);
	if (width <= 0 || height <= 0) {
		control_reply_err(control, argv[0], "the rectangle has to have an area");
		return;
	}

	pixman_region32_t damage;
	pixman_region32_init_rect(&damage, x, y, width, height);
	wlr_scene_output_damage(output->scene_output, &damage);
	pixman_region32_fini(&damage);

	wm->perf_output = output->wlr_output;
	wm->perf_pending = true;
	// Answered at the commit of the frame, by handle_output_commit()
	wlr_output_schedule_frame(output->wlr_output);
}

void cmd_perf_stop(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s <path>", argv[0]);
		return;
	}

	// The last few frames are still on the GPU: their readings are the last
	// samples of the workload, so they are waited for here rather than lost
	wm->perf_sampling = false;
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		for (int i = 0; i < PERF_TIMERS; i++) {
			perf_timer_release(wm, &output->perf_timers[i]);
		}
	}

	FILE *file = fopen(argv[1], "w");
	if (file == NULL) {
		control_reply_err(control, argv[0], "%s: %s", argv[1], strerror(errno));
		return;
	}
	for (int i = 0; i < wm->perf_sample_count; i++) {
		fprintf(file, "%" PRId64 "\n", wm->perf_samples[i]);
	}
	fclose(file);

	control_reply(control, "%s: %d samples\n", argv[0], wm->perf_sample_count);
	control_reply_ok(control, argv[0]);
}

/*
 * blur_cache <0|1>
 *
 * Makes every window's blur sample the cached blurred backdrop instead of
 * re-blurring the scene behind it every frame: the compositor keeps one
 * `wlr_scene_optimized_blur` per output, above the wallpaper and below every
 * window, exactly as dwl keeps a `blur_layer` per monitor and gives a tiled
 * window's blur the bottom layer only. With 0 the node is destroyed, so a
 * scenario that turns the cache off gets the path the other scenarios use.
 *
 * `should_only_blur_bottom_layer` is what asks the renderer for the cached
 * image; the cache is a picture of what is below it, so `set_wallpaper` and
 * `kill_wallpaper` mark it dirty.
 */
void cmd_blur_cache(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc == 1) {
		// The state, for a scenario that has a config file and no pixels to
		// read it from: the cache changes what a blur samples, not what the
		// screen shows
		control_reply(control, "blur_cache %d\n", wm->blur_cache ? 1 : 0);
		control_reply_ok(control, argv[0]);
		return;
	}
	if (argc != 2 || (strcmp(argv[1], "0") != 0 && strcmp(argv[1], "1") != 0)) {
		control_reply_err(control, argv[0], "usage: %s [<0|1>]", argv[0]);
		return;
	}
	if (!blur_cache_set(wm, strcmp(argv[1], "1") == 0)) {
		control_reply_err(control, argv[0], "no cached backdrop");
		return;
	}

	control_reply_ok(control, argv[0]);
}

/*
 * border <px>
 *
 * How wide the opaque ring around a window is, in pixels; 0 draws none. The
 * ring is redrawn from scratch for every window, so a scenario can change it
 * at any time. It exists because the ring is the simplest node an opaque node
 * above a blur cache can put in the way: the wider it is, the more of the
 * backdrop the cache's fill cannot find in the buffer.
 */
void cmd_border(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s <px>", argv[0]);
		return;
	}
	int width = atoi(argv[1]);
	if (width < 0) {
		control_reply_err(control, argv[0], "a border cannot be negative");
		return;
	}

	wm->border_width = width;
	effects_refresh(wm);

	control_reply_ok(control, argv[0]);
}

/*
 * blur_rect <x> <y> <w> <h>
 * blur_rect off
 *
 * A blur node with nothing drawn over it. Every other blur here belongs to a
 * window, a popup or a layer surface, and the surface is then composited over
 * it — and that composition is where the two renderers legitimately disagree
 * (docs/design-decisions/renderer-divergences.md, row 4), so a comparison of
 * the blur itself needs a node nothing covers. The blur parameters come from
 * `set_effects`, as they do for every other node.
 */
void cmd_blur_rect(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (wm->blur_rect != NULL) {
		wlr_scene_node_destroy(&wm->blur_rect->node);
		wm->blur_rect = NULL;
	}
	if (argc == 2 && strcmp(argv[1], "off") == 0) {
		control_reply_ok(control, argv[0]);
		return;
	}
	if (argc != 5) {
		control_reply_err(control, argv[0],
			"usage: %s <x> <y> <w> <h> | off", argv[0]);
		return;
	}

	int width = atoi(argv[3]), height = atoi(argv[4]);
	if (width <= 0 || height <= 0) {
		control_reply_err(control, argv[0], "%s: an empty rect", argv[0]);
		return;
	}
	// Created last, so it lands above the wallpaper and above the windows that
	// exist: it is the topmost thing in the scene on purpose
	wm->blur_rect = wlr_scene_blur_create(&wm->scene->tree, width, height);
	if (wm->blur_rect == NULL) {
		control_reply_err(control, argv[0], "%s: no blur node", argv[0]);
		return;
	}
	wlr_scene_node_set_position(&wm->blur_rect->node, atoi(argv[1]),
		atoi(argv[2]));
	wlr_scene_blur_set_should_only_blur_bottom_layer(wm->blur_rect,
		wm->blur_cache);

	control_reply_ok(control, argv[0]);
}

/*
 * scene_dump [client]
 *
 * The scene tree as the renderer sees it, one node a line: what is drawn where,
 * whether it is enabled, and for a buffer what it holds. A blind frame is a
 * question of which node is not there, and the pixels cannot say which.
 */
static void scene_dump_node(struct control *control, struct wlr_scene_node *node,
		int depth) {
	int x = 0, y = 0;
	wlr_scene_node_coords(node, &x, &y);
	char pad[32];
	int n = depth * 2;
	if (n > (int)sizeof(pad) - 1) {
		n = (int)sizeof(pad) - 1;
	}
	for (int i = 0; i < n; i++) {
		pad[i] = ' ';
	}
	pad[n] = '\0';

	switch (node->type) {
	case WLR_SCENE_NODE_TREE:
		control_reply(control, "%s%s tree at %d,%d%s\n", pad,
			node->enabled ? "" : "off", x, y, "");
		break;
	case WLR_SCENE_NODE_RECT: {
		struct wlr_scene_rect *rect = wlr_scene_rect_from_node(node);
		control_reply(control, "%s%s rect at %d,%d %dx%d %.2f,%.2f,%.2f,%.2f\n",
			pad, node->enabled ? "" : "off", x, y, rect->width,
			rect->height, rect->color[0], rect->color[1], rect->color[2],
			rect->color[3]);
		break;
	}
	case WLR_SCENE_NODE_BUFFER: {
		struct wlr_scene_buffer *buffer = wlr_scene_buffer_from_node(node);
		control_reply(control,
			"%s%s buffer at %d,%d dst=%dx%d buf=%p %dx%d opacity=%.2f"
			" corners=%.0f,%.0f,%.0f,%.0f warp=%p\n",
			pad, node->enabled ? "" : "off", x, y, buffer->dst_width,
			buffer->dst_height, (void *)buffer->buffer,
			buffer->buffer != NULL ? buffer->buffer->width : 0,
			buffer->buffer != NULL ? buffer->buffer->height : 0,
			(double)buffer->opacity, (double)buffer->corners.top_left,
			(double)buffer->corners.top_right,
			(double)buffer->corners.bottom_right,
			(double)buffer->corners.bottom_left, (void *)buffer->warp);
		break;
	}
	case WLR_SCENE_NODE_BLUR: {
		struct wlr_scene_blur *blur = wlr_scene_blur_from_node(node);
		control_reply(control, "%s%s blur at %d,%d %dx%d alpha=%.2f\n", pad,
			node->enabled ? "" : "off", x, y, blur->width, blur->height,
			(double)blur->alpha);
		break;
	}
	case WLR_SCENE_NODE_SHADOW: {
		struct wlr_scene_shadow *shadow = wlr_scene_shadow_from_node(node);
		control_reply(control, "%s%s shadow at %d,%d %dx%d\n", pad,
			node->enabled ? "" : "off", x, y, shadow->width,
			shadow->height);
		break;
	}
	default:
		control_reply(control, "%s%s node %d at %d,%d\n", pad,
			node->enabled ? "" : "off", (int)node->type, x, y);
		break;
	}

	struct wlr_scene_tree *tree = NULL;
	if (node->type == WLR_SCENE_NODE_TREE) {
		tree = wlr_scene_tree_from_node(node);
	} else {
		tree = node->parent;
	}
	if (tree == NULL) {
		return;
	}
	// Children of a tree only, and only when this node is a tree
	if (node->type != WLR_SCENE_NODE_TREE) {
		return;
	}
	struct wlr_scene_node *child;
	wl_list_for_each(child, &tree->children, link) {
		scene_dump_node(control, child, depth + 1);
	}
}

void cmd_scene_dump(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;
	if (argc > 2) {
		control_reply_err(control, argv[0], "usage: %s [client]", argv[0]);
		return;
	}
	if (argc == 2) {
		int id = atoi(argv[1]);
		struct client *client;
		wl_list_for_each(client, &wm->clients, link) {
			if (client->id == id) {
				int x = 0, y = 0;
				struct wlr_box frame = client_frame_box(client);
				struct wlr_surface *surface = client_surface(client);
				wlr_scene_node_coords(&client->group->node, &x, &y);
				control_reply(control, "client %u at %d,%d\n",
					client->id, x, y);
				control_reply(control, " floating=%d reordering=%d"
					" minimized=%d state=%d anim=%d shown=%dx%d"
					" frame=%dx%d surface=%dx%d title=%d decorated=%d"
					" opacity=%.2f\n", client->floating ? 1 : 0,
					client->reordering ? 1 : 0, client->minimized ? 1 : 0,
					(int)client->state, client->anim.running ? 1 : 0,
					client->anim.shown.width, client->anim.shown.height,
					frame.width, frame.height,
					surface != NULL ? surface->current.width : 0,
					surface != NULL ? surface->current.height : 0,
					client_titlebar(client), client_decorated(client) ? 1 : 0,
					(double)(surface != NULL ? 1.0 : 0.0));
				scene_dump_node(control, &client->group->node, 0);
				control_reply_ok(control, argv[0]);
				return;
			}
		}
		control_reply_err(control, argv[0], "no client %s", argv[1]);
		return;
	}
	struct wlr_scene_node *child;
	wl_list_for_each(child, &wm->scene->tree.children, link) {
		scene_dump_node(control, child, 0);
	}
	control_reply_ok(control, argv[0]);
}

/*
 * frame_stats [output]
 *
 * What the renderer counted for this output: the effect draws it had to skip
 * and, the one a scenario asserts on, `fx_bytes` — the bytes of effect images
 * it still holds. The images go back after a run of frames in which no effect
 * asked for them (FX_RELEASE_AFTER_DISABLED_FRAMES), so a scenario that turns
 * every effect off and then renders that many frames sees this number reach 0:
 * that is the "no cost when the effects are off" half of the guarantee, the
 * pixels being the other half.
 */
/*
 * render_log [0|1|frames]
 *
 * A line on stderr for every node the renderer drops, and every window's
 * surface an update leaves with nothing visible: a window that is in the tree
 * but not in the frame is that line. `frames` above one logs every entry of
 * that many frames instead, then stops. The reply says what the log is now.
 */
void cmd_render_log(struct control *control, int argc, char **argv,
		void *data) {
	if (argc > 2) {
		control_reply_err(control, argv[0], "usage: %s [0|1|frames]",
			argv[0]);
		return;
	}

	int frames = argc == 1 ? 1 : atoi(argv[1]);
	wlr_scene_set_render_log(frames);
	control_reply(control, "render_log %d\n", frames);
}

void cmd_frame_stats(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc > 2) {
		control_reply_err(control, argv[0], "usage: %s [output]", argv[0]);
		return;
	}
	struct output *match = NULL;
	wl_list_for_each(match, &wm->outputs, link) {
		if (argc == 1 || strcmp(match->wlr_output->name, argv[1]) == 0) {
			break;
		}
		match = NULL;
	}
	if (match == NULL) {
		control_reply_err(control, argv[0], "no output %s",
			argc == 1 ? "" : argv[1]);
		return;
	}

	struct wlr_frame_stats *stats = wlr_output_frame_stats(match->wlr_output);
	if (stats == NULL) {
		control_reply_err(control, argv[0], "no statistics for %s",
			match->wlr_output->name);
		return;
	}

	// The effect nodes this compositor is holding. `fx_bytes` says whether the
	// renderer still keeps images for them, which is a different question: a
	// node left in the tree draws nothing and holds no image at 0 passes, but
	// it is an entry of the render list all the same, and the render list is
	// what scanout is decided from. `set_effects` has to leave none behind.
	int effect_nodes = 0;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		effect_nodes += (client->blur != NULL) + (client->shadow != NULL);
	}
	struct popup_watch *watch;
	wl_list_for_each(watch, &wm->popup_watches, link) {
		effect_nodes += watch->blur != NULL;
	}
	struct layer_surface *layer_surface;
	wl_list_for_each(layer_surface, &wm->layer_surfaces, link) {
		effect_nodes += layer_surface->blur != NULL;
	}
	effect_nodes += wm->blur_rect != NULL;

	control_reply(control, "fx_bytes %zu\neffect_nodes %d\nblur_zero_radius %"
		PRIu64 "\nblur_no_blend %" PRIu64 "\nshadow_no_node %" PRIu64
		"\ncorner_no_round %" PRIu64 "\n",
		stats->fx_bytes, effect_nodes, stats->blur_zero_radius,
		stats->blur_no_blend, stats->shadow_no_node, stats->corner_no_round);
	control_reply_ok(control, argv[0]);
}

/* Gives the focus to a client: its border turns blue, it goes to the top of the
 * stack, and every other border turns grey. 0 drops the focus entirely. */
void cmd_focus(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: focus <id>");
		return;
	}
	int id = atoi(argv[1]);
	if (id != 0 && find_client(wm, id) == NULL) {
		control_reply_err(control, argv[0], "no client %s", argv[1]);
		return;
	}

	wm_set_focus(wm, id);
	control_reply_ok(control, argv[0]);
}

/* focused: the window that has the focus, 0 for none. The other half of
 * `focus <id>`, and what a scenario asserts after something that was not a key
 * moved it — an activation, a window closing. */
void cmd_focused(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 1) {
		control_reply_err(control, argv[0], "usage: %s", argv[0]);
		return;
	}
	control_reply(control, "focused %d\n", wm->focused);
	control_reply_ok(control, argv[0]);
}

/* Another headless output, placed by the layout next to the ones there already.
 * Each one has its own scene output, its own damage and its own commit, so a
 * scenario can capture them apart from each other. */
void cmd_add_output(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 3) {
		control_reply_err(control, argv[0], "usage: add_output <width> <height>");
		return;
	}
	int width = atoi(argv[1]);
	int height = atoi(argv[2]);
	if (width <= 0 || height <= 0) {
		control_reply_err(control, argv[0], "the size must be positive");
		return;
	}

	// Only the headless backend can add an output while it is running, and that
	// is the only backend this compositor ever creates
	struct wlr_output *output = wlr_headless_add_output(wm->backend, width,
		height);
	if (output == NULL) {
		control_reply_err(control, argv[0], "the backend refused the output");
		return;
	}

	control_reply(control, "output %s\n", output->name);
	control_reply_ok(control, argv[0]);
}

/*
 * dump_framebuffer <output|-> <path>   (also reachable as `dump`)
 *
 * Renders one complete frame and writes it as PPM. `-` is the first output, so
 * a scenario that does not care about the name does not have to learn it.
 *
 * `dump_partial` is the same capture without the full damage: the frame keeps
 * what the compositor's own damage rendered since the last complete one.
 */
void cmd_dump_common(struct control *control, int argc, char **argv,
		struct wm *wm, bool natural) {
	if (argc != 3) {
		control_reply_err(control, argv[0], "usage: %s <output|-> <path>",
			argv[0]);
		return;
	}
	if (wm->dump_pending || wm->settle_pending) {
		control_reply_err(control, argv[0], "a frame is already pending");
		return;
	}
	if (wl_list_empty(&wm->outputs)) {
		control_reply_err(control, argv[0], "no output");
		return;
	}

	struct output *match = NULL;
	if (strcmp(argv[1], "-") == 0) {
		match = first_output(wm);
	} else {
		match = output_by_name(wm, argv[1]);
	}
	if (match == NULL) {
		control_reply_err(control, argv[0], "no output %s", argv[1]);
		return;
	}
	if (match->off) {
		// A switched-off output commits no frames, so a capture of it would wait
		// for a frame that is not coming
		control_reply_err(control, argv[0], "%s is switched off", argv[1]);
		return;
	}

	if (natural) {
		// A capture that does not redraw everything: one pixel in the corner
		// makes the commit happen, and the rest of the buffer keeps what the
		// frames since the last complete render produced — the result of the
		// *natural* damage. wlroots asks the backend to repaint the union over
		// the swapchain, so the pixels of the other buffers survive too. This is
		// the only way to look at what a partial render left on screen; `dump`
		// full-damages the output and can only ever show a complete frame.
		pixman_region32_t corner;
		pixman_region32_init_rect(&corner, 0, 0, 1, 1);
		wlr_scene_output_damage(match->scene_output, &corner);
		pixman_region32_fini(&corner);
	} else {
		// The whole output, so the capture is of a complete frame and not of the
		// damage the compositor happened to have
		pixman_region32_t whole;
		pixman_region32_init_rect(&whole, 0, 0, match->wlr_output->width,
			match->wlr_output->height);
		wlr_scene_output_damage(match->scene_output, &whole);
		pixman_region32_fini(&whole);
	}

	snprintf(wm->dump_path, sizeof(wm->dump_path), "%s", argv[2]);
	snprintf(wm->dump_command, sizeof(wm->dump_command), "%s", argv[0]);
	wm->dump_pending = true;
	wm->dump_output = match->wlr_output;
	wlr_output_schedule_frame(match->wlr_output);
	// Answered at the commit, with the pixels
}

void cmd_dump(struct control *control, int argc, char **argv, void *data) {
	cmd_dump_common(control, argc, argv, data, false);
}

/* Like `dump`, but the frame keeps the damage the compositor produced by
 * itself: a scenario compares it with the full render of the same state. */
void cmd_dump_partial(struct control *control, int argc, char **argv,
		void *data) {
	cmd_dump_common(control, argc, argv, data, true);
}

/*
 * peek <output|-> <path>
 *
 * Writes the buffer the output last committed, and nothing else: no frame is
 * built, nothing is damaged, nothing is scheduled. `dump` damages the whole
 * output before its capture, so a capture taken after one has erased the state
 * it was meant to measure; this one cannot, and it is the only way to look at
 * the pixels the panel would scan out right now.
 *
 * The buffer is a dmabuf the GPU may still be reading, so the pixels are read
 * through a texture, the same path `dump` uses.
 */
void cmd_peek(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 3) {
		control_reply_err(control, argv[0], "usage: %s <output|-> <path>",
			argv[0]);
		return;
	}
	if (wl_list_empty(&wm->outputs)) {
		control_reply_err(control, argv[0], "no output");
		return;
	}

	struct output *match = strcmp(argv[1], "-") == 0 ? first_output(wm)
		: output_by_name(wm, argv[1]);
	if (match == NULL) {
		control_reply_err(control, argv[0], "no output %s", argv[1]);
		return;
	}

	struct wlr_buffer *buffer =
		wlr_output_get_current_buffer(match->wlr_output);
	if (buffer == NULL) {
		control_reply_err(control, argv[0], "%s has committed no frame",
			argv[1]);
		return;
	}

	// The whole buffer: a peek is not cropped by a damage region, it is the
	// picture the panel has
	struct wlr_box box = { .width = buffer->width, .height = buffer->height };
	if (!write_capture(match->wlr_output->renderer, buffer, box, argv[2])) {
		control_reply_err(control, argv[0], "readback failed");
		return;
	}

	control_reply(control, "%d %d\n", buffer->width, buffer->height);
	control_reply_ok(control, argv[0]);
}

/*
 * set_effects [blur <passes> <radius>] [shadow <sigma>] [radius <pixels>]
 *
 * No arguments reports the current values. Every value is applied to the
 * windows that exist and kept for the ones that map later, and 0 removes the
 * node rather than drawing nothing — a scenario that turns an effect off has to
 * see the upstream path, not a cheaper one.
 */
void cmd_set_effects(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc == 1) {
		// The values go before the OK: a reply is read up to its OK or ERR line,
		// so the sentinel has to be last
		control_reply(control, "blur %d %d\nshadow %g\nradius %d\n",
			wm->blur_passes, wm->blur_radius, (double)wm->shadow_sigma,
			wm->corner_radii.top_left);
		control_reply_ok(control, argv[0]);
		return;
	}

	for (int i = 1; i < argc; ) {
		const char *key = argv[i];
		if (strcmp(key, "blur") == 0 && i + 2 < argc) {
			wm->blur_passes = atoi(argv[i + 1]);
			wm->blur_radius = atoi(argv[i + 2]);
			i += 3;
		} else if (strcmp(key, "shadow") == 0 && i + 1 < argc) {
			wm->shadow_sigma = (float)atof(argv[i + 1]);
			i += 2;
		} else if (strcmp(key, "radius") == 0 && i + 1 < argc) {
			wm->corner_radii = corner_radii_all(atoi(argv[i + 1]));
			i += 2;
		} else {
			control_reply_err(control, argv[0],
				"usage: set_effects [blur <passes> <radius>] [shadow <sigma>] "
				"[radius <pixels>]");
			return;
		}
	}

	effects_refresh(wm);

	control_reply_ok(control, argv[0]);
}

void cmd_animate(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc == 1) {
		struct client *client;
		wl_list_for_each(client, &wm->clients, link) {
			if (client->animation_running) {
				control_reply(control, "animation %d %d %s\n", client->id,
					client->animation_duration_ms,
					client->animation_closing ? "close" : "open");
			}
			// A window on its way to a new box needs frames the same way, and
			// a scenario that waits for the slide to end waits for this
			if (client->anim.running) {
				control_reply(control, "sliding %d %d\n", client->id,
					client->anim.duration_ms);
			}
		}
		// A window that closed is not a client any more: what is left of it is
		// the copy the fade runs on, and this is how a scenario waits for that
		// copy to appear and to be gone
		struct fading_window *fading;
		wl_list_for_each(fading, &wm->fading, link) {
			control_reply(control, "fading %d\n", fading->duration_ms);
		}
		if (wm->workspace_fade_running) {
			control_reply(control, "workspace_fade %d\n",
				wm->workspace_fade_duration_ms);
		}
		control_reply_ok(control, argv[0]);
		return;
	}
	if (argc != 3 && argc != 4) {
		control_reply_err(control, argv[0],
			"usage: %s <id> open [duration_ms]", argv[0]);
		return;
	}
	struct client *client = find_client(wm, atoi(argv[1]));
	if (client == NULL) {
		control_reply_err(control, argv[0], "no client %s", argv[1]);
		return;
	}
	const bool closing = strcmp(argv[2], "close") == 0;
	if (!closing && strcmp(argv[2], "open") != 0) {
		control_reply_err(control, argv[0], "unknown animation: %s", argv[2]);
		return;
	}
	if (!wm->animation_supported) {
		// No pass and no built-ins: a scenario says so rather than comparing
		// frames that were never going to differ
		control_reply_err(control, argv[0],
			"the renderer has no animation pass");
		return;
	}

	int duration_ms = argc == 4 ? atoi(argv[3]) : DEFAULT_ANIMATION_MS;
	if (duration_ms <= 0) {
		control_reply_err(control, argv[0],
			"the duration has to be at least 1 ms");
		return;
	}

	if (client->animation_running) {
		control_reply_err(control, argv[0], "client %d is already animating",
			client->id);
		return;
	}

	client_start_animation(wm, client, closing, duration_ms);
	control_reply_ok(control, argv[0]);
}

/*
 * animation_clock <ms|now>
 *
 * Pins the clock the animations read, or goes back to the monotonic one with
 * `now`. A pinned clock is what makes an animation testable: the same frame twice
 * has the same progress, instead of the capture depending on how long the last
 * command took. Pin it before `animate`, or the animation starts in the future
 * and waits at 0.
 */
void cmd_animation_clock(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s <ms|now>", argv[0]);
		return;
	}
	if (strcmp(argv[1], "now") == 0) {
		wm->animation_clock_pinned = false;
	} else {
		wm->animation_clock_pinned = true;
		wm->animation_clock_ms = atoll(argv[1]);
	}
	control_reply_ok(control, argv[0]);
}

/* What the compositor thinks its outputs are. A scenario needs the size, and a
 * smoke test needs to see that the scene has an output at all. */
void cmd_outputs(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;
	struct output *output;

	wl_list_for_each(output, &wm->outputs, link) {
		// The place is part of the answer: a second screen is somewhere beside
		// the first one, and two outputs drawn in the same box is the failure a
		// scenario has to be able to see
		struct wlr_box box;
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &box);
		control_reply(control, "output %s %dx%d at %d,%d %s\n",
			output->wlr_output->name, output->wlr_output->width,
			output->wlr_output->height, box.x, box.y,
			output->off || !output->wlr_output->enabled
				? "disabled" : "enabled");
	}
	control_reply_ok(control, argv[0]);
}

/* xwayland: the display X11 programs connect to, which is the value in this
 * compositor's own environment. Xwayland is started lazily, so the name is the
 * only thing that exists before the first X11 program; a scenario that wants to
 * drive one (`xwininfo`, `xclip`) needs the name to start it, and asking here is
 * what a person does with `echo $DISPLAY` — the variable is not in anybody else's
 * environment.
 *
 * A build without Xwayland answers with an error instead of a name: the caller is
 * about to try something that cannot work. */
/* notify <text...>
 *
 * The WM's own message, on screen for `notify_timeout` ms: the same thing a config
 * that does not parse says, asked for directly. The rest of the line is the
 * message, spaces and all — a message is a sentence.
 */
void cmd_notify(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc < 2) {
		control_reply_err(control, argv[0], "usage: %s <text...>", argv[0]);
		return;
	}
	char text[256] = "";
	size_t length = 0;
	for (int i = 1; i < argc; i++) {
		length += (size_t)snprintf(text + length, sizeof(text) - length,
			"%s%s", i > 1 ? " " : "", argv[i]);
		if (length >= sizeof(text)) {
			break;
		}
	}
	notify_show(wm, text, NOTIFY_NORMAL, NULL);
	control_reply_ok(control, argv[0]);
}

/* osd <name> <value> [text...]
 *
 * The WM's OSD: a value plate for `osd_timeout` ms, with a bar under the text
 * for `value` (0..OSD_VALUE_MAX, 150 for a PipeWire boost). `name` says what
 * the value is (`volume`); the message is the rest of the line, or
 * `<name> <value>%` when the line stops at the value. Not a notification: no
 * history entry, no bus, no sound. A second command replaces the plate and
 * restarts the clock.
 */
void cmd_osd(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc < 3) {
		control_reply_err(control, argv[0],
			"usage: %s <name> <value 0..%d> [text...]", argv[0],
			OSD_VALUE_MAX);
		return;
	}
	char *end = NULL;
	long value = strtol(argv[2], &end, 10);
	if (end == argv[2] || *end != '\0' || value < 0
			|| value > OSD_VALUE_MAX) {
		control_reply_err(control, argv[0], "value must be 0..%d",
			OSD_VALUE_MAX);
		return;
	}
	char text[256] = "";
	if (argc >= 4) {
		size_t length = 0;
		for (int i = 3; i < argc; i++) {
			length += (size_t)snprintf(text + length,
				sizeof(text) - length, "%s%s", i > 3 ? " " : "",
				argv[i]);
			if (length >= sizeof(text)) {
				break;
			}
		}
	} else {
		snprintf(text, sizeof(text), "%s %ld%%", argv[1], value);
	}
	notify_osd(wm, text, (int)value);
	control_reply_ok(control, argv[0]);
}

void cmd_xwayland(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (wm->xwayland == NULL) {
		control_reply_err(control, argv[0],
			"this build has no Xwayland");
		return;
	}
	const char *display = wm->xwayland->display_name;
	control_reply(control, "xwayland %s\n", display != NULL ? display : "-");
	control_reply_ok(control, argv[0]);
}

/*
 * output_dpms <name>
 *
 * Whether the connector itself is on, which `outputs` cannot say: its line is
 * about what the WM draws there, and an output that is "not drawn" can still be
 * scanning out the console. This reads what the output was last committed with;
 * on DRM it is the DPMS state of the panel.
 */
void cmd_output_dpms(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;
	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s <output>", argv[0]);
		return;
	}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (strcmp(output->wlr_output->name, argv[1]) != 0) {
			continue;
		}
		control_reply(control, "output %s %s\n", argv[1],
			output->wlr_output->enabled ? "on" : "off");
		control_reply_ok(control, argv[0]);
		return;
	}
	control_reply_err(control, argv[0], "no output named %s", argv[1]);
}

static struct output *output_by_name(struct wm *wm, const char *name) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (strcmp(output->wlr_output->name, name) == 0) {
			return output;
		}
	}
	return NULL;
}

/* Arms `wait_committed` for a client or a layer surface, and names the command
 * that asked for it in the reply the commit sends. The point is the order: a key
 * or a click arms the wait *before* it delivers the event, because the commit
 * the event produces can reach the compositor before the scenario's next command
 * does — the race the note on signal_client describes, and the one that made
 * `layer_input` time out under a loaded machine. */
static bool commit_wait_arm(struct control *control, struct wm *wm, int id,
		const char *cmd) {
	struct client *client = find_client(wm, id);
	struct layer_surface *layer_surface = client == NULL
		? find_layer_surface(wm, id) : NULL;

	if (client == NULL && layer_surface == NULL) {
		control_reply_err(control, cmd, "no client %d", id);
		return false;
	}
	if (wm->commit_wait != 0) {
		control_reply_err(control, cmd, "another commit is already waited for");
		return false;
	}
	wm->commit_wait = id;
	wm->commit_wait_count = client != NULL ? client->commit_count
		: layer_surface->commit_count;
	snprintf(wm->commit_wait_reply, sizeof(wm->commit_wait_reply), "%s", cmd);
	return true;
}

/*
 * shoot <window|screen> <path>
 *
 * The screenshot key, over the channel: the same request, written where the
 * scenario says instead of a timestamped name in `shot_dir`. The extension is
 * the format — `.png` is a picture and anything else is a PPM — and the pixels
 * are the next committed frame, cropped for a window, so what the file holds is
 * what the compositor drew. Answered at that commit.
 */
void cmd_shoot(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 3) {
		control_reply_err(control, argv[0], "usage: %s <window|screen> <path>",
			argv[0]);
		return;
	}
	enum shot_target target;
	if (!shot_target_from_name(argv[1], &target)) {
		control_reply_err(control, argv[0], "%s is not window or screen",
			argv[1]);
		return;
	}
	if (target == SHOT_WINDOW && find_client(wm, wm->focused) == NULL) {
		control_reply_err(control, argv[0], "no window has the focus");
		return;
	}
	if (!shot_request(wm, target, argv[2], argv[0])) {
		control_reply_err(control, argv[0], "no shot was taken");
		return;
	}
	// Answered at the commit, with the file written
}

/*
 * place <id>
 *
 * Where a window goes when nothing else decides: in a session that is the
 * output the pointer is over, and the fixture does not go through that path (a
 * scenario there puts its clients where it wants them). This asks the same
 * function, so the rule — the pointer's output, the cascade inside it — is what
 * a scenario reads.
 */
void cmd_place(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: place <id>");
		return;
	}
	struct client *client = find_client(wm, atoi(argv[1]));
	if (client == NULL) {
		control_reply_err(control, argv[0], "no client %s", argv[1]);
		return;
	}

	place_client(wm, client);
	arrange(wm);
	control_reply_ok(control, argv[0]);
}

/*
 * remove_output <name>
 *
 * Hotplug out: the output goes away the way an unplugged cable does, and the
 * windows it had come back to the ones that are left. The last output stays,
 * because a compositor with no screen has nothing to arrange in.
 */
void cmd_remove_output(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: remove_output <name>");
		return;
	}
	struct output *output = output_by_name(wm, argv[1]);
	if (output == NULL) {
		control_reply_err(control, argv[0], "no output %s", argv[1]);
		return;
	}
	if (wl_list_length(&wm->outputs) <= 1) {
		control_reply_err(control, argv[0],
			"%s is the last output: a compositor needs a screen", argv[1]);
		return;
	}

	// `output` is gone once this returns, so nothing of it is read afterwards
	wlr_output_destroy(output->wlr_output);
	control_reply_ok(control, argv[0]);
}

/*
 * output_mode <name> <width> <height>
 *
 * The mode a scenario sets. A real panel can come up at a fallback size and be
 * set to its own afterwards (or come back from sleep at another one), and the
 * layout has to follow the output rather than the box it was placed for.
 */
void cmd_output_mode(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 4) {
		control_reply_err(control, argv[0],
			"usage: output_mode <name> <width> <height>");
		return;
	}
	int width = atoi(argv[2]);
	int height = atoi(argv[3]);
	if (width <= 0 || height <= 0) {
		control_reply_err(control, argv[0], "the size must be positive");
		return;
	}
	struct output *output = output_by_name(wm, argv[1]);
	if (output == NULL) {
		control_reply_err(control, argv[0], "no output %s", argv[1]);
		return;
	}

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_custom_mode(&state, width, height, 60000);
	if (!wlr_output_commit_state(output->wlr_output, &state)) {
		wlr_output_state_finish(&state);
		control_reply_err(control, argv[0], "%s: the mode was rejected",
			argv[1]);
		return;
	}
	wlr_output_state_finish(&state);

	struct wlr_box box;
	wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &box);
	control_reply(control, "output %s %dx%d at %d,%d\n", argv[1],
		output->wlr_output->width, output->wlr_output->height, box.x, box.y);
	control_reply_ok(control, argv[0]);
}

/*
 * monitor <name> <on|off>
 *
 * The panel that is on the other side of the room, switched off: this is dwl's
 * `setmonoff()` and the same state a config line sets. Off means the output is
 * disabled — the DPMS commit, so on a real panel the backlight goes — out of the
 * layout, so the pointer cannot enter a part of the desktop that is not there,
 * and out of the scene, so the windows it had are arranged on the screens that
 * are left. It is not removed: `on` brings it back where it stood, without a
 * replug and without the mode being asked for again.
 */
void cmd_monitor(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 3) {
		control_reply_err(control, argv[0], "usage: monitor <name> <on|off>");
		return;
	}
	bool on = strcmp(argv[2], "on") == 0;
	if (!on && strcmp(argv[2], "off") != 0) {
		control_reply_err(control, argv[0],
			"usage: monitor <name> <on|off>");
		return;
	}
	struct output *output = output_by_name(wm, argv[1]);
	if (output == NULL) {
		control_reply_err(control, argv[0], "no output %s", argv[1]);
		return;
	}

	if (!on) {
		// The name first would leave a panel marked off that never went dark,
		// so the failure is reported before the list says anything
		if (!output_set_off(wm, output, true)) {
			control_reply_err(control, argv[0], "%s is the last screen: a "
				"compositor needs one", argv[1]);
			return;
		}
		monitor_off_name_set(wm, argv[1], true);
	} else {
		// ...and here it goes first: the output is really on, and a name that
		// stayed in the list would switch it off again on the next hotplug
		monitor_off_name_set(wm, argv[1], false);
		if (!output_set_off(wm, output, false)) {
			control_reply_err(control, argv[0], "%s cannot be switched on",
				argv[1]);
			return;
		}
	}

	struct wlr_box box;
	wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &box);
	control_reply(control, "output %s %dx%d at %d,%d %s\n", argv[1],
		output->wlr_output->width, output->wlr_output->height, box.x, box.y,
		output->off ? "disabled" : "enabled");
	control_reply_ok(control, argv[0]);
}

void cmd_quit(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;
	control_reply_ok(control, argv[0]);
	// The reply is flushed before the loop stops, so the harness sees the ACK
	wl_display_terminate(wm->display);
}

/* The key and the modifiers a `key`-family command names: a key alone is the
 * WM's modifier and that key — `key 2` is what a person presses to change
 * workspace — and modifiers named are the whole of it, so `key ctrl+shift+e` is
 * that combination and not that plus `mod`. */
static bool key_from_argv(struct control *control, int argc, char **argv,
		struct wm *wm, xkb_keysym_t *sym, uint32_t *mods) {
	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s <name>", argv[0]);
		return false;
	}
	const char *plus = strrchr(argv[1], '+');
	const char *name = plus == NULL ? argv[1] : plus + 1;
	*mods = wm->mod_key;
	if (plus != NULL) {
		char modifiers[64];
		if ((size_t)(plus - argv[1]) >= sizeof(modifiers)) {
			control_reply_err(control, argv[0], "the modifiers are too long");
			return false;
		}
		snprintf(modifiers, sizeof(modifiers), "%.*s",
			(int)(plus - argv[1]), argv[1]);
		if (!modifiers_parse(modifiers, mods, NULL, 0)) {
			control_reply_err(control, argv[0], "unknown modifier in %s",
				argv[1]);
			return false;
		}
	}
	*sym = XKB_KEY_NoSymbol;
	if (!key_from_name(name, sym)) {
		control_reply_err(control, argv[0], "unknown key %s", argv[1]);
		return false;
	}
	return true;
}

/* The press half, and the reply `layout` gives: a binding that changes the
 * arrangement (a window sent to another workspace, one less in this one) is
 * answered when the windows are the size it just asked for, not before. */
static void key_press(struct control *control, char **argv, struct wm *wm,
		xkb_keysym_t sym, uint32_t mods) {
	// A locked session has no bindings: the same answer a real key gets, said
	// instead of the reply a command that ran would give
	if (wm->lock != NULL) {
		control_reply_err(control, argv[0], "the session is locked");
		return;
	}
	// The menu takes the keyboard while it is up, the same answer the
	// keyboard's handler gives: a letter is the field's and never a binding's.
	// A chord is the WM's, as it is without the plate — `key super+s` is the
	// screenshot of a screen with the menu in it
	if (wm->menu.open) {
		if (menu_press(wm, sym)) {
			control_reply_ok(control, argv[0]);
			return;
		}
		if ((mods & ~WLR_MODIFIER_SHIFT) == 0) {
			control_reply_err(control, argv[0], "the menu is open: `type` "
				"writes the field, and %s is not a key it answers",
				argv[1]);
			return;
		}
	}
	if (!handle_keybinding(wm, sym, mods)) {
		control_reply_err(control, argv[0], "%s is not handled", argv[1]);
		return;
	}
	if (wm->arrange_pending > 0) {
		wm->arrange_reply_pending = true;
		snprintf(wm->arrange_reply, sizeof(wm->arrange_reply), "%s", argv[0]);
		return;
	}
	control_reply_ok(control, argv[0]);
}

/* type <text>: characters in the menu's field. The fixture has no input device,
 * so the keys a person types cannot be pressed; this is the same path they take
 * (`menu_type`), with the field's state and the list's order as the only things
 * to assert on. It is the menu's, and says so when no menu is up: a command that
 * quietly did nothing on a closed plate would be a test that passes for the
 * wrong reason. */
void cmd_type(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s <text>", argv[0]);
		return;
	}
	if (!wm->menu.open) {
		control_reply_err(control, argv[0], "no menu is open");
		return;
	}
	menu_type(wm, argv[1]);
	control_reply_ok(control, argv[0]);
}

/* key <name>: one of the keys this WM binds, run through the handler the
 * keyboard runs. A scenario has no keyboard — the fixture has no input at all —
 * and a keybinding is a step like any other: it can be called and its effect
 * asserted on. The names are the WM's own bindings, not every keysym. The two
 * halves are separate commands because a walk through the focus order is only a
 * walk while the key is held: `key_press` holds it, `key_release` lets go, and
 * `key` is both, in the order a finger does them. */
void cmd_key(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;
	xkb_keysym_t sym;
	uint32_t mods;

	if (!key_from_argv(control, argc, argv, wm, &sym, &mods)) {
		return;
	}
	key_press(control, argv, wm, sym, mods);
	focus_walk_end(wm);
}

void cmd_key_press(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;
	xkb_keysym_t sym;
	uint32_t mods;

	if (!key_from_argv(control, argc, argv, wm, &sym, &mods)) {
		return;
	}
	key_press(control, argv, wm, sym, mods);
}

void cmd_key_release(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;
	xkb_keysym_t sym;
	uint32_t mods;

	if (!key_from_argv(control, argc, argv, wm, &sym, &mods)) {
		return;
	}
	// What the release of a key does: a walk through the focus order is over, and
	// the next press is dwl's swap again
	focus_walk_end(wm);
	control_reply_ok(control, argv[0]);
}

/* key_send <keycode>: a press and a release on the seat, for the surface that has
 * the keyboard — the other half of what `key`, `key_press` and `key_release` do.
 * Those three run the WM's bindings and answer with what a binding did; this is
 * the keys the compositor does not bind, which are the ones a client sees. The
 * fixture has no keyboard device at all (`--test` has no input), and without this
 * there is no way to say what a menu receives when someone types in it. The code
 * is the evdev one the seat carries (`1` is Escape, `30` is `a`), not the xkb one
 * that is eight higher. */
void cmd_key_send(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 2 && !(argc == 3 && strcmp(argv[2], "commit") == 0)) {
		control_reply_err(control, argv[0], "usage: %s <keycode> [commit]",
			argv[0]);
		return;
	}
	bool commit = argc == 3;
	int keycode = atoi(argv[1]);
	if (keycode <= 0 || keycode > 255) {
		control_reply_err(control, argv[0], "%s is not a keycode", argv[1]);
		return;
	}
	if (wm->seat->keyboard_state.focused_surface == NULL) {
		control_reply_err(control, argv[0], "nothing has the keyboard");
		return;
	}
	// The surface that has the keyboard: the layer that asked for it, or the
	// window the seat says. Armed before the key, so the commit the key produces
	// cannot slip between here and the reply (commit_wait_arm())
	if (commit) {
		int id = wm->focus_layer != NULL ? wm->focus_layer->id
			: wm->focused;
		if (!commit_wait_arm(control, wm, id, argv[0])) {
			return;
		}
	}
	wlr_seat_keyboard_notify_key(wm->seat, 0, (uint32_t)keycode,
		WL_KEYBOARD_KEY_STATE_PRESSED);
	wlr_seat_keyboard_notify_key(wm->seat, 0, (uint32_t)keycode,
		WL_KEYBOARD_KEY_STATE_RELEASED);
	if (!commit) {
		control_reply_ok(control, argv[0]);
	}
}

/* One function from (clients, outputs) to geometry, the step a scenario can call
 * and assert on: dwl's tile() and arrange() walk the monitor list while they
 * change the clients' state, and nothing outside them can ask for the result. */
/* The space between the tiles: dwl's tile() keeps `gaps` between the master
 * column and the stack, and between two stacked rows. A single window has no
 * gap — there is nothing on the other side of it — and a floating window is not
 * in the layout at all. */
/* workspace [n]: which one is on screen, or show that one. A window belongs to
 * exactly one, so this shows another set of windows instead of filtering one. */
void cmd_workspace(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc == 1) {
		const char *name = wm->workspace_name[wm->workspace - 1];
		if (name[0] != '\0') {
			control_reply(control, "workspace %d %s\n", wm->workspace, name);
		} else {
			control_reply(control, "workspace %d\n", wm->workspace);
		}
		control_reply_ok(control, argv[0]);
		return;
	}
	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s [n]", argv[0]);
		return;
	}
	int index = atoi(argv[1]);
	if (index < 1 || index > wm->workspace_count) {
		control_reply_err(control, argv[0], "there are %d workspaces",
			wm->workspace_count);
		return;
	}
	workspace_switch(wm, index);
	if (wm->arrange_pending > 0) {
		// The windows that came on screen were just configured; the reply waits
		// for them, as `layout` does
		wm->arrange_reply_pending = true;
		snprintf(wm->arrange_reply, sizeof(wm->arrange_reply), "%s", argv[0]);
		return;
	}
	control_reply_ok(control, argv[0]);
}

/* tick: the watcher now, without waiting for the second. The same pass reads
 * `settings` and `session` and replies when an arrangement they asked for has
 * landed, so a script can follow an edit with `wet --tick` and then read state. */
void cmd_tick(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 1) {
		control_reply_err(control, argv[0], "usage: %s", argv[0]);
		return;
	}
	char err[256] = "";
	if (!runtime_watch_now(wm, err, sizeof(err), true)) {
		control_reply_err(control, argv[0], "%s",
			err[0] != '\0' ? err : "a runtime file did not apply");
		return;
	}
	if (wm->arrange_pending > 0) {
		// The same wait as `layout` and `reload`: the reply follows the last
		// window's commit, so a state read after it has the new boxes
		wm->arrange_reply_pending = true;
		snprintf(wm->arrange_reply, sizeof(wm->arrange_reply), "%s", argv[0]);
		return;
	}
	control_reply_ok(control, argv[0]);
}

/* reload: the config file again. Nothing changes unless all of it parses, and
 * the reply names the line that does not. */
void cmd_reload(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 1) {
		control_reply_err(control, argv[0], "usage: %s", argv[0]);
		return;
	}
	char err[256] = "";
	if (!config_reload(wm, err, sizeof(err))) {
		control_reply_err(control, argv[0], "%s", err);
		return;
	}
	if (wm->arrange_pending > 0) {
		// A gap that changed lays the windows out again, and the reply waits for
		// them, as `gaps` does
		wm->arrange_reply_pending = true;
		snprintf(wm->arrange_reply, sizeof(wm->arrange_reply), "%s", argv[0]);
		return;
	}
	control_reply_ok(control, argv[0]);
}

/* rules [<client id>]: which rules matched a window, which ones are spent and
 * which one is still waiting for a title — the questions `state` cannot answer
 * (it has no room for the rules, and a window that a rule did not move reads
 * exactly like one no rule matched). Without an id the rules in force are
 * listed first, one per line, and then one line per client:
 *
 *   rule <n> app_id <app_id> title "<title>" [follow] [spawn]
 *   client <id> phase=settled|pending|waiting_title matched=<n,...|-> follow=<n,...|->
 *
 * The rule numbers are 1-based and are the order `rules_apply()` walks: the
 * config file's lines and then the runtime file's. */
void cmd_rules(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;
	struct client *only = NULL;

	if (argc > 2) {
		control_reply_err(control, argv[0], "usage: %s [<client id>]",
			argv[0]);
		return;
	}
	if (argc == 2) {
		char *end = NULL;
		long id = strtol(argv[1], &end, 10);
		if (end == argv[1] || *end != '\0' || id <= 0 || id > INT32_MAX) {
			control_reply_err(control, argv[0], "%s is not a client id",
				argv[1]);
			return;
		}
		only = find_client(wm, (int)id);
		if (only == NULL) {
			control_reply_err(control, argv[0], "no client %ld", id);
			return;
		}
	} else {
		for (int i = 0; i < wm->rules_count; i++) {
			const struct rule *rule = &wm->rules[i];
			control_reply(control, "rule %d app_id %s title \"%s\"%s%s\n",
				i + 1, rule->app_id[0] != '\0' ? rule->app_id : "*",
				rule->title[0] != '\0' ? rule->title : "*",
				rule->follow ? " follow" : "",
				rule->spawn[0] != '\0' ? " spawn" : "");
		}
	}
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (only != NULL && client != only) {
			continue;
		}
		const char *phase = client->rules_wait ? "waiting_title"
			: client->rules_pending ? "pending" : "settled";
		control_reply(control, "client %d phase=%s matched=",
			client->id, phase);
		bool any = false;
		for (int i = 0; i < wm->rules_count; i++) {
			if ((client->rules_matched & (1u << i)) != 0) {
				control_reply(control, "%s%d", any ? "," : "",
					i + 1);
				any = true;
			}
		}
		if (!any) {
			control_reply(control, "-");
		}
		control_reply(control, " follow=");
		any = false;
		for (int i = 0; i < wm->rules_count; i++) {
			if (wm->rules[i].follow
					&& (client->rules_matched & (1u << i)) != 0) {
				control_reply(control, "%s%d", any ? "," : "",
					i + 1);
				any = true;
			}
		}
		if (!any) {
			control_reply(control, "-");
		}
		control_reply(control, "\n");
	}
	control_reply_ok(control, argv[0]);
}

/* The two gaps are one command on a different field: `gaps` is the space between
 * the tiles, `out_gaps` the space between the tiles and the output's edges. Both
 * are answered when the arrangement they asked for is acked, like `layout`. */
static void set_gap(struct control *control, struct wm *wm, int argc,
		char **argv, int *field) {
	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s <px>", argv[0]);
		return;
	}
	int gaps = atoi(argv[1]);
	if (gaps < 0) {
		control_reply_err(control, argv[0], "a gap cannot be negative");
		return;
	}
	*field = gaps;
	arrange(wm);
	if (wm->arrange_pending > 0) {
		// Like `layout`: answered when the last window is the size this asked
		// for, so a dump after the reply is the layout with the gap in it
		wm->arrange_reply_pending = true;
		snprintf(wm->arrange_reply, sizeof(wm->arrange_reply), "%s", argv[0]);
		return;
	}
	control_reply_ok(control, argv[0]);
}

void cmd_gaps(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	set_gap(control, wm, argc, argv, &wm->gaps);
}

void cmd_out_gaps(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	set_gap(control, wm, argc, argv, &wm->out_gaps);
}

/* layout <tile|float>: the arrangement as a command, so a scenario says what the
 * geometry must be instead of inferring it from a key press. */
/* animations <ms>: a window that maps fades in, for that long. 0 is off — no
 * slot, no pass, the window appears as it would without the effect — which is
 * the default, so every other scenario and the fixture are untouched. */
void cmd_animations(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s <ms>", argv[0]);
		return;
	}
	int ms = atoi(argv[1]);
	if (ms < 0) {
		control_reply_err(control, argv[0], "a duration cannot be negative");
		return;
	}
	if (ms > 0 && !wm->animation_supported) {
		control_reply_err(control, argv[0],
			"the renderer has no animation pass");
		return;
	}
	// The same thing the `animations` line means: every animation at this
	// duration, the ones the file set apart included — a scenario that says
	// `animations 300` is asking for the animations, not for one of them
	wm->animations_ms = ms;
	for (int kind = 0; kind < ANIMATION_COUNT; kind++) {
		wm->animation_ms[kind] = ms;
	}
	// A setting the `settings` file has a line for; every other command that
	// moves one goes through arrange() or effects_refresh()
	runtime_changed(wm);
	control_reply_ok(control, argv[0]);
}

void cmd_layout(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0],
			"usage: layout <tile|float|monocle>");
		return;
	}
	enum layout layout;
	if (!layout_from_name(argv[1], &layout)) {
		control_reply_err(control, argv[0], "unknown layout %s", argv[1]);
		return;
	}
	// The workspace on screen: the others were left in the layout they were in
	current_workspace(wm)->layout = layout;
	// Float keeps the boxes the windows have, as dwl's floating layout does,
	// until something places them again — less the height of the bar a window on
	// that layout wears and a tile does not (see arrange()); the other two
	// place them now
	arrange(wm);
	if (wm->arrange_pending > 0) {
		// Answered by the last window's commit: a scenario that dumps after the
		// reply sees the geometry it asked for, not the one before it
		wm->arrange_reply_pending = true;
		snprintf(wm->arrange_reply, sizeof(wm->arrange_reply), "%s", argv[0]);
		return;
	}
	control_reply_ok(control, argv[0]);
}

/* The hit-test and the click at a point, through the handlers the devices go
 * through: a scenario cannot move a mouse, and the parts that can be wrong are
 * the ones after the device — which window the scene says is on top, and whether
 * a press moves the focus there. The answer is that window, 0 for none, so a
 * scenario asserts the hit-test itself and not only its decoration. */
void cmd_pointer(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc < 3 || argc > 4) {
		control_reply_err(control, argv[0], "usage: pointer <x> <y> [button]");
		return;
	}
	int lx = atoi(argv[1]), ly = atoi(argv[2]);
	uint32_t button = argc == 4 ? (uint32_t)atoi(argv[3]) : 0;

	if (wm->cursor != NULL) {
		wlr_cursor_warp(wm->cursor, NULL, lx, ly);
	}
	process_cursor_motion_at(wm, lx, ly, 0);
	if (button != 0) {
		pointer_button(wm, 0, button, WL_POINTER_BUTTON_STATE_PRESSED);
		pointer_button(wm, 0, button, WL_POINTER_BUTTON_STATE_RELEASED);
	}
	// The surface, not the window: a point over the border is a window to click
	// on and a point no client hears about, and a scenario that only sees the
	// window id cannot tell the two apart
	// ...and the layer surface it is over, which is not a client: the same point
	// over a panel is a point the window under it never hears about
	control_reply(control, "OK pointer %d surface %d layer %d\n",
		wm->pointer_client, wm->pointer_on_surface ? 1 : 0, wm->pointer_layer);
}
