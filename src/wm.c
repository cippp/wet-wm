/*
 * The window manager: what happens to a window because of another one — the
 * focus and its order, the layout, workspaces, the mouse's grabs, the keybindings,
 * and the pointer and keyboard devices that feed them.
 */
#include "wm.h"



/* The window that takes the focus when a workspace comes on screen: the one in
 * it that was used most recently, as dwl takes the head of the stack. */
int workspace_top(struct wm *wm) {
	struct client *client;
	wl_list_for_each(client, &wm->focus_order, focus_link) {
		if (client_visible(wm, client)) {
			return client->id;
		}
	}
	return 0;
}



void wm_set_focus(struct wm *wm, int id) {
	struct client *client;
	struct client *focused = NULL;
	wl_list_for_each(client, &wm->clients, link) {
		if (client->id == id && client_visible(wm, client)) {
			focused = client;
		}
	}
	// A window on another workspace cannot take the focus: nothing of it is on
	// screen, and the keyboard would be typing into a surface nobody can see
	wm->focused = focused != NULL ? id : 0;
	wl_list_for_each(client, &wm->clients, link) {
		client_apply_focus(client);
	}
	if (focused != NULL) {
		// The head of the focus order is the window in use: it is the one that
		// takes the master column if the master is closed
		wl_list_remove(&focused->focus_link);
		wl_list_insert(&wm->focus_order, &focused->focus_link);
	}
	if (wm->wm_mode) {
		seat_set_focus_keyboard(wm, focused);
	}
}



/* A toplevel is a client from the moment it exists: it gets an id, a scene node
 * and an entry in the list, and a pending spawn_client is answered with that id.
 *
 * The spawn is matched by process group, not by "the next window to arrive": a
 * background client (a notification daemon, a portal) would otherwise take the
 * ACK and every scenario after it would talk about the wrong window. */
void handle_new_toplevel(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, new_toplevel);
	struct wlr_xdg_toplevel *toplevel = data;

	struct client *client = calloc(1, sizeof(*client));
	if (client == NULL) {
		return;
	}
	client->wm = wm;
	client->id = ++wm->next_client_id;
	client->toplevel = toplevel;
	client->pid = 0;
	if (toplevel->base->surface->resource != NULL) {
		wl_client_get_credentials(
			wl_resource_get_client(toplevel->base->surface->resource),
			&client->pid, NULL, NULL);
	}
	client->group = wlr_scene_tree_create(&wm->scene->tree);
	if (client->group == NULL) {
		free(client);
		return;
	}
	client->scene_tree = wlr_scene_xdg_surface_create(client->group,
		toplevel->base);
	if (client->scene_tree == NULL) {
		wlr_scene_node_destroy(&client->group->node);
		free(client);
		return;
	}

	client->new_popup.notify = handle_new_popup;
	wl_signal_add(&toplevel->base->events.new_popup, &client->new_popup);
	client->map.notify = handle_client_map;
	wl_signal_add(&toplevel->base->surface->events.map, &client->map);
	client->commit.notify = handle_client_commit;
	wl_signal_add(&toplevel->base->surface->events.commit, &client->commit);
	client->destroy.notify = handle_client_destroy;
	wl_signal_add(&toplevel->events.destroy, &client->destroy);
	client->initial_commit.notify = handle_client_initial_commit;
	wl_signal_add(&toplevel->base->surface->events.commit,
		&client->initial_commit);
	client->initial_commit_added = true;
	wl_list_insert(&wm->clients, &client->link);
	wl_list_insert(&wm->focus_order, &client->focus_link);

	// Before the client's first commit, so its first buffer is already the size
	// the preferred scale asks for
	notify_preferred_scale(wm, toplevel->base->surface);

	wlr_log(WLR_DEBUG, "fx-test: client %d", client->id);

	if (!wm->spawn_pending) {
		return;
	}

	pid_t pid = client->pid;
	if (pid <= 0 || getpgid(pid) != wm->spawn_pgid) {
		return;
	}

	wm->spawn_pending = false;
	control_reply(wm->control, "OK spawn_client %d\n", client->id);
	control_reply_send(wm->control);
}



void handle_new_layer_surface(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, new_layer_surface);
	struct wlr_layer_surface_v1 *ls = data;

	if (ls->output == NULL) {
		if (wl_list_empty(&wm->outputs)) {
			wlr_layer_surface_v1_destroy(ls);
			return;
		}
		struct output *output = wl_container_of(wm->outputs.next, output, link);
		ls->output = output->wlr_output;
	}

	struct layer_surface *layer_surface = calloc(1, sizeof(*layer_surface));
	if (layer_surface == NULL) {
		return;
	}
	layer_surface->wm = wm;
	layer_surface->id = ++wm->next_client_id;
	layer_surface->layer_surface = ls;
	layer_surface->scene_layer = wlr_scene_layer_surface_v1_create(
		wm->layer_trees[ls->pending.layer], ls);
	if (layer_surface->scene_layer == NULL) {
		free(layer_surface);
		return;
	}

	layer_surface->commit.notify = handle_layer_surface_commit;
	wl_signal_add(&ls->surface->events.commit, &layer_surface->commit);
	layer_surface->map.notify = handle_layer_surface_map;
	wl_signal_add(&ls->surface->events.map, &layer_surface->map);
	layer_surface->destroy.notify = handle_layer_surface_destroy;
	wl_signal_add(&ls->events.destroy, &layer_surface->destroy);
	wl_list_insert(&wm->layer_surfaces, &layer_surface->link);
	notify_preferred_scale(wm, ls->surface);

	// The blur comes first: it ends up below the surface's own content
	layer_surface_apply_effects(layer_surface);
	layer_tree_raise(wm, ls->pending.layer);

	wlr_surface_send_enter(ls->surface, ls->output);

	// A layer surface is not a client: a spawn_client waiting for a window
	// would wait forever (dwl's test_layer_created answers for it)
	if (!wm->spawn_pending) {
		return;
	}
	pid_t pid = 0;
	if (ls->surface->resource != NULL) {
		wl_client_get_credentials(wl_resource_get_client(ls->surface->resource),
			&pid, NULL, NULL);
	}
	if (pid <= 0 || getpgid(pid) != wm->spawn_pgid) {
		return;
	}

	wm->spawn_pending = false;
	control_reply(wm->control, "OK spawn_client %d\n", layer_surface->id);
	control_reply_send(wm->control);
}



/* The keys are delivered by the seat to the surface that has the focus, so the
 * focus moving means telling the seat where it went (and with which keyboard
 * state, or a client receives the keys and not the modifiers). */
void seat_set_focus_keyboard(struct wm *wm, struct client *client) {
	if (client == NULL) {
		wlr_seat_keyboard_notify_clear_focus(wm->seat);
		return;
	}
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(wm->seat);
	if (keyboard == NULL) {
		return;
	}
	wlr_seat_keyboard_notify_enter(wm->seat,
		client->toplevel->base->surface, keyboard->keycodes,
		keyboard->num_keycodes, &keyboard->modifiers);
}



void process_cursor_motion_at(struct wm *wm, double lx, double ly,
		uint32_t time_msec) {
	wm->pointer_x = lx;
	wm->pointer_y = ly;
	if (wm->cursor_mode != CURSOR_PASSTHROUGH) {
		drag_motion(wm, lx, ly);
		return;
	}
	double sx = 0, sy = 0;
	struct wlr_surface *surface = NULL;
	struct client *client = client_at(wm, lx, ly, &surface, &sx, &sy);
	wm->pointer_client = client != NULL ? client->id : 0;
	wm->pointer_on_surface = surface != NULL;

	if (surface == NULL) {
		wlr_seat_pointer_clear_focus(wm->seat);
		return;
	}
	wlr_seat_pointer_notify_enter(wm->seat, surface, sx, sy);
	// A motion without an enter is a position update for a surface the pointer is
	// already over, which is what keeps hover effects alive
	wlr_seat_pointer_notify_motion(wm->seat, time_msec, sx, sy);
}



void process_cursor_motion(struct wm *wm, uint32_t time_msec) {
	process_cursor_motion_at(wm, wm->cursor->x, wm->cursor->y, time_msec);
}



/* A button press or release from any source. The one rule here is click to
 * focus: the press goes to the window under the pointer and that window takes
 * the focus, its own decoration included. */
/* The window under the pointer, with the geometry the drag needs: where its
 * group is and how big its buffer is. The border is the WM's, and a window with
 * only that (a server-side decorated one) is grabbed by its frame like any
 * other. */
struct client *grabbable_at(struct wm *wm, double lx, double ly,
		struct wlr_box *geo) {
	struct wlr_surface *surface = NULL;
	double sx = 0, sy = 0;
	struct client *client = client_at(wm, lx, ly, &surface, &sx, &sy);
	if (client == NULL || !client->mapped) {
		return NULL;
	}
	wlr_scene_node_coords(&client->group->node, &geo->x, &geo->y);
	geo->width = client->toplevel->base->surface->current.width;
	geo->height = client->toplevel->base->surface->current.height;
	return client;
}



/* dwl's moveresize(): Super and the left button drags the window, Super and the
 * right one resizes it. The window leaves the layout on the first press, as
 * dwl's setfloating() does, or the next arrange would put it back. */
void begin_drag(struct wm *wm, enum cursor_mode mode, uint32_t button) {
	struct wlr_box geo;
	struct client *client = grabbable_at(wm, wm->pointer_x, wm->pointer_y,
		&geo);
	if (client == NULL || geo.width <= 0 || geo.height <= 0) {
		return;
	}
	client->floating = true;
	wm->grabbed = client;
	wm->grab_geo = geo;
	wm->grab_x = (int)wm->pointer_x;
	wm->grab_y = (int)wm->pointer_y;
	wm->cursor_mode = mode;
	if (mode == CURSOR_RESIZE) {
		// The edges the grab is near move, the opposite ones stay where they
		// are: grabbing the left half drags the left edge
		wm->grab_left = wm->grab_x < geo.x + geo.width / 2;
		wm->grab_top = wm->grab_y < geo.y + geo.height / 2;
	}
	wlr_log(WLR_DEBUG, "fx-test: client %d %s from %d,%d (%u)", client->id,
		mode == CURSOR_MOVE ? "moving" : "resizing", wm->grab_x, wm->grab_y,
		button);
}



/* A button press or release from any source. The one rule here is click to
 * focus: the press goes to the window under the pointer and that window takes
 * the focus, its own decoration included — unless Super is held, which is the
 * compositor's own drag and not the client's press. */
void pointer_button(struct wm *wm, uint32_t time_msec, uint32_t button,
		enum wl_pointer_button_state state) {
	wlr_log(WLR_DEBUG, "fx-test: button %u %s at %.0f,%.0f over client %d",
		button, state == WL_POINTER_BUTTON_STATE_PRESSED ? "down" : "up",
		wm->pointer_x, wm->pointer_y, wm->pointer_client);
	if (state == WL_POINTER_BUTTON_STATE_RELEASED) {
		if (wm->cursor_mode != CURSOR_PASSTHROUGH) {
			wm->cursor_mode = CURSOR_PASSTHROUGH;
			wm->grabbed = NULL;
			return;
		}
	} else if (wm->super_held) {
		if (button == BTN_LEFT) {
			begin_drag(wm, CURSOR_MOVE, button);
			return;
		} else if (button == BTN_RIGHT) {
			begin_drag(wm, CURSOR_RESIZE, button);
			return;
		}
	}
	if (state == WL_POINTER_BUTTON_STATE_PRESSED && wm->pointer_client != 0) {
		wm_set_focus(wm, wm->pointer_client);
	}
	wlr_seat_pointer_notify_button(wm->seat, time_msec, button, state);
}



/* The pointer moved, and a drag is on: the window follows it. A move puts the
 * group where the pointer is minus the distance the grab started at; a resize
 * changes the buffer by how far the pointer travelled, and moves the window's
 * origin when the edge that was grabbed is the left or the top one. */
void drag_motion(struct wm *wm, double lx, double ly) {
	struct client *client = wm->grabbed;
	if (client == NULL || client->group == NULL) {
		wm->cursor_mode = CURSOR_PASSTHROUGH;
		return;
	}
	int dx = (int)lx - wm->grab_x;
	int dy = (int)ly - wm->grab_y;

	if (wm->cursor_mode == CURSOR_MOVE) {
		wlr_scene_node_set_position(&client->group->node,
			wm->grab_geo.x + dx, wm->grab_geo.y + dy);
		return;
	}

	int width = wm->grab_geo.width + (wm->grab_left ? -dx : dx);
	int height = wm->grab_geo.height + (wm->grab_top ? -dy : dy);
	if (width < 1) {
		width = 1;
	}
	if (height < 1) {
		height = 1;
	}
	wlr_xdg_toplevel_set_size(client->toplevel, width, height);
	wlr_scene_node_set_position(&client->group->node,
		wm->grab_geo.x + (wm->grab_left ? dx : 0),
		wm->grab_geo.y + (wm->grab_top ? dy : 0));
}



void handle_cursor_motion(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, cursor_motion);
	struct wlr_pointer_motion_event *event = data;
	wlr_cursor_move(wm->cursor, &event->pointer->base, event->delta_x,
		event->delta_y);
	process_cursor_motion(wm, event->time_msec);
}



void handle_cursor_motion_absolute(struct wl_listener *listener,
		void *data) {
	struct wm *wm = wl_container_of(listener, wm, cursor_motion_absolute);
	struct wlr_pointer_motion_absolute_event *event = data;
	wlr_cursor_warp_absolute(wm->cursor, &event->pointer->base, event->x,
		event->y);
	process_cursor_motion(wm, event->time_msec);
}



void handle_cursor_button(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, cursor_button);
	struct wlr_pointer_button_event *event = data;
	pointer_button(wm, event->time_msec, event->button, event->state);
}



void handle_cursor_axis(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, cursor_axis);
	struct wlr_pointer_axis_event *event = data;
	wlr_seat_pointer_notify_axis(wm->seat, event->time_msec,
		event->orientation, event->delta, event->delta_discrete,
		event->source, event->relative_direction);
}



void handle_cursor_frame(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, cursor_frame);
	wlr_seat_pointer_notify_frame(wm->seat);
}



/* Swap with the window used before this one — alt+tab's one press. The head of
 * the focus order is the window in front, so the second entry is the one the
 * user came from, and pressing the key again goes back: the order is walked, not
 * cycled through, because a walk over every window needs the key's release and
 * this compositor's keybinding layer does not see it yet. */
/* Super+<n>: show that workspace. The windows of the one on screen stop being
 * drawn, the ones of the new one start, and the focus goes to the window there
 * that was used most recently — or to nobody on an empty workspace. */
void workspace_switch(struct wm *wm, int index) {
	if (index < 1 || index > WORKSPACES || index == wm->workspace) {
		return;
	}
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		wlr_scene_node_set_enabled(&client->group->node,
			client->mapped && client->workspace == index);
	}
	wm->workspace = index;
	wm_set_focus(wm, workspace_top(wm));
	// The windows that just came on screen are laid out now: the others' boxes
	// say nothing about theirs
	arrange(wm);
}



/* Super+Shift+<n>: send the focused window there. It leaves this workspace
 * entirely, so if it had the focus, the focus stays here with what is left. */
void workspace_move(struct wm *wm, struct client *client, int index) {
	if (client == NULL || index < 1 || index > WORKSPACES
			|| index == client->workspace) {
		return;
	}
	bool was_focused = wm->focused == client->id;
	client->workspace = index;
	if (index != wm->workspace) {
		wlr_scene_node_set_enabled(&client->group->node, false);
	}
	if (was_focused) {
		wm_set_focus(wm, workspace_top(wm));
	}
	arrange(wm);
}



void focus_last(struct wm *wm) {
	// The window used before this one, among the ones that are on screen: a
	// workspace's windows swap with each other and never with a hidden one
	struct client *client;
	wl_list_for_each(client, &wm->focus_order, focus_link) {
		if (client->id != wm->focused && client_visible(wm, client)) {
			wm_set_focus(wm, client->id);
			return;
		}
	}
}



/* Super, as on every other compositor of this family: the keys shadowed here are
 * not sent to the client, and everything else is. */
bool handle_keybinding(struct wm *wm, xkb_keysym_t sym, bool shift) {
	if (sym >= XKB_KEY_1 && sym <= XKB_KEY_9) {
		int index = (int)(sym - XKB_KEY_1) + 1;
		if (shift) {
			// The focused window, which is the one the WM acts on everywhere else
			workspace_move(wm, find_client(wm, wm->focused), index);
		} else {
			workspace_switch(wm, index);
		}
		return true;
	}
	switch (sym) {
	case XKB_KEY_Escape:
		wl_display_terminate(wm->display);
		return true;
	case XKB_KEY_q: {
		struct client *client = find_client(wm, wm->focused);
		if (client != NULL) {
			wlr_xdg_toplevel_send_close(client->toplevel);
		}
		return true;
	}
	case XKB_KEY_Tab:
		focus_last(wm);
		return true;
	case XKB_KEY_f:
		toggle_floating(wm);
		return true;
	}
	return false;
}



void handle_keyboard_modifiers(struct wl_listener *listener,
		void *data) {
	struct keyboard *keyboard = wl_container_of(listener, keyboard, modifiers);
	// The mouse bindings are gated on it, and the pointer's device path runs
	// through the same press handler a scenario drives
	keyboard->wm->super_held =
		(keyboard->wlr_keyboard->modifiers.depressed & WLR_MODIFIER_LOGO) != 0;
	keyboard->wm->shift_held =
		(keyboard->wlr_keyboard->modifiers.depressed & WLR_MODIFIER_SHIFT) != 0;
	wlr_seat_set_keyboard(keyboard->wm->seat, keyboard->wlr_keyboard);
	wlr_seat_keyboard_notify_modifiers(keyboard->wm->seat,
		&keyboard->wlr_keyboard->modifiers);
}



void handle_keyboard_key(struct wl_listener *listener, void *data) {
	struct keyboard *keyboard = wl_container_of(listener, keyboard, key);
	struct wm *wm = keyboard->wm;
	struct wlr_keyboard_key_event *event = data;
	struct wlr_keyboard *wlr_keyboard = keyboard->wlr_keyboard;

	wlr_log(WLR_DEBUG, "fx-test: key %u %s", event->keycode,
		event->state == WL_KEYBOARD_KEY_STATE_PRESSED ? "down" : "up");

	// xkb wants the evdev keycode, and the protocol carries it offset by eight
	uint32_t keycode = event->keycode + 8;
	const xkb_keysym_t *syms = NULL;
	int nsyms = xkb_state_key_get_syms(wlr_keyboard->xkb_state, keycode, &syms);

	bool handled = false;
	if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED &&
			(wlr_keyboard_get_modifiers(wlr_keyboard) & WLR_MODIFIER_LOGO)) {
		for (int i = 0; i < nsyms; i++) {
			handled = handle_keybinding(wm, syms[i], wm->shift_held) || handled;
		}
	}
	if (!handled) {
		wlr_seat_set_keyboard(wm->seat, wlr_keyboard);
		wlr_seat_keyboard_notify_key(wm->seat, event->time_msec,
			event->keycode, event->state);
	}
}



void handle_keyboard_destroy(struct wl_listener *listener, void *data) {
	struct keyboard *keyboard = wl_container_of(listener, keyboard, destroy);
	wl_list_remove(&keyboard->modifiers.link);
	wl_list_remove(&keyboard->key.link);
	wl_list_remove(&keyboard->destroy.link);
	wl_list_remove(&keyboard->link);
	free(keyboard);
}



void keyboard_create(struct wm *wm, struct wlr_input_device *device) {
	struct wlr_keyboard *wlr_keyboard = wlr_keyboard_from_input_device(device);
	struct keyboard *keyboard = calloc(1, sizeof(*keyboard));
	if (keyboard == NULL) {
		return;
	}

	struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap *keymap = context != NULL
		? xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS)
		: NULL;
	if (keymap == NULL) {
		wlr_log(WLR_ERROR, "fx-test: no keymap for the keyboard");
		xkb_context_unref(context);
		free(keyboard);
		return;
	}
	wlr_keyboard_set_keymap(wlr_keyboard, keymap);
	xkb_keymap_unref(keymap);
	xkb_context_unref(context);
	wlr_keyboard_set_repeat_info(wlr_keyboard, 25, 600);

	keyboard->wm = wm;
	keyboard->wlr_keyboard = wlr_keyboard;
	keyboard->modifiers.notify = handle_keyboard_modifiers;
	wl_signal_add(&wlr_keyboard->events.modifiers, &keyboard->modifiers);
	keyboard->key.notify = handle_keyboard_key;
	wl_signal_add(&wlr_keyboard->events.key, &keyboard->key);
	keyboard->destroy.notify = handle_keyboard_destroy;
	wl_signal_add(&device->events.destroy, &keyboard->destroy);
	wl_list_insert(&wm->keyboards, &keyboard->link);

	wlr_seat_set_keyboard(wm->seat, wlr_keyboard);
}



void handle_new_input(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, new_input);
	struct wlr_input_device *device = data;

	wlr_log(WLR_DEBUG, "fx-test: input device %s", device->name);

	switch (device->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		keyboard_create(wm, device);
		// A keyboard that arrives after a window has the focus is the one that
		// will type into it, so the seat is told where the focus is again
		seat_set_focus_keyboard(wm, find_client(wm, wm->focused));
		break;
	case WLR_INPUT_DEVICE_POINTER:
	case WLR_INPUT_DEVICE_TOUCH:
	case WLR_INPUT_DEVICE_TABLET:
		wlr_cursor_attach_input_device(wm->cursor, device);
		break;
	default:
		break;
	}

	uint32_t capabilities = WL_SEAT_CAPABILITY_POINTER;
	if (!wl_list_empty(&wm->keyboards)) {
		capabilities |= WL_SEAT_CAPABILITY_KEYBOARD;
	}
	wlr_seat_set_capabilities(wm->seat, capabilities);
}



/* Wires the seat to the devices the backend provides. Called before the backend
 * starts, so the devices it announces during `wlr_backend_start()` reach
 * handle_new_input(). */
bool wm_input_init(struct wm *wm) {
	wm->cursor = wlr_cursor_create();
	if (wm->cursor == NULL) {
		return false;
	}
	wlr_cursor_attach_output_layout(wm->cursor, wm->output_layout);

	wm->cursor_mgr = wlr_xcursor_manager_create(NULL, 24);
	if (wm->cursor_mgr == NULL) {
		return false;
	}
	// The image is per scale, and a cursor set before an output exists is not
	// drawn: the first output is the moment it can be
	wlr_xcursor_manager_load(wm->cursor_mgr, 1);
	wlr_cursor_set_xcursor(wm->cursor, wm->cursor_mgr, "default");

	wm->cursor_motion.notify = handle_cursor_motion;
	wl_signal_add(&wm->cursor->events.motion, &wm->cursor_motion);
	wm->cursor_motion_absolute.notify = handle_cursor_motion_absolute;
	wl_signal_add(&wm->cursor->events.motion_absolute,
		&wm->cursor_motion_absolute);
	wm->cursor_button.notify = handle_cursor_button;
	wl_signal_add(&wm->cursor->events.button, &wm->cursor_button);
	wm->cursor_axis.notify = handle_cursor_axis;
	wl_signal_add(&wm->cursor->events.axis, &wm->cursor_axis);
	wm->cursor_frame.notify = handle_cursor_frame;
	wl_signal_add(&wm->cursor->events.frame, &wm->cursor_frame);

	wm->new_input.notify = handle_new_input;
	wl_signal_add(&wm->backend->events.new_input, &wm->new_input);
	wm->new_input_added = true;
	return true;
}



/* Floating and cascaded: the window keeps the size it asked for and lands 40 px
 * off the one before it. This is what an unplaced window does, and it stays the
 * whole placement when the layout is floating. */
void place_client(struct wm *wm, struct client *client) {
	struct wlr_box box;
	wlr_output_layout_get_box(wm->output_layout, NULL, &box);
	if (box.width <= 0 || box.height <= 0) {
		return;
	}
	int step = 40;
	int offset = ((client->id - 1) % 8) * step;
	wlr_scene_node_set_position(&client->group->node, box.x + offset,
		box.y + offset);
}



/* The output a window belongs to: the one under the centre of its box, or the
 * first one when that centre is off the layout, so a window dragged half off an
 * edge keeps the output it still covers. */
struct output *output_of_client(struct wm *wm, struct client *client) {
	int x = 0, y = 0;
	wlr_scene_node_coords(&client->group->node, &x, &y);
	struct wlr_box box = client->effect_box;
	if (box.width <= 0 || box.height <= 0) {
		box.width = client->toplevel->base->surface->current.width;
		box.height = client->toplevel->base->surface->current.height;
	}
	struct wlr_output *wlr_output = wlr_output_layout_output_at(
		wm->output_layout, x + box.x + box.width / 2,
		y + box.y + box.height / 2);
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->wlr_output == wlr_output) {
			return output;
		}
	}
	if (wl_list_empty(&wm->outputs)) {
		return NULL;
	}
	return wl_container_of(wm->outputs.next, output, link);
}



/* One output's windows, dwl's tile(): one master column on the left at the
 * default mfact, the rest stacked in equal rows on the right, and the last row
 * takes the remainder so the stack ends at the output's edge. The box is the
 * output's usable area, so the space a panel reserved is not used. */
void arrange_output(struct wm *wm, struct output *output) {
	// The usable area once a layer surface has reserved anything, the output's
	// box before that (and on an output no panel ever touched)
	struct wlr_box box = output->usable;
	if (box.width <= 0 || box.height <= 0) {
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &box);
	}
	if (box.width <= 0 || box.height <= 0) {
		return;
	}

	struct client *client;
	int count = 0;
	wl_list_for_each(client, &wm->clients, link) {
		if (client_visible(wm, client) && !client->floating
				&& output_of_client(wm, client) == output) {
			count++;
		}
	}
	if (count == 0) {
		return;
	}

	// The list is newest first, so the window that just arrived is the master,
	// and the gap between two tiles is dwl's `gaps` (none when there is nothing
	// to put a gap against)
	const double mfact = 0.55;
	int gap = count > 1 ? wm->gaps : 0;
	int master_width = count > 1 ? (int)(box.width * mfact) : box.width;
	int stacked_y = 0;
	int index = 0;
	wl_list_for_each(client, &wm->clients, link) {
		if (!client->mapped || client->floating
				|| output_of_client(wm, client) != output) {
			continue;
		}
		struct wlr_box tile = {
			.x = box.x, .y = box.y,
			.width = master_width - gap, .height = box.height,
		};
		if (count > 1 && index > 0) {
			int stack = count - 1;
			int row = index - 1;
			// Like dwl: what is left of the height, divided by the rows left,
			// so the gaps that were taken out are not counted again
			int height = (box.height - stacked_y) / (stack - row);
			tile.x = box.x + master_width;
			tile.width = box.width - master_width;
			tile.y = box.y + stacked_y;
			tile.height = height;
			stacked_y += height + gap;
		}
		// The tile is the border's box, as dwl's tile() treats it: the border is
		// drawn outside the window, so the buffer is what is left inside it — a
		// window at the output's edge would otherwise have its frame off-screen
		int border = wm->border_width;
		int width = tile.width - 2 * border;
		int height = tile.height - 2 * border;
		if (width <= 0) {
			width = 1;
		}
		if (height <= 0) {
			height = 1;
		}
		// Only a window whose size really changes has a commit to wait for: a
		// configure with the size it already has needs no ack, and the command
		// that asked for the arrangement would wait for one that never comes
		struct wlr_surface *surface = client->toplevel->base->surface;
		bool resized = width != surface->current.width
			|| height != surface->current.height;
		wlr_xdg_toplevel_set_size(client->toplevel, width, height);
		wlr_scene_node_set_position(&client->group->node, tile.x + border,
			tile.y + border);
		if (resized && !client->arrange_pending) {
			client->arrange_pending = true;
			wm->arrange_pending++;
		}
		index++;
	}
}



/* Super+f: the focused window leaves the layout, or joins it again. It keeps the
 * geometry it had, as dwl's togglefloating() does — a floating window that wants
 * another size is a window that is resized. */
void toggle_floating(struct wm *wm) {
	struct client *client = find_client(wm, wm->focused);
	if (client == NULL) {
		return;
	}
	client->floating = !client->floating;
	if (wm->wm_mode) {
		wlr_log(WLR_DEBUG, "fx-test: client %d %s", client->id,
			client->floating ? "floating" : "tiled");
	}
	arrange(wm);
}



void arrange(struct wm *wm) {
	if (wm->shutting_down || wm->layout != LAYOUT_TILE) {
		return;
	}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		arrange_output(wm, output);
	}
}
