/*
 * The window manager: what happens to a window because of another one — the
 * focus and its order, the layout, workspaces, the mouse's grabs, the keybindings,
 * and the pointer and keyboard devices that feed them.
 */
#include "wm.h"
#include "layout/layout.h"
#include "bar.h"
#include "calendar.h"
#include "history.h"
#include "infobar.h"
#include "menu.h"
#include "welcome.h"
#include "protocols/protocols.h"
#include <wlr/backend/libinput.h>

// The band around a float's edge the pointer is in, and the shape it gives it:
// defined below the drag, called from every motion
static void pointer_edges_update(struct wm *wm, double lx, double ly);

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

/* The focus, and whether the window that takes it comes to the top. A click
 * raises (a window in use is the one to see); a hover does not: the pointer
 * saying what the keys type into says nothing about which window covers which,
 * and a float that jumps over its neighbour because the pointer crossed it is a
 * window the person has to chase. */
static void focus_set(struct wm *wm, int id, bool raise) {
	struct client *client;
	struct client *focused = NULL;
	// A locked session has no window with the keyboard: the lock surface has it,
	// and a window that maps or asks for the focus underneath changes nothing.
	// The lock's own teardown clears `wm->lock` first, so the focus it gives
	// back is not refused by this
	if (wm->lock != NULL) {
		return;
	}
	wl_list_for_each(client, &wm->clients, link) {
		if (client->id == id && client_visible(wm, client)) {
			focused = client;
		}
	}
	// A window on another workspace cannot take the focus: nothing of it is on
	// screen, and the keyboard would be typing into a surface nobody can see
	int before = wm->focused;
	wm->focused = focused != NULL ? id : 0;
	// The bar says it too, when the file asked for it: one band of light across
	// the plate, from one end to the other, whichever way the focus moved
	if (wm->focused != before) {
		bar_focus_sweep(wm);
	}
	// A window that takes the focus takes the keyboard with it, from a layer
	// surface that had it (dwl's focusclient does the same on the way in)
	wm->focus_layer = NULL;
	wl_list_for_each(client, &wm->clients, link) {
		client_apply_focus(client);
	}
	if (focused != NULL) {
		// The head of the focus order is the window in use: it is the one that
		// takes the master column if the master is closed
		wl_list_remove(&focused->focus_link);
		wl_list_insert(&wm->focus_order, &focused->focus_link);
		// Seen: the cell the bar drew for a window that was asking for the
		// screen goes with the focus arriving
		client_set_urgent(wm, focused, false);
	}
	// ...and the focus is what the stack is built from, now that the order says
	// which window is the newest
	if (raise) {
		restack(wm);
	}
	seat_set_focus_keyboard(wm, focused);
	// ...and the client's text inputs, after the keyboard: a field is told
	// which surface the keyboard went to, so foot counts a text input enter
	// before the keyboard's own as an error. The seat's focused surface is
	// what says the keyboard really went somewhere — in the fixture, and in a
	// session with no keyboard, it did not, and there is no field either
	text_input_set_focus(wm, wm->seat->keyboard_state.focused_surface);
	// Which window has the focus is one of the things `state` says
	runtime_changed(wm);
	// ...and a rule that says `inhibit_idle focus` goes with it: the session's
	// clock is asked again now, and not when its next timer fires
	idle_sync(wm);
}

void wm_set_focus(struct wm *wm, int id) {
	focus_set(wm, id, true);
}

/* Sloppy focus' one entry: the window under the pointer takes the keyboard and
 * keeps its place in the stack */
void wm_hover_focus(struct wm *wm, int id) {
	focus_set(wm, id, false);
}

/* The keys are delivered by the seat to the surface that has the focus, so the
 * focus moving means telling the seat where it went (and with which keyboard
 * state, or a client receives the keys and not the modifiers). */
void seat_focus_surface(struct wm *wm, struct wlr_surface *surface) {
	if (surface == NULL) {
		wlr_seat_keyboard_notify_clear_focus(wm->seat);
		return;
	}
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(wm->seat);
	// The held keys and the modifiers travel with the focus; with no keyboard
	// there is nothing held, and the focus still moves — that is where a key the
	// channel sends (`key_send`) goes, and the fixture has no keyboard
	wlr_seat_keyboard_notify_enter(wm->seat, surface,
		keyboard != NULL ? keyboard->keycodes : NULL,
		keyboard != NULL ? keyboard->num_keycodes : 0,
		keyboard != NULL ? &keyboard->modifiers : NULL);
}

void seat_set_focus_keyboard(struct wm *wm, struct client *client) {
	seat_focus_surface(wm, client != NULL ? client_surface(client) : NULL);
}

/* The theme's arrow back on the pointer, when the image on it is one a client
 * set. A client is allowed to hide the pointer — a game draws its own crosshair
 * and asks for no system one — but it is not the desktop's to hide: the pointer
 * is what a person uses to find the screen, and it has to be drawn again the
 * moment it leaves the surface that asked. Without this, moving to a workspace
 * with no windows behind a client that hid the pointer leaves a pointer that is
 * not drawn at all, and nothing there asks for it back: the empty desktop has no
 * surface to enter, so the image a client set is the last one the pointer ever
 * got. The answer is the theme's `default`, the same one the resize band
 * returns to */
static void cursor_restore(struct wm *wm) {
	if (!wm->cursor_client_image || wm->pointer_edges != 0) {
		// Not a client's image to take back, or a shape of ours that is the
		// answer where the pointer is
		return;
	}
	wm->cursor_client_image = false;
	wlr_log(WLR_DEBUG, "wet: cursor image: the theme's again, with no "
		"client under the pointer");
	// The fixture has no cursor to draw on (`cursor_shape.c` says the same about
	// the theme), but the answer is the one a session gives
	if (wm->cursor != NULL && wm->cursor_mgr != NULL) {
		wlr_xcursor_manager_load(wm->cursor_mgr, 1);
		wlr_cursor_set_xcursor(wm->cursor, wm->cursor_mgr, "default");
	}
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
	if (wm->lock != NULL) {
		// The lock's surface is the only thing under the pointer. Nothing of
		// ours runs on the way: no hover, no sloppy focus, no edge of a float,
		// and no drag — `pointer_button()` dropped the one in progress
		struct wlr_surface *lock_surface = lock_surface_at(wm, lx, ly, &sx, &sy);
		wm->pointer_client = 0;
		wm->pointer_layer = 0;
		wm->pointer_on_surface = lock_surface != NULL;
		if (lock_surface == NULL) {
			wlr_seat_pointer_clear_focus(wm->seat);
			return;
		}
		wlr_seat_pointer_notify_enter(wm->seat, lock_surface, sx, sy);
		wlr_seat_pointer_notify_motion(wm->seat, time_msec, sx, sy);
		return;
	}
	struct client *client = client_at(wm, lx, ly, &surface, &sx, &sy);
	wm->pointer_client = client != NULL ? client->id : 0;
	struct layer_surface *layer_surface = NULL;
	if (surface == NULL) {
		// Not a window's surface: a panel, a notification or a launcher takes
		// the pointer the way a window does, and without this a menu over the
		// screen is a picture nothing can click
		surface = layer_surface_at(wm, lx, ly, &sx, &sy, &layer_surface);
	}
	if (surface == NULL) {
		// ...and an X11 menu is the other picture: an override-redirect window is
		// not a client, so it is in neither list above, and a menu lying over its
		// terminal leaves the point under it a point no surface hears about
		surface = x11_unmanaged_surface_at(wm, lx, ly, &sx, &sy);
	}
	wm->pointer_layer = layer_surface != NULL ? layer_surface->id : 0;
	wm->pointer_on_surface = surface != NULL;
	pointer_edges_update(wm, lx, ly);
	titlebar_hover_update(wm, lx, ly);
	// The infobar's cells say the application and not the window: a pointer
	// that rests on one asks for the whole title
	infobar_hover(wm, lx, ly);
	// A menu over the screen takes the pointer the way it takes the presses: the
	// row under it is the row a press would run, so it is the row with the band
	menu_hover(wm, lx, ly);
	// Sloppy focus: the window under the pointer takes the keyboard without a
	// click, and without coming to the top. What is not a window keeps its own
	// answer: a menu or a panel gives the keys nowhere else (`focus_layer`), the
	// bar above a float is a frame this WM draws and not the window under the
	// pointer, and an X11 menu is no client at all — `client` is NULL for all of
	// them. A drag never reads any of this, because it turned back above
	if (wm->sloppy_focus && client != NULL && client->mapped
			&& client->id != wm->focused && wm->focus_layer == NULL) {
		struct client *framed = NULL;
		if (titlebar_at(wm, lx, ly, &framed) == TITLEBAR_PART_NONE) {
			wm_hover_focus(wm, client->id);
			// The walk is the keyboard's, and the pointer has just moved the
			// keyboard: the next `walk` starts from the window it landed on
			wm->walk_anchor = 0;
		}
	}

	if (surface == NULL) {
		cursor_restore(wm);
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
	struct wlr_surface *window = client_surface(client);
	geo->width = window->current.width;
	geo->height = window->current.height;
	return client;
}

static struct output *place_output(struct wm *wm, struct client *client);

/* The box the edge nearest the pointer gives: the half of the usable area on
 * that side, or the quarter when the pointer is near two edges. False when it is
 * near none, which is the drag that snaps nowhere. */
static bool snap_target(struct wm *wm, struct client *client,
		struct wlr_box *box) {
	// The screen the pointer is on, not the one the window's corner is still
	// on: a drag that goes to the other screen is a drag near an edge of *that*
	// one, and the window must not snap back to the screen it came from
	struct output *output = place_output(wm, client);
	if (output == NULL || wm->snap <= 0) {
		return false;
	}
	struct wlr_box area = output->usable;
	if (area.width <= 0 || area.height <= 0) {
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &area);
	}
	if (area.width <= 0 || area.height <= 0) {
		return false;
	}
	bool left = wm->pointer_x < area.x + wm->snap;
	bool right = wm->pointer_x >= area.x + area.width - wm->snap;
	bool top = wm->pointer_y < area.y + wm->snap;
	bool bottom = wm->pointer_y >= area.y + area.height - wm->snap;
	if (!left && !right && !top && !bottom) {
		return false;
	}
	int width = (left || right) ? area.width / 2 : area.width;
	int height = (top || bottom) ? area.height / 2 : area.height;
	*box = (struct wlr_box){
		.x = right ? area.x + area.width - width : area.x,
		.y = bottom ? area.y + area.height - height : area.y,
		.width = width,
		.height = height,
	};
	return true;
}

/* A box brought onto the output: the box a snap gives back is where the drag
 * started from, and the drag that snapped the window went past an edge — so
 * that corner can be outside every screen, and the window handed back there is
 * one nobody can reach. The frame is pulled inside the usable area, the way
 * place_client() does it for a window that is placed rather than dragged. */
static void snap_box_into_output(struct wm *wm, struct client *client,
		struct wlr_box *box) {
	struct output *output = place_output(wm, client);
	if (output == NULL) {
		return;
	}
	struct wlr_box area = output->usable;
	if (area.width <= 0 || area.height <= 0) {
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output,
			&area);
	}
	if (area.width <= 0 || area.height <= 0) {
		return;
	}
	int border = client_border(client);
	int title = client_titlebar(client);
	int width = box->width + 2 * border;
	int height = box->height + 2 * border + title;
	int x = box->x - border;
	int y = box->y - border - title;
	if (x + width > area.x + area.width) {
		x = area.x + area.width - width;
	}
	if (y + height > area.y + area.height) {
		y = area.y + area.height - height;
	}
	if (x < area.x) {
		x = area.x;
	}
	if (y < area.y) {
		y = area.y;
	}
	box->x = x + border;
	box->y = y + border + title;
}

/* The drag is over: a floating window released near an edge covers that half,
 * and remembers the box a later drag gives back. The window is configured to the
 * size inside the box minus the border, as every other placement does, so the
 * frame stays on screen. */
static void snap_finish(struct wm *wm, struct client *client) {
	struct wlr_box box = {0};
	if (client == NULL || client->group == NULL || !client->floating
			|| client->state != WINDOW_NORMAL
			|| !snap_target(wm, client, &box)) {
		return;
	}
	int border = client_border(client);
	int title = client_titlebar(client);
	int width = box.width - 2 * border;
	int height = box.height - 2 * border - title;
	if (width < 1 || height < 1) {
		return;
	}
	struct wlr_surface *surface = client_surface(client);
	client->snap_box = (struct wlr_box){ .x = client->group->node.x,
		.y = client->group->node.y, .width = surface->current.width,
		.height = surface->current.height };
	client->snapped = true;
	client_set_position(client, box.x + border, box.y + border + title);
	client_set_size(client, width, height);
	if (wm->wm_mode) {
		wlr_log(WLR_DEBUG, "wet: client %d snapped to %d,%d %dx%d",
			client->id, box.x, box.y, box.width, box.height);
	}
}

/* A snapped window comes back to the size it had before the snap, and where the
 * pointer is: the corner it had is the one the drag that snapped it went past,
 * so putting it back there hands back a window the pointer is not on. The
 * pointer keeps the share of the window it has — a fifth in from the left, say —
 * so the window comes back around it instead of jumping. The box is then pulled
 * onto the output, because the share of a window dragged past an edge can still
 * be off screen. */
static void snap_release(struct wm *wm, struct client *client) {
	if (client == NULL || !client->snapped) {
		return;
	}
	client->snapped = false;
	struct wlr_surface *surface = client_surface(client);
	int x = client->group->node.x;
	int y = client->group->node.y;
	int width = surface->current.width;
	int height = surface->current.height;
	int restored_x = client->snap_box.x;
	int restored_y = client->snap_box.y;
	if (width > 0 && height > 0) {
		double share_x = (wm->pointer_x - x) / (double)width;
		double share_y = (wm->pointer_y - y) / (double)height;
		share_x = share_x < 0 ? 0 : (share_x > 1 ? 1 : share_x);
		share_y = share_y < 0 ? 0 : (share_y > 1 ? 1 : share_y);
		restored_x = (int)(wm->pointer_x - share_x * client->snap_box.width);
		restored_y = (int)(wm->pointer_y - share_y * client->snap_box.height);
	}
	struct wlr_box box = { .x = restored_x, .y = restored_y,
		.width = client->snap_box.width, .height = client->snap_box.height };
	snap_box_into_output(wm, client, &box);
	client_set_position(client, box.x, box.y);
	client_set_size(client, box.width, box.height);
}

/* The drag itself, once the window and the box it started from are known: the
 * title bar's press and the key's grab are the same drag, and they only find the
 * window in two different ways. */
static void start_drag(struct wm *wm, struct client *client, struct wlr_box geo,
		enum cursor_mode mode, uint32_t button, bool left, bool top) {
	client->floating = true;
	// It is out of the layout from this press on, so it is not tiled any more:
	// the same tell as Super+f, and the configure that next resizes it says so
	client_set_tiled(client, false);
	// ...and the layout is the tiled windows', so the one that just stopped
	// being tiled takes its gap with it: without this the neighbours keep the
	// boxes they had around it, and the window keeps the frame a tiled one had —
	// the press that makes it a float is the press that has to rearrange, because
	// the drag that follows moves only this window
	arrange(wm);
	// A snapped window is dragged as the floating window it was: it comes back to
	// the size it had, around the pointer, and the drag starts from there
	if (client->snapped) {
		snap_release(wm, client);
		geo = (struct wlr_box){ .x = client->group->node.x,
			.y = client->group->node.y, .width = client->snap_box.width,
			.height = client->snap_box.height };
	}
	// The press is what makes the window a float, and the decorations say what it
	// is: the bar `titlebar = float` gives a floating window is built here, the
	// way the float key builds it. Waiting for a resize instead is waiting for a
	// drag that may not resize anything, and the window is dragged bare
	client_apply_effects(client);
	wm->grabbed = client;
	wm->grab_geo = geo;
	wm->grab_x = (int)wm->pointer_x;
	wm->grab_y = (int)wm->pointer_y;
	wm->cursor_mode = mode;
	// The edges the grab is near move, the opposite ones stay where they are:
	// grabbing the left half drags the left edge, and the band around the
	// window names its edge outright
	wm->grab_left = left;
	wm->grab_top = top;
	// A move is the window thrown: the wobble starts at the press and the
	// release lets the springs settle it. A resize gets a model too, pinned
	// until the pointer moves an edge
	if (mode == CURSOR_MOVE || mode == CURSOR_RESIZE) {
		warp_begin(wm, client, wm->pointer_x, wm->pointer_y);
		weld_drag_begin(wm);
	}
	wlr_log(WLR_DEBUG, "wet: client %d %s from %d,%d (%u)", client->id,
		mode == CURSOR_MOVE ? "moving" : "resizing", wm->grab_x, wm->grab_y,
		button);
}

/* Whether the layout is drawing this window in a tile right now: mapped, on the
 * workspace on screen, not minimized, not waiting for a title, not a float of
 * its own, and on a workspace that is not laid out floating — where every window
 * is one whether its own flag says so or not. The two drags that belong to the
 * layout — the reorder and the split — are asked of this and not of the window's
 * flags alone. */
static bool tile_normal(struct wm *wm, struct client *client) {
	return client->mapped && !client->floating && !client->rules_wait
		&& client->state == WINDOW_NORMAL && client_visible(wm, client)
		&& wm->workspaces[client->workspace - 1].layout != LAYOUT_FLOAT;
}

/* Whether the drag being started is a floating window's: the file's
 * `drag_float_mod` held with `mod`. It is the one gesture that takes a window
 * out of the layout; without it a drag on a tile is the layout's own. */
static bool float_drag_held(struct wm *wm) {
	uint32_t want = wm->drag_float_mod;
	return want != 0 && (wm->held_mods & want) == want;
}

/* The tiled window whose box holds the point: the layout's own geometry and not
 * a hit test of the scene, because by the time this is asked the dragged window
 * is a float sitting under the pointer — the scene would answer with the window
 * being dropped and never with the tile it is dropped on. */
static struct client *tile_at(struct wm *wm, struct output *output, double lx,
		double ly, struct wlr_box *geo) {
	struct client *found = NULL;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (!tile_normal(wm, client)
				|| output_of_client(wm, client) != output) {
			continue;
		}
		// The box the layout gave it, and not the surface's: the press
		// rearranged the tiles, and a client that has not acked its new size
		// yet still has the old one in the buffer
		struct wlr_box box = drawn_box(client);
		if (box.width <= 0 || box.height <= 0
				|| lx < box.x || lx >= box.x + box.width
				|| ly < box.y || ly >= box.y + box.height) {
			continue;
		}
		// The last one in the list is the one drawn on top of the others
		found = client;
		*geo = box;
	}
	return found;
}

/* The end of a drag that reordered the tiles: the window is the layout's again,
 * in the place the pointer was let go of. The tiled window under the pointer is
 * the neighbour it goes before or after — by the half of its box the pointer is
 * in, which for a tile or a deck is the half above or below — and with nothing
 * under it the window takes a free place in the master column when there is one
 * and goes to the end of the list otherwise. That is `mwc`'s rule, and it is the
 * one a drop needs: a press already made the layout take the room, so a release
 * that did nothing would look like the layout opening the hole for nothing.
 *
 * The list *is* the layout's order — `tile` hands the first `nmaster` windows
 * the master column — so inserting before a window is taking its place, in every
 * layout at once and with nothing per-layout to write. */
static void reorder_finish(struct wm *wm, struct client *client) {
	if (client == NULL || !client->mapped) {
		return;
	}
	struct wlr_box geo = {0};
	struct output *output = place_output(wm, client);
	struct client *under = tile_at(wm, output, wm->pointer_x, wm->pointer_y,
		&geo);

	// The layout's again before the list is read: what is tiled is what the
	// counts below ask, and this window is a float for as long as the drag
	// lasts
	client->floating = false;
	client->reordering = false;
	client->snapped = false;
	client_set_tiled(client, true);

	if (under != NULL) {
		bool before = wm->pointer_y < geo.y + geo.height / 2;
		wl_list_remove(&client->link);
		wl_list_insert(before ? under->link.prev : &under->link,
			&client->link);
	} else {
		int tiled = 0;
		struct client *other;
		wl_list_for_each(other, &wm->clients, link) {
			if (other != client && tile_normal(wm, other)
					&& output_of_client(wm, other) == output) {
				tiled++;
			}
		}
		wl_list_remove(&client->link);
		if (tiled < current_workspace(wm)->nmaster) {
			// The head of the list is the master column, and a place there
			// is what a window dropped on nothing takes
			wl_list_insert(&wm->clients, &client->link);
		} else {
			wl_list_insert(wm->clients.prev, &client->link);
		}
	}
	arrange(wm);
	client_apply_effects(client);
}

/* Whether a window is one `alt` and the right button moves the split of: a
 * tiled window in a layout that has a line to move. `tile` and `deck` draw the
 * master column at `mfact` and the rest beside it; `grid` and `monocle` have no
 * such line, so a press on their windows leaves them where the layout put them
 * rather than taking them out of it, which is the surprise this answers */
static bool split_draggable(struct wm *wm, struct client *client) {
	if (!tile_normal(wm, client)) {
		return false;
	}
	enum layout layout = current_workspace(wm)->layout;
	return layout == LAYOUT_TILE || layout == LAYOUT_DECK;
}

/* The split, under the pointer: the fraction of the layout's width the master
 * column takes, clamped where `setmfact()` clamps it — a column of nothing is a
 * window nobody can see, and all of it leaves the stack no width at all */
static void split_motion(struct wm *wm, double lx) {
	struct output *output = output_of_client(wm, wm->grabbed);
	if (output == NULL) {
		return;
	}
	struct wlr_box box = layout_box(wm, output);
	if (box.width <= 0) {
		return;
	}
	float mfact = (float)((lx - box.x) / box.width);
	if (mfact < 0.10f) {
		mfact = 0.10f;
	}
	if (mfact > 0.90f) {
		mfact = 0.90f;
	}
	struct workspace *workspace = current_workspace(wm);
	if (mfact == workspace->mfact) {
		return;
	}
	workspace->mfact = mfact;
	arrange(wm);
}

void begin_drag(struct wm *wm, enum cursor_mode mode, uint32_t button) {
	struct wlr_box geo;
	struct client *client = grabbable_at(wm, wm->pointer_x, wm->pointer_y,
		&geo);
	if (client == NULL || geo.width <= 0 || geo.height <= 0) {
		return;
	}
	wm->reorder = false;
	// A tiled window is the layout's: `mod` on its own reorders the tiles, or
	// moves the split, and only `drag_float_mod` held with it takes the window
	// out as a float — which is the picture the other two are not
	if (!float_drag_held(wm) && tile_normal(wm, client)) {
		// A tiled window is resized by the layout, not by its own edges: the
		// press asks for the split, and the window stays in its tile
		if (mode == CURSOR_RESIZE) {
			if (split_draggable(wm, client)) {
				wm->grabbed = client;
				wm->cursor_mode = CURSOR_MFACT;
				wlr_log(WLR_DEBUG, "wet: client %d moving the split"
					" (%u)", client->id, button);
			}
			return;
		}
		// The layout's own drag: the window is lifted out for the length of
		// it, the same picture a float drag has, and the release puts it back
		// into the tiling order where it was dropped. Not a float, though: the
		// flag on the window is what the decorations ask, before the drag
		// makes it a float for the length of the gesture
		wm->reorder = true;
		client->reordering = true;
		start_drag(wm, client, geo, mode, button, false, false);
		return;
	}
	bool left = mode == CURSOR_RESIZE
		&& wm->pointer_x < geo.x + geo.width / 2;
	bool top = mode == CURSOR_RESIZE
		&& wm->pointer_y < geo.y + geo.height / 2;
	start_drag(wm, client, geo, mode, button, left, top);
}

/* The band around a floating window's edge that resizes it without a key: the
 * border and a few pixels inside the window, which is the quiet place GNOME and
 * Ubuntu put it. Only a float has one — a tiled window is resized by the layout —
 * and the top edge is left out when the bar is there, because that edge is the
 * bar and the bar is a drag. The bits are 1 left, 2 right, 4 top, 8 bottom. */
#define RESIZE_ZONE 8
static uint32_t resize_edges_at(struct wm *wm, struct client *client,
		double lx, double ly) {
	if (client == NULL || !client->floating || !client->mapped
			|| client->state != WINDOW_NORMAL) {
		return 0;
	}
	int gx, gy;
	if (!wlr_scene_node_coords(&client->group->node, &gx, &gy)) {
		return 0;
	}
	struct wlr_box frame = client_frame_box(client);
	frame.x += gx;
	frame.y += gy;
	int border = client_border(client);
	int title = client_titlebar(client);
	if (lx < frame.x - border || ly < frame.y - border
			|| lx >= frame.x + frame.width + border
			|| ly >= frame.y + frame.height + border) {
		return 0;
	}
	uint32_t edges = 0;
	if (lx < frame.x + RESIZE_ZONE) {
		edges |= 1;
	}
	if (lx >= frame.x + frame.width - RESIZE_ZONE) {
		edges |= 2;
	}
	if (title == 0 && ly < frame.y + RESIZE_ZONE) {
		edges |= 4;
	}
	if (ly >= frame.y + frame.height - RESIZE_ZONE) {
		edges |= 8;
	}
	return edges;
}

/* The shape the pointer takes in that band: an arrow for each side, a corner for
 * two of them at once. The names are the theme's, so a cursor theme draws its
 * own, and nothing here depends on one being installed. */
static const char *resize_cursor(uint32_t edges) {
	switch (edges) {
	case 1: return "w-resize";
	case 2: return "e-resize";
	case 4: return "n-resize";
	case 5: return "nw-resize";
	case 6: return "ne-resize";
	case 8: return "s-resize";
	case 9: return "sw-resize";
	case 10: return "se-resize";
	default: return NULL;
	}
}

/* The window under the pointer, whether the pointer is over its surface, its
 * ring, its bar or one of its popups: the group is what says which window it
 * belongs to, and every node of a window is in its group. */
static struct client *window_at(struct wm *wm, double lx, double ly) {
	struct wlr_scene_node *node = wlr_scene_node_at(&wm->scene->tree.node, lx,
		ly, NULL, NULL);
	return node != NULL ? client_group_at(wm, node) : NULL;
}

/* The band follows the pointer: the shape changes as it enters one, and back to
 * the theme's arrow when it leaves. A shape a client asked for is left alone
 * everywhere else — a text cursor in a terminal is not the bar's business */
static void pointer_edges_update(struct wm *wm, double lx, double ly) {
	uint32_t edges = 0;
	if (wm->cursor_mode == CURSOR_PASSTHROUGH) {
		struct client *client = window_at(wm, lx, ly);
		struct client *bar = NULL;
		if (titlebar_at(wm, lx, ly, &bar) == TITLEBAR_PART_NONE) {
			edges = resize_edges_at(wm, client, lx, ly);
		}
	}
	if (edges == wm->pointer_edges) {
		return;
	}
	wm->pointer_edges = edges;
	if (wm->cursor == NULL || wm->cursor_mgr == NULL) {
		return;
	}
	const char *name = edges != 0 ? resize_cursor(edges) : "default";
	if (name == NULL) {
		name = "default";
	}
	wlr_xcursor_manager_load(wm->cursor_mgr, 1);
	wlr_cursor_set_xcursor(wm->cursor, wm->cursor_mgr, name);
	wm->cursor_client_image = false;
}

/* A button press or release from any source. The one rule here is click to
 * focus: the press goes to the window under the pointer and that window takes
 * the focus, its own decoration included — unless Super is held, which is the
 * compositor's own drag and not the client's press. */
void pointer_button(struct wm *wm, uint32_t time_msec, uint32_t button,
		enum wl_pointer_button_state state) {
	// Any button at all is somebody using the session, which is what an idle
	// notification's clock has to hear about
	idle_activity(wm);
	wlr_log(WLR_DEBUG, "wet: button %u %s at %.0f,%.0f over client %d",
		button, state == WL_POINTER_BUTTON_STATE_PRESSED ? "down" : "up",
		wm->pointer_x, wm->pointer_y, wm->pointer_client);
	if (wm->lock != NULL) {
		// The button is the lock surface's and nothing else is: no drag, no
		// title bar, no bar, no focus — the pointer focus was set by the motion
		wlr_seat_pointer_notify_button(wm->seat, time_msec, button, state);
		return;
	}
	if (state == WL_POINTER_BUTTON_STATE_RELEASED) {
		if (wm->cursor_mode != CURSOR_PASSTHROUGH) {
			// The layout's drag is over, whatever the release finds: the flag
			// is the decorations', and a lift that ends early would leave the
			// window without a bar for the rest of its life
			if (wm->grabbed != NULL) {
				wm->grabbed->reordering = false;
			}
			// Where a move ends is where a snap can happen, or where a tile
			// goes back into the layout; a resize keeps the edges the drag
			// gave it, and its springs settle the edges that moved
			if (wm->cursor_mode == CURSOR_MOVE
					|| wm->cursor_mode == CURSOR_RESIZE) {
				warp_release(wm);
			}
			if (wm->cursor_mode == CURSOR_MOVE) {
				if (wm->reorder) {
					reorder_finish(wm, wm->grabbed);
				} else {
					snap_finish(wm, wm->grabbed);
				}
			}
			wm->reorder = false;
			wm->cursor_mode = CURSOR_PASSTHROUGH;
			wm->grabbed = NULL;
			return;
		}
	} else if (wm->mod_held || float_drag_held(wm)) {
		// One branch for both chords: `begin_drag()` is what says which gesture
		// the window is on the other side of
		if (button == BTN_LEFT) {
			begin_drag(wm, CURSOR_MOVE, button);
			return;
		} else if (button == BTN_RIGHT) {
			begin_drag(wm, CURSOR_RESIZE, button);
			return;
		}
	} else if (state == WL_POINTER_BUTTON_STATE_PRESSED
			&& button == BTN_LEFT) {
		// The title of a cell is the pointer's, not a press's: a press is a
		// new intent, and the popup goes first without taking the press
		infobar_tip_hide(wm);
		// The menu is above everything the rest of these are: a press on a row
		// runs it, and a press anywhere else puts the plate away. The signpost
		// of a session with no config sits under the menu: a click on its own
		// plate takes it off every screen, and one elsewhere is not its own
		if (menu_click(wm, wm->pointer_x, wm->pointer_y)) {
			return;
		}
		if (welcome_click(wm, wm->pointer_x, wm->pointer_y)) {
			return;
		}
		// The calendar is above everything while it is up: every press is the
		// popup's, inside it does nothing and outside it puts it away
		if (calendar_click(wm, wm->pointer_x, wm->pointer_y)) {
			return;
		}
		// ...and the notification list is above everything the same way, in
		// the other popup position
		if (history_click(wm, wm->pointer_x, wm->pointer_y)) {
			return;
		}
		// The plate is above everything and is not a client's surface: a click
		// that lands on it is the notification's, and nothing under it hears the
		// press
		if (notify_click(wm, wm->pointer_x, wm->pointer_y)) {
			return;
		}
		// The launcher bar is the other thing of ours above the windows: a
		// press on an icon starts it, and a press on the plate is the bar's
		// and not the window under it
		if (bar_click(wm, wm->pointer_x, wm->pointer_y)) {
			return;
		}
		// The infobar's dots are the workspaces: a press there selects one
		if (infobar_click(wm, wm->pointer_x, wm->pointer_y)) {
			return;
		}
		// The decorations a person presses without a key: the bar (drag, the
		// two buttons, a double click that fills the screen or empties it) and
		// the band around a float. The bar first, because it is above the band
		struct client *bar = NULL;
		enum titlebar_part part = titlebar_at(wm, wm->pointer_x,
			wm->pointer_y, &bar);
		if (part != TITLEBAR_PART_NONE && bar != NULL) {
			wm_set_focus(wm, bar->id);
			if (part == TITLEBAR_PART_CLOSE) {
				client_send_close(bar);
				return;
			}
			// The icon at the bar's left end pins the window to the infobar:
			// its cell stays on every workspace and a press on it shows the
			// window again
			if (part == TITLEBAR_PART_STICKY) {
				wm->titlebar_click_client = 0;
				client_set_sticky(wm, bar, !bar->sticky);
				return;
			}
			// The max button and a double click say the same thing, and the
			// bar stays on screen when maximized: the click that filled it is
			// also what empties it again. A press on a button is not half of a
			// double click — it does its own thing and forgets the previous
			// press, so a click on max followed by a drag on the strip is a drag
			if (part == TITLEBAR_PART_MAX) {
				wm->titlebar_click_client = 0;
				client_set_state(wm, bar,
					bar->state == WINDOW_MAXIMIZED ? WINDOW_NORMAL
						: WINDOW_MAXIMIZED);
				return;
			}
			// The minimize button is the infobar's cell asked from the other
			// end: the window leaves the screen and the bar keeps a cell that
			// brings it back. A tiled window is the layout's and stays, which
			// `client_set_minimized()` says in the log
			if (part == TITLEBAR_PART_MINIMIZE) {
				wm->titlebar_click_client = 0;
				// The button is only drawn when this would work
				// (`client_can_minimize()`), so nothing is refused here
				client_set_minimized(wm, bar, true);
				return;
			}
			bool twice = wm->titlebar_click_client == bar->id
				&& time_msec - wm->titlebar_click_time < 400;
			// The pair is spent once it fires: the next press is a first press
			wm->titlebar_click_client = twice ? 0 : bar->id;
			wm->titlebar_click_time = twice ? 0 : time_msec;
			if (twice) {
				client_set_state(wm, bar,
					bar->state == WINDOW_MAXIMIZED ? WINDOW_NORMAL
						: WINDOW_MAXIMIZED);
				return;
			}
			// The drag starts from the window's own box, which the bar is
			// above rather than in
			struct wlr_box geo;
			int gx, gy;
			if (wlr_scene_node_coords(&bar->group->node, &gx, &gy)) {
				struct wlr_surface *surface = client_surface(bar);
				geo = (struct wlr_box){ .x = gx, .y = gy,
					.width = surface->current.width,
					.height = surface->current.height };
				start_drag(wm, bar, geo, CURSOR_MOVE, button, false,
					false);
			}
			return;
		}
		struct client *edge_client = window_at(wm, wm->pointer_x,
			wm->pointer_y);
		uint32_t edges = resize_edges_at(wm, edge_client, wm->pointer_x,
			wm->pointer_y);
		if (edge_client != NULL && edges != 0) {
			wm_set_focus(wm, edge_client->id);
			struct wlr_box geo;
			int gx, gy;
			if (wlr_scene_node_coords(&edge_client->group->node, &gx,
					&gy)) {
				struct wlr_surface *surface = client_surface(edge_client);
				geo = (struct wlr_box){ .x = gx, .y = gy,
					.width = surface->current.width,
					.height = surface->current.height };
				start_drag(wm, edge_client, geo, CURSOR_RESIZE, button,
					(edges & 1) != 0, (edges & 4) != 0);
			}
			return;
		}
	}
	if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
		if (wm->pointer_client != 0) {
			wm_set_focus(wm, wm->pointer_client);
		} else if (wm->pointer_layer != 0) {
			// A click on a surface that asked to be focused (on-demand is what
			// a panel uses, exclusive what a launcher does): the keyboard goes
			// there, so the typing that follows is the menu's
			struct layer_surface *layer_surface =
				find_layer_surface(wm, wm->pointer_layer);
			if (layer_surface != NULL && layer_surface->mapped
					&& layer_surface->layer_surface->current
						.keyboard_interactive
					!= ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE) {
				layer_set_focus(wm, layer_surface);
			}
		}
	}
	wlr_seat_pointer_notify_button(wm->seat, time_msec, button, state);
}

/* The window as a person sees it on screen: the content box the drag moves,
 * the border around it and the bar above it. The snap catches the edge a person
 * aims at, and every side of the window is that edge. */
static struct wlr_box snap_frame_box(struct client *client,
		struct wlr_box content) {
	int border = client_border(client);
	int title = client_titlebar(client);
	return (struct wlr_box){
		.x = content.x - border,
		.y = content.y - border - title,
		.width = content.width + 2 * border,
		.height = content.height + 2 * border + title,
	};
}

static struct wlr_box snap_client_frame(struct client *client) {
	return snap_frame_box(client, drawn_box(client));
}

/* The seam between two frame boxes that touch: the longest shared piece of
 * their edges. The work area is not a window, so a snap to the screen edge has
 * no seam and no weld. */
static bool snap_contact(struct wm *wm, struct client *client,
		struct wlr_box frame, struct output *output,
		struct weld_contact *contact) {
	bool found = false;
	int best = 0;
	struct client *other;
	wl_list_for_each(other, &wm->clients, link) {
		if (other == client || !client_visible(wm, other)
				|| other->state == WINDOW_FULLSCREEN
				|| output_of_client(wm, other) != output) {
			continue;
		}
		struct wlr_box t = snap_client_frame(other);
		int right = t.x + t.width;
		int bottom = t.y + t.height;
		if (frame.x == right || frame.x + frame.width == t.x) {
			int a = frame.y > t.y ? frame.y : t.y;
			int b = frame.y + frame.height < bottom
				? frame.y + frame.height : bottom;
			if (b > a && b - a > best) {
				best = b - a;
				*contact = (struct weld_contact){
					.valid = true,
					.vertical = true,
					.line = frame.x == right ? right : t.x,
					.start = a,
					.end = b,
					.client_id = client->id,
					.other_id = other->id,
				};
				found = true;
			}
		}
		if (frame.y == bottom || frame.y + frame.height == t.y) {
			int a = frame.x > t.x ? frame.x : t.x;
			int b = frame.x + frame.width < right
				? frame.x + frame.width : right;
			if (b > a && b - a > best) {
				best = b - a;
				*contact = (struct weld_contact){
					.valid = true,
					.vertical = false,
					.line = frame.y == bottom ? bottom : t.y,
					.start = a,
					.end = b,
					.client_id = client->id,
					.other_id = other->id,
				};
				found = true;
			}
		}
	}
	return found;
}

static bool snap_near(int edge, int target, int gap) {
	return gap > 0 && abs(edge - target) < gap;
}

static bool snap_overlap(int a0, int a1, int b0, int b1) {
	return a0 <= b1 && b0 <= a1;
}

/* The work area of the screen the pointer is on, the same one a release snap
 * asks about. */
static bool snap_work_area(struct wm *wm, struct client *client,
		struct wlr_box *area) {
	struct output *output = place_output(wm, client);
	if (output == NULL) {
		return false;
	}
	*area = output->usable;
	if (area->width <= 0 || area->height <= 0) {
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output,
			area);
	}
	return area->width > 0 && area->height > 0;
}

/* A floating window dragged while the button is still down: when one of its
 * frame edges comes within `snap_window` px of another window's edge or of the
 * work area's edge, it sticks there. Only a whole window (not a tile the layout
 * is lifting out for a reorder, and not a maximized one) snaps. */
static void snap_floating_move(struct wm *wm, struct client *client,
		int *x, int *y, int width, int height) {
	int gap = wm->snap_window;
	if (gap <= 0 || !client->floating || client->reordering
			|| client->state != WINDOW_NORMAL) {
		const struct weld_contact none = {0};
		weld_drag_contact(wm, &none);
		return;
	}
	struct output *output = place_output(wm, client);
	struct wlr_box frame = snap_frame_box(client,
		(struct wlr_box){ *x, *y, width, height });
	struct client *other;
	wl_list_for_each(other, &wm->clients, link) {
		if (other == client || !client_visible(wm, other)
				|| other->state == WINDOW_FULLSCREEN
				|| output_of_client(wm, other) != output) {
			continue;
		}
		struct wlr_box t = snap_client_frame(other);
		int right = t.x + t.width;
		int bottom = t.y + t.height;
		if (snap_overlap(frame.y, frame.y + frame.height, t.y, bottom)) {
			if (snap_near(frame.x, right, gap)) {
				frame.x = right;
			} else if (snap_near(frame.x + frame.width, t.x, gap)) {
				frame.x = t.x - frame.width;
			}
		}
		if (snap_overlap(frame.x, frame.x + frame.width, t.x, right)) {
			if (snap_near(frame.y, bottom, gap)) {
				frame.y = bottom;
			} else if (snap_near(frame.y + frame.height, t.y, gap)) {
				frame.y = t.y - frame.height;
			}
		}
		// A corner meets a corner: once one edge is flush, the other axis can
		// snap to the same window's end even where the boxes no longer overlap
		if (frame.x == right || frame.x + frame.width == t.x) {
			if (snap_near(frame.y, bottom, gap)) {
				frame.y = bottom;
			} else if (snap_near(frame.y + frame.height, t.y, gap)) {
				frame.y = t.y - frame.height;
			}
		}
		if (frame.y == bottom || frame.y + frame.height == t.y) {
			if (snap_near(frame.x, right, gap)) {
				frame.x = right;
			} else if (snap_near(frame.x + frame.width, t.x, gap)) {
				frame.x = t.x - frame.width;
			}
		}
	}
	struct wlr_box area;
	if (snap_work_area(wm, client, &area)) {
		if (snap_near(frame.x, area.x, gap)) {
			frame.x = area.x;
		} else if (snap_near(frame.x + frame.width, area.x + area.width, gap)) {
			frame.x = area.x + area.width - frame.width;
		}
		if (snap_near(frame.y, area.y, gap)) {
			frame.y = area.y;
		} else if (snap_near(frame.y + frame.height, area.y + area.height, gap)) {
			frame.y = area.y + area.height - frame.height;
		}
	}
	struct weld_contact contact = {0};
	snap_contact(wm, client, frame, output, &contact);
	weld_drag_contact(wm, &contact);
	int border = client_border(client);
	int title = client_titlebar(client);
	*x = frame.x + border;
	*y = frame.y + border + title;
}

/* The same for a resize, on the edges the drag is moving: the other sides stay
 * where the press left them, and only the edge under the pointer can stick. */
static void snap_floating_resize(struct wm *wm, struct client *client,
		int *x, int *y, int *width, int *height) {
	int gap = wm->snap_window;
	if (gap <= 0 || !client->floating || client->reordering
			|| client->state != WINDOW_NORMAL) {
		const struct weld_contact none = {0};
		weld_drag_contact(wm, &none);
		return;
	}
	int border = client_border(client);
	int title = client_titlebar(client);
	struct wlr_box frame = snap_frame_box(client, (struct wlr_box){
		.x = *x, .y = *y, .width = *width, .height = *height });
	int frame_right = frame.x + frame.width;
	int frame_bottom = frame.y + frame.height;
	bool left = wm->grab_left;
	bool top = wm->grab_top;

	struct output *output = place_output(wm, client);
	struct client *other;
	wl_list_for_each(other, &wm->clients, link) {
		if (other == client || !client_visible(wm, other)
				|| other->state == WINDOW_FULLSCREEN
				|| output_of_client(wm, other) != output) {
			continue;
		}
		struct wlr_box t = snap_client_frame(other);
		if (snap_overlap(frame.y, frame.y + frame.height, t.y,
				t.y + t.height)) {
			if (left && snap_near(frame.x, t.x + t.width, gap)) {
				frame.x = t.x + t.width;
				frame.width = frame_right - frame.x;
			} else if (!left && snap_near(frame_right, t.x, gap)) {
				frame.width = t.x - frame.x;
			}
		}
		if (snap_overlap(frame.x, frame.x + frame.width, t.x,
				t.x + t.width)) {
			if (top && snap_near(frame.y, t.y + t.height, gap)) {
				frame.y = t.y + t.height;
				frame.height = frame_bottom - frame.y;
			} else if (!top && snap_near(frame_bottom, t.y, gap)) {
				frame.height = t.y - frame.y;
			}
		}
	}
	struct wlr_box area;
	if (snap_work_area(wm, client, &area)) {
		if (left && snap_near(frame.x, area.x, gap)) {
			frame.x = area.x;
			frame.width = frame_right - frame.x;
		} else if (!left && snap_near(frame_right, area.x + area.width, gap)) {
			frame.width = area.x + area.width - frame.x;
		}
		if (top && snap_near(frame.y, area.y, gap)) {
			frame.y = area.y;
			frame.height = frame_bottom - frame.y;
		} else if (!top && snap_near(frame_bottom, area.y + area.height, gap)) {
			frame.height = area.y + area.height - frame.y;
		}
	}

		struct weld_contact contact = {0};
	snap_contact(wm, client, frame, output, &contact);
	weld_drag_contact(wm, &contact);
	int width2 = frame.width - 2 * border;
	int height2 = frame.height - 2 * border - title;
	if (width2 < 1 || height2 < 1) {
		return;
	}
	*x = frame.x + border;
	*y = frame.y + border + title;
	*width = width2;
	*height = height2;
}

/* The pointer moved, and a drag is on: the window follows it. A move puts the
 * group where the pointer is minus the distance the grab started at; a resize
 * changes the buffer by how far the pointer travelled, and moves the window's
 * origin when the edge that was grabbed is the left or the top one. */
void drag_motion(struct wm *wm, double lx, double ly) {
	struct client *client = wm->grabbed;
	if (client == NULL || client->group == NULL) {
		wm->cursor_mode = CURSOR_PASSTHROUGH;
		wm->reorder = false;
		if (client != NULL) {
			client->reordering = false;
		}
		return;
	}
	// The split a tiled window was resized with: the line follows the pointer,
	// and the window stays where the layout puts it
	if (wm->cursor_mode == CURSOR_MFACT) {
		split_motion(wm, lx);
		return;
	}

	int dx = (int)lx - wm->grab_x;
	int dy = (int)ly - wm->grab_y;

	if (wm->cursor_mode == CURSOR_MOVE) {
		int x = wm->grab_geo.x + dx;
		int y = wm->grab_geo.y + dy;
		snap_floating_move(wm, client, &x, &y, wm->grab_geo.width,
			wm->grab_geo.height);
		client_set_position(client, x, y);
		warp_motion(wm, client);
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
	int x = wm->grab_geo.x + (wm->grab_left ? dx : 0);
	int y = wm->grab_geo.y + (wm->grab_top ? dy : 0);
	snap_floating_resize(wm, client, &x, &y, &width, &height);
	// The place first: an X11 window is configured with both, and the configure
	// `client_set_position()` sends carries the size the window has now — the one
	// `client_set_size()` below asks for is the last word, and it carries the
	// place the scene just took
	client_set_position(client, x, y);
	client_set_size(client, width, height);
}

void handle_cursor_motion(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, cursor_motion);
	struct wlr_pointer_motion_event *event = data;
	idle_activity(wm);
	wlr_cursor_move(wm->cursor, &event->pointer->base, event->delta_x,
		event->delta_y);
	process_cursor_motion(wm, event->time_msec);
}

void handle_cursor_motion_absolute(struct wl_listener *listener,
		void *data) {
	struct wm *wm = wl_container_of(listener, wm, cursor_motion_absolute);
	struct wlr_pointer_motion_absolute_event *event = data;
	idle_activity(wm);
	wlr_cursor_warp_absolute(wm->cursor, &event->pointer->base, event->x,
		event->y);
	process_cursor_motion(wm, event->time_msec);
}

void handle_cursor_button(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, cursor_button);
	struct wlr_pointer_button_event *event = data;
	pointer_button(wm, event->time_msec, event->button, event->state);
}

/* A scroll, from any source: the deltas the file asks for, and — when it asks for
 * that too — the window under the pointer taking the focus the way a click gives
 * it. One function because the channel's `scroll` command and a real pointer
 * event have to obey the same rule, and because the rule is what a scenario
 * drives: a headless fixture has no wheel to turn. */
void seat_scroll(struct wm *wm, uint32_t time_msec,
		enum wl_pointer_axis orientation, double delta,
		int32_t delta_discrete, enum wl_pointer_axis_source source,
		enum wl_pointer_axis_relative_direction relative_direction) {
	// A locked session's wheel is the lock surface's: not the bar's, not a
	// workspace, not a focus. One multiplier still applies: it is the size of the
	// scroll and not a decision about who gets it
	if (wm->lock != NULL) {
		wlr_seat_pointer_notify_axis(wm->seat, time_msec, orientation,
			delta * wm->scroll_speed, (int32_t)(delta_discrete * wm->scroll_speed),
			source, relative_direction);
		return;
	}
	// A wheel over the infobar steps through the workspaces: the plate is the
	// bar's, so the window under it does not also see the turn
	if (infobar_scroll(wm, delta)) {
		return;
	}
	if (wm->focus_on_scroll && wm->cursor_mode == CURSOR_PASSTHROUGH) {
		double sx = 0, sy = 0, lx = 0, ly = 0;
		struct wlr_surface *surface = NULL;
		struct layer_surface *layer = NULL;
		struct client *client = client_at(wm, wm->pointer_x, wm->pointer_y,
			&surface, &sx, &sy);
		// A menu or a panel over the window is what the wheel is turned in: the
		// window behind it does not take the keyboard for that
		if (client != NULL && client->mapped && client->id != wm->focused
				&& layer_surface_at(wm, wm->pointer_x, wm->pointer_y, &lx, &ly,
					&layer) == NULL) {
			wm_set_focus(wm, client->id);
		}
	}
	// One multiplier on both halves of the event: the pixel delta and the wheel
	// notches a client counts, or a scaled scroll is a different distance in each
	double speed = wm->scroll_speed;
	wlr_seat_pointer_notify_axis(wm->seat, time_msec, orientation,
		delta * speed, (int32_t)(delta_discrete * speed), source,
		relative_direction);
}

void handle_cursor_axis(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, cursor_axis);
	struct wlr_pointer_axis_event *event = data;
	idle_activity(wm);
	seat_scroll(wm, event->time_msec, event->orientation, event->delta,
		event->delta_discrete, event->source, event->relative_direction);
}

void handle_cursor_frame(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, cursor_frame);
	wlr_seat_pointer_notify_frame(wm->seat);
}

/* The workspace on screen, which is the one whose layout, `mfact` and `nmaster`
 * the keys change and the one the layout places. Nothing keeps a copy anywhere
 * else, so what a workspace was left in is what it comes back to. */
struct workspace *current_workspace(struct wm *wm) {
	return &wm->workspaces[wm->workspace - 1];
}

/* Swap with the window used before this one — alt+tab's one press. The head of
 * the focus order is the window in front, so the second entry is the one the
 * user came from, and pressing the key again goes back: the order is walked, not
 * cycled through, because a walk over every window needs the key's release and
 * this compositor's keybinding layer does not see it yet. */
/* How far a workspace slides: the screen it slides across. The output of the
 * window that has the focus, and the first one when there is none — a switch with
 * the pointer between two screens has one answer, and it is the one being looked
 * at */
static int workspace_width(struct wm *wm) {
	struct client *focused = find_client(wm, wm->focused);
	struct output *output = focused != NULL ? output_of_client(wm, focused)
		: wl_container_of(wm->outputs.next, output, link);
	if (output != NULL && output->wlr_output != NULL) {
		return output->wlr_output->width;
	}
	return 0;
}

/* Super+<n>: show that workspace. The windows of the one on screen stop being
 * drawn, the ones of the new one start, and the focus goes to the window there
 * that was used most recently — or to nobody on an empty workspace.
 *
 * Pressing the digit of the workspace on screen goes back to the one before it,
 * which is dwl's view(): `alt+1` twice from the fourth workspace is the first
 * and then the fourth again. A toggle, because those two keys are the ones
 * people press to look at something and come back, and the alternative — the
 * key doing nothing — leaves them with no way back except the mouse or counting
 * digits. */
void workspace_switch(struct wm *wm, int index) {
	if (index < 1 || index > wm->workspace_count) {
		return;
	}
	if (index == wm->workspace) {
		index = wm->previous_workspace;
		if (index == wm->workspace) {
			// Nothing else has been shown yet, so there is nothing to go back to
			return;
		}
	}
	// A fade from an earlier switch is settled before this one starts, so the
	// two never share a window or a slot.
	workspace_fade_cancel(wm);
	const int from = wm->workspace;
	// Which way the screen moves: the numbers are the order, so a workspace
	// further along the keys comes in from the right and one behind it from the
	// left. Going back to the one before (`alt+1` twice) is the same picture
	// reversed, not the same picture again
	const int direction = index > from ? 1 : -1;
	int width = workspace_width(wm);

	struct client *client;
	// The windows coming back are stopped first: one that was still on its way
	// out when the key came back is a window whose node is a screen to the side,
	// and `arrange()` below reads that node to decide which screen a window is
	// on — so a fast round trip would hand the window to the screen it was
	// sliding towards. Stopping it puts it back in the box it is laid out in,
	// which is where the slide below starts from anyway
	wl_list_for_each(client, &wm->clients, link) {
		if (client->anim.running && client->workspace == index) {
			client_animation_stop(client);
		}
	}
	wl_list_for_each(client, &wm->clients, link) {
		// The windows of both workspaces stay in the scene: the ones that are
		// leaving slide out of it, and are taken out when they are off screen
		// (`client_animation_leave()`), not on the frame the switch happens.
		// A minimized window is nobody's: the cell in the bar is its only
		// picture until it comes back, and switching away and back is not
		// what brings it back — `client_set_minimized()` is. Without the
		// `!minimized` here the window is drawn again by a round trip and
		// nothing else knows it: no bar, no input, a picture of a window
		const bool shown = client->mapped && !client->minimized
			&& !client->rules_hidden
			&& (client->workspace == index || client->workspace == from);
		wlr_scene_node_set_enabled(&client->group->node, shown);
		if (!shown) {
			// Off the screen from here, and a window with no frame callback
			// does not draw: the configure it has in flight is an ack that
			// never comes, and the count would keep the next command waiting
			client_arrange_abandon(client);
		}
	}
	wm->previous_workspace = from;
	wm->workspace = index;
	// The cells are the minimized windows of the workspace on screen: the ones
	// that just left are not its any more, and the ones coming in bring theirs
	// back. Nothing else would say so — a cell list built only when a window is
	// minimized or restored is a list that outlives the workspace it was built
	// for
	infobar_taskbar(wm);
	// Seen: the critical message that was waiting for this workspace has been
	// read. The dots are placed below, with this one lit and no longer urgent
	wm->workspace_urgent[index - 1] = false;
	// The same for the windows that asked for the screen while they were away:
	// they are on it now, whether the focus lands on them or on another window
	// of theirs, so the bar's cell is not theirs to keep
	wl_list_for_each(client, &wm->clients, link) {
		if (client->workspace == index) {
			client_set_urgent(wm, client, false);
		}
	}
	wm_set_focus(wm, workspace_top(wm));
	// The windows that just came on screen are laid out now: the others' boxes
	// say nothing about theirs
	arrange(wm);

	if (wm->workspace_transition == WORKSPACE_FADE) {
		workspace_fade_begin(wm, from, index);
		} else {
		// ...and then the two columns: this is the one slide that is not a window
		// given a box but a screen given another one, so the incoming windows start
		// where they would be if the screen had slid over, and the outgoing ones end
		// there. `arrange()` above may have slid the incoming ones from wherever they
		// were — a window of another workspace has no meaningful old box — so the
		// slide is stopped first and started again from the side
		wl_list_for_each(client, &wm->clients, link) {
			if (!client->mapped || client->rules_hidden) {
				continue;
			}
			// One screen's width per window. `workspace_width()` is the focused
			// window's screen, and with two screens of different sizes it is the
			// wrong number for every window on the other one: a 1920 px slide on a
			// 1280 px screen is a window that leaves its own edge half a screen
			// early and comes back from further out than the screen is wide
			struct output *client_output = output_of_client(wm, client);
			int distance = client_output != NULL
					&& client_output->wlr_output != NULL
					? client_output->wlr_output->width : width;
			if (client->workspace == index) {
				// The box the layout just gave it, which is where the slide the
				// arrange started is heading: the node is back where the window came
				// from, and for a window sent over from another workspace that box
				// means nothing here — reading it would slide the window to the box
				// it had on the workspace it left, which is the whole tile of a
				// workspace it was alone on
				struct wlr_box box = client->anim.running
					? client->anim.to : drawn_box(client);
				struct wlr_box side = box;
				side.x += direction * distance;
				client_animation_start(client, side, box);
			} else if (client->workspace == from) {
				// This one is leaving, so nothing arranged it and the node is where
				// it is drawn: the box it slides out from is the box it has
				struct wlr_box box = drawn_box(client);
				struct wlr_box side = box;
				side.x -= direction * distance;
				client_animation_leave(client, box, side);
			}
		}
	}

	// The windows under the pointer are not the ones that were there: the
	// pointer's answer belongs to the workspace that just came on, and a slide
	// is not a motion. An empty workspace is the case that shows it — nothing
	// there answers for the pointer, so an image a client set on the workspace
	// before it is an image left on a screen with no client at all, and nothing
	// on this one asks for it back (`cursor_restore()`)
	process_cursor_motion_at(wm, wm->pointer_x, wm->pointer_y, 0);
	// The infobar's dots follow the screen, not the keyboard: the one that is lit
	// is the workspace that just came on
	infobar_workspaces(wm);
}

/* Super+Shift+<n>: send the focused window there. It leaves this workspace
 * entirely, so if it had the focus, the focus stays here with what is left. */
void workspace_move(struct wm *wm, struct client *client, int index) {
	if (client == NULL || index < 1 || index > wm->workspace_count
			|| index == client->workspace) {
		return;
	}
	bool was_focused = wm->focused == client->id;
	client->workspace = index;
	if (index != wm->workspace) {
		wlr_scene_node_set_enabled(&client->group->node, false);
		// Sent away is off the screen: see client_arrange_abandon()
		client_arrange_abandon(client);
	}
	if (was_focused) {
		wm_set_focus(wm, workspace_top(wm));
	}
	arrange(wm);
}

/* Whether a text matches one half of a rule: `*` (an empty string here) is
 * anything, `exact` compares the whole string, and without it the pattern is a
 * substring in the app's own case — dwl's choice, and the one that lets
 * `firefox "Private Browsing"` catch "Private Browsing — Mozilla Firefox". */
static bool rule_text_matches(const char *text, const char *want, bool exact) {
	if (want[0] == '\0') {
		return true;
	}
	return exact ? strcmp(text, want) == 0 : strstr(text, want) != NULL;
}

bool rule_matches(const struct rule *rule, const char *app_id,
		const char *title) {
	return rule_text_matches(app_id, rule->app_id, rule->exact)
		&& rule_text_matches(title, rule->title, rule->exact);
}

/* The config's rules, applied in the order the file gave them: a rule that says
 * nothing about a field leaves that field alone, so the last rule that speaks
 * wins — dwl's tags OR together because a window can be on several at once, and
 * here a window is on exactly one workspace, so the last one is the only answer
 * that means anything.
 *
 * A rule is one-shot by default: the whole rule is decided when the window maps
 * and, when a title rule could match, its first title arrives (the wait in
 * `rules_await_title()`). Once `rules_pending` is cleared, only rules marked
 * `follow` are looked at again on a title/app_id change; they apply when they
 * match and do not undo their values when the title stops matching. That is
 * what keeps an app_id-only `float` from re-floating a window the person tiled
 * every time a browser changes its title.
 *
 * `tiled_first` asks about the windows of an app and not about the one in front
 * of it: the first one to match takes the layout and the later ones float, which
 * is the question a browser — one app_id for its normal window, its private one
 * and its developer tools — asks and a title rule cannot answer for a page whose
 * title changes. The tiled place is a client id in the WM (rule_first), so it
 * comes free again when that window dies.
 *
 * Called at map and on every title/app_id change. Before the one-shot decision
 * every matching rule applies; after it only `follow` rules and the title rules
 * that have not matched yet — a browser maps with a placeholder title and says
 * which window it is a moment later. A rule that has matched once is spent, so
 * a later rename does not apply it again. A rule that arrives with a late title
 * still has to be carried out on a window that is already drawn: a float that
 * only flips the flag leaves the window in its tile until something else
 * arranges, which is a window that floats "after you switch workspace" and not
 * when its title arrives. */
static int64_t monotonic_ms(void);

/* Where a rule's `spawn` script is looked for when the command is a bare name
 * and not a path: `$XDG_CONFIG_HOME/wet/scripts/<name>`, or
 * `$HOME/.config/wet/scripts/<name>`. Empty when there is no such file, so the
 * line is still a command line a person can write in full. */
static bool rule_spawn_script(const char *name, char *out, size_t outlen) {
	if (strchr(name, '/') != NULL || strchr(name, ' ') != NULL) {
		return false;
	}
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if (xdg != NULL && xdg[0] != '\0') {
		snprintf(out, outlen, "%s/wet/scripts/%s", xdg, name);
		if (access(out, X_OK) == 0) {
			return true;
		}
	}
	if (home != NULL && home[0] != '\0') {
		snprintf(out, outlen, "%s/.config/wet/scripts/%s", home, name);
		if (access(out, X_OK) == 0) {
			return true;
		}
	}
	return false;
}

/* A rule's `spawn`: the command line, and the client's id as its last argument
 * so the script knows which window the rule just matched, from the `client <id>`
 * line in `state`, without searching for it. A bare name is looked up in the
 * session's scripts directory first; anything else is the shell line it is. */
static void rule_spawn_run(struct wm *wm, const struct client *client,
		const char *command) {
	char script[PATH_MAX];
	char line[BINDING_COMMAND + PATH_MAX];
	if (rule_spawn_script(command, script, sizeof(script))) {
		snprintf(line, sizeof(line), "'%s' %d", script, client->id);
	} else {
		snprintf(line, sizeof(line), "%s %d", command, client->id);
	}
	wlr_log(WLR_INFO, "wet: rule spawn for client %d: %s", client->id,
		line);
	spawn_command(line);
}

/* One rule line's actions, gathered from every matching rule: one field per
 * action with a `has_*` beside it, so a rule that says nothing about a field
 * leaves it alone and the last rule that speaks wins. Adding an action to the
 * language is one field here and one branch in `rule_actions_apply()`, instead
 * of another local in a 180-line function. */
struct rule_actions {
	bool has_floating;
	int floating;
	bool has_titlebar;
	int titlebar;
	int workspace;
	bool sendfollow;
	bool sticky;
	int blur;
	int shadow;
	int opacity;
	int invert;
	int width;
	int height;
	enum rule_pos pos;
	int x;
	int y;
	enum rule_state state;
	// The rule whose `spawn` is in force, -1 for none
	int spawn;
};

/* The actions, carried out on the window: the flags the map path and the title
 * path both come through. Nothing here decides what a rule says — that is
 * `rules_apply()` — so an action is added in the two places next to each other
 * (the field in struct rule_actions and the branch here). */
static void rule_actions_apply(struct wm *wm, struct client *client,
		const struct rule_actions *actions, const char *app_id,
		const char *title) {
	// A rule's `spawn` runs once for the window the rule matched, with the
	// client's id as the last argument. A window that matches the same rule
	// inside the grace window is taken to be the one the script opened — the
	// rule matching its own creation — and is marked `spawned` without starting
	// the script again; past the window the next launch runs it, so it is once
	// per launch and not once per window. `rule_spawned` is set once, so a
	// `follow` rule cannot run the script a second time for the same window
	if (actions->spawn >= 0 && !client->rule_spawned) {
		client->rule_spawned = true;
		int64_t now = monotonic_ms();
		int64_t last = wm->rule_spawn_time[actions->spawn];
		if (last == 0 || now - last >= RULE_SPAWN_GRACE_MS) {
			wm->rule_spawn_time[actions->spawn] = now;
			rule_spawn_run(wm, client,
				wm->rules[actions->spawn].spawn);
		} else {
			wlr_log(WLR_INFO, "wet: rule spawn for client %d held "
				"back: the script ran %lld ms ago", client->id,
				(long long)(now - last));
		}
		runtime_state_changed(wm);
	}

	// Both halves of the name are here: the one-shot decision is made and a
	// later rename only reaches the `follow` rules. A client may send its title
	// before its app_id, so either half alone is not enough; rules_settle_start()
	// puts a deadline on a window that never sends the other half.
	if (client->mapped && app_id[0] != '\0' && title[0] != '\0') {
		client->rules_pending = false;
		client->rules_pending_until = 0;
	}
	bool floating_changed = false;
	bool titlebar_changed = false;
	bool effects_changed = false;
	bool opacity_changed = false;
	// A `size`/`pos` rule that arrives with a late title moves a window that is
	// already a float; a flag of its own, because `floating_changed` is false
	// when the rule says `float` on a window the map already floated
	bool geometry_changed = false;
	if (actions->has_floating && (bool)actions->floating != client->floating) {
		client->floating = actions->floating != 0;
		floating_changed = true;
		if (client->floating) {
			// Out of the layout, so nothing is adjacent to it any more (see
			// toggle_floating())
			client_set_tiled(client, false);
		} else {
			client->snapped = false;
		}
	}
	if (actions->has_titlebar && actions->titlebar != client->titlebar_rule) {
		client->titlebar_rule = actions->titlebar;
		titlebar_changed = true;
	}
	if (actions->workspace > 0 && actions->workspace != client->workspace) {
		workspace_move(wm, client, actions->workspace);
	}
	if (actions->blur >= 0 && actions->blur != client->rule_blur) {
		client->rule_blur = actions->blur;
		effects_changed = true;
	}
	if (actions->shadow >= 0 && actions->shadow != client->rule_shadow) {
		client->rule_shadow = actions->shadow;
		effects_changed = true;
	}
	if (actions->opacity >= 0 && actions->opacity != client->rule_opacity) {
		client->rule_opacity = actions->opacity;
		effects_changed = true;
		opacity_changed = true;
	}
	if (actions->invert >= 0 && actions->invert != client->rule_invert) {
		client->rule_invert = actions->invert;
		effects_changed = true;
	}
	if (actions->width > 0 && actions->height > 0
			&& (client->rule_float_width != actions->width
				|| client->rule_float_height != actions->height)) {
		client->rule_float_width = actions->width;
		client->rule_float_height = actions->height;
		geometry_changed = true;
	}
	if (actions->pos != RULE_POS_NONE
			&& (client->rule_float_pos != actions->pos
				|| client->rule_float_x != actions->x
				|| client->rule_float_y != actions->y)) {
		client->rule_float_pos = actions->pos;
		client->rule_float_x = actions->x;
		client->rule_float_y = actions->y;
		geometry_changed = true;
	}
	if (actions->sticky) {
		client->rule_sticky = true;
		if (client->mapped && !client->sticky) {
			client_set_sticky(wm, client, true);
		}
	}
	if (actions->state != RULE_STATE_NONE) {
		enum window_state want = actions->state == RULE_STATE_FULLSCREEN
			? WINDOW_FULLSCREEN : WINDOW_MAXIMIZED;
		if (!client->mapped) {
			client->rule_state = want;
		} else if (client->state != want) {
			client_set_state(wm, client, want);
		}
	}
	if (opacity_changed && !client->mapped) {
		client->opacity = client_opacity_target(client);
		client->opacity_to = client->opacity;
	}
	// A window that is already on screen and is changed by a late title (or a
	// follow rule): the flag alone leaves it where it was drawn, so the layout
	// and the decorations get the news now and not at the next switch of
	// workspace. A window a rule takes out of the layout gets the same box the
	// key gives it (float_box_apply()): its own size the first time, the box it
	// kept after that, because a rule says a window is a float, not where a
	// float was left
	if (client->mapped) {
		if ((floating_changed || geometry_changed) && client->floating) {
			if (geometry_changed) {
				// The rule's box is the float's box now: without this,
				// float_box_apply() gives back the box the window kept
				// from before the rule spoke
				client->float_box_set = false;
			}
			float_box_apply(wm, client);
		}
		if (floating_changed || titlebar_changed || geometry_changed) {
			arrange(wm);
		}
		if (floating_changed || titlebar_changed || effects_changed) {
			client_apply_effects(client);
			effects_refresh_frames(wm);
		}
		if (opacity_changed) {
			client_opacity_focus(client);
		}
	}
	// `sendfollow` on a rule: the window went to its workspace, and the view goes
	// there too. Not `workspace_switch()` on the current workspace, which toggles
	// back to the last one instead of staying; and before `rules_wait_end()` so a
	// window hidden for its title is shown on the workspace it arrived on
	if (actions->sendfollow && actions->workspace > 0
			&& actions->workspace != wm->workspace) {
		workspace_switch(wm, actions->workspace);
	}
	// The name the window was holding the layout off for has arrived: the rules
	// have just answered about it, so the layout may take the window now
	if (client->rules_wait && title[0] != '\0') {
		rules_wait_end(wm, client);
	}
}

void rules_apply(struct wm *wm, struct client *client) {
	const char *app_id = client_app_id(client);
	const char *title = client_title(client);
	bool follow_only = client->mapped && !client->rules_pending;
	struct rule_actions actions = {
		.floating = -1,
		.titlebar = -1,
		.blur = -1,
		.shadow = -1,
		.opacity = -1,
		.invert = -1,
		.pos = RULE_POS_NONE,
		.state = RULE_STATE_NONE,
		.spawn = -1,
	};

	for (int i = 0; i < wm->rules_count; i++) {
		const struct rule *rule = &wm->rules[i];
		const bool matched = (client->rules_matched & (1u << i)) != 0;
		if (follow_only && !rule->follow) {
			// After the one-shot decision, only a title rule that has
			// never matched gets another chance; one that has is spent
			if (rule->title[0] == '\0' || matched) {
				continue;
			}
		}
		if (!rule_matches(rule, app_id, title)) {
			continue;
		}
		client->rules_matched |= 1u << i;
		if (rule->floating >= 0) {
			actions.floating = rule->floating;
			actions.has_floating = true;
		}
		if (rule->tiled_first) {
			if (wm->rule_first[i] == client->id) {
				actions.floating = 0;
			} else if (wm->rule_first[i] == 0) {
				wm->rule_first[i] = client->id;
				actions.floating = 0;
			} else {
				actions.floating = 1;
			}
			actions.has_floating = true;
		}
		if (rule->titlebar >= 0) {
			actions.titlebar = rule->titlebar;
			actions.has_titlebar = true;
		}
		if (rule->workspace > 0) {
			actions.workspace = rule->workspace;
			// Follow the workspace of the last rule that names one: a later
			// rule that sends the window elsewhere without `sendfollow` wins
			actions.sendfollow = rule->sendfollow;
		}
		if (rule->sticky) {
			actions.sticky = true;
		}
		if (rule->blur >= 0) {
			actions.blur = rule->blur;
		}
		if (rule->shadow >= 0) {
			actions.shadow = rule->shadow;
		}
		if (rule->opacity >= 0) {
			actions.opacity = rule->opacity;
		}
		if (rule->invert >= 0) {
			actions.invert = rule->invert;
		}
		if (rule->width > 0 && rule->height > 0) {
			actions.width = rule->width;
			actions.height = rule->height;
		}
		if (rule->pos != RULE_POS_NONE) {
			actions.pos = rule->pos;
			actions.x = rule->x;
			actions.y = rule->y;
		}
		if (rule->state != RULE_STATE_NONE) {
			actions.state = rule->state;
		}
		if (rule->spawn[0] != '\0') {
			actions.spawn = i;
		}
	}
	rule_actions_apply(wm, client, &actions, app_id, title);
}

/* How long a window may hold the layout off while its name is on the way. A
 * client that says what it is called with its first buffer — which is what a
 * toolkit that knows its title at map does — never waits at all; the wait is for
 * the ones that name themselves a moment later, which is what a browser's
 * developer tools do. The gap in the recording is a tenth of a second, and half
 * a second is long enough for the ones that are slower and short enough that a
 * client which never says anything does not float for long. */
#define RULES_TITLE_WAIT_MS 500

static int rules_wait_tick(void *data);

static int64_t monotonic_ms(void) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* Whether the rules can still answer differently once the title arrives: a rule
 * that names this window's app_id — or every window — and asks about a title,
 * and a window that has not said what it is called yet. The layout is the rules'
 * answer, so a window in this state is not in it: it is placed where a float
 * would be and the layout takes it when the rules can speak (rules_wait_end()).
 * Taking it in at map and out again on the title is what the flick was — two
 * boxes a frame apart, with the wallpaper showing between them, because the
 * client needs a configure and a buffer to follow from the first to the second. */
bool rules_await_title(struct wm *wm, struct client *client) {
	const char *app_id = client_app_id(client);
	const char *title = client_title(client);

	// It has said something already, matched or not: the rules had their chance
	// at that name, and a later rename is not the answer to wait for
	if (!client->rules_pending || title[0] != '\0') {
		return false;
	}
	for (int i = 0; i < wm->rules_count; i++) {
		const struct rule *rule = &wm->rules[i];
		if (rule->title[0] == '\0') {
			continue;
		}
		if (!rule_text_matches(app_id, rule->app_id, rule->exact)) {
			continue;
		}
		return true;
	}
	return false;
}

/* Whether a title rule that could match this window can also move it to another
 * workspace: while the title is missing, the window must not appear on the one
 * on screen only to vanish a moment later (Firefox Private Browsing and its
 * `workspace 4` rule). A rule that only floats or resizes keeps the old
 * behaviour — the window is drawn where a float goes while it waits. */
bool rules_title_moves_workspace(struct wm *wm, struct client *client) {
	const char *app_id = client_app_id(client);
	for (int i = 0; i < wm->rules_count; i++) {
		const struct rule *rule = &wm->rules[i];
		if (rule->title[0] == '\0' || rule->workspace <= 0) {
			continue;
		}
		if (!rule_text_matches(app_id, rule->app_id, rule->exact)) {
			continue;
		}
		return true;
	}
	return false;
}

/* The timer the waiting windows share, armed for the earliest of their deadlines:
 * each wait is its own (a window that maps later waits just as long), and one
 * timer is enough for a session that opens one window at a time. */
static void rules_wait_rearm(struct wm *wm) {
	int64_t now = monotonic_ms();
	int64_t next = -1;
	struct client *client;

	wl_list_for_each(client, &wm->clients, link) {
		if (client->rules_wait
				&& (next < 0 || client->rules_wait_until < next)) {
			next = client->rules_wait_until;
		}
		if (client->rules_pending && client->rules_pending_until > 0
				&& (next < 0 || client->rules_pending_until < next)) {
			next = client->rules_pending_until;
		}
	}
	if (wm->rules_timer == NULL) {
		return;
	}
	if (next < 0) {
		// 0 is "no tick": nothing is waiting
		wl_event_source_timer_update(wm->rules_timer, 0);
		return;
	}
	int delay = (int)(next - now);
	wl_event_source_timer_update(wm->rules_timer, delay < 0 ? 0 : delay);
}

static int rules_wait_tick(void *data) {
	struct wm *wm = data;
	int64_t now = monotonic_ms();
	struct client *client;

	wl_list_for_each(client, &wm->clients, link) {
		if (client->rules_wait && now >= client->rules_wait_until) {
			rules_wait_end(wm, client);
		}
		if (client->rules_pending && client->rules_pending_until > 0
				&& now >= client->rules_pending_until) {
			// The other half of the name never arrived: the rules stay as
			// they were applied at map, and a later name change is a rename
			client->rules_pending = false;
			client->rules_pending_until = 0;
		}
	}
	rules_wait_rearm(wm);
	return 0;
}

/* Arms the settle deadline of a window whose app_id and title are not both
 * here yet; the timer lives with the title wait and ends it the same way. */
void rules_settle_start(struct wm *wm, struct client *client) {
	if (!client->rules_pending || client->rules_pending_until > 0) {
		return;
	}
	client->rules_pending_until = monotonic_ms() + RULES_TITLE_WAIT_MS;
	if (wm->rules_timer == NULL) {
		struct wl_event_loop *loop = wl_display_get_event_loop(wm->display);
		wm->rules_timer = wl_event_loop_add_timer(loop, rules_wait_tick, wm);
		if (wm->rules_timer == NULL) {
			return;
		}
	}
	rules_wait_rearm(wm);
}

void rules_wait_start(struct wm *wm, struct client *client) {
	client->rules_wait_until = monotonic_ms() + RULES_TITLE_WAIT_MS;
	if (wm->rules_timer == NULL) {
		struct wl_event_loop *loop = wl_display_get_event_loop(wm->display);
		wm->rules_timer = wl_event_loop_add_timer(loop, rules_wait_tick, wm);
		if (wm->rules_timer == NULL) {
			// The wait still ends with the title; a client that never gives
			// one stays where it was drawn, which is a float
			wlr_log(WLR_ERROR, "wet: client %d waits for a title, and there "
				"is no timer to end the wait", client->id);
			return;
		}
	}
	rules_wait_rearm(wm);
}

/* The wait is over: the title arrived, or the window took too long to give one.
 * The rules have answered by now (rules_apply() runs at map and again on every
 * name), so the window goes where they say: a float stays in the box
 * float_box_apply() put it in, and everything else takes its tile — one
 * configure, which is the truth about the window, and not the two boxes of the
 * flick. */
void rules_wait_end(struct wm *wm, struct client *client) {
	if (!client->rules_wait) {
		return;
	}
	client->rules_wait = false;
	bool was_hidden = client->rules_hidden;
	client->rules_hidden = false;
	// A client that never said what it is called has had the rules' one chance:
	// the title it gives later is a rename, and a rename does not move a window
	// (which is what rules_pending keeps after the first match)
	client->rules_pending = false;
	client->rules_pending_until = 0;
	if (!client->floating) {
		arrange(wm);
	}
	if (was_hidden && client_visible(wm, client)) {
		// The title decided to keep the window here: it is shown now, with the
		// same first appear it would have had at map
		wlr_scene_node_set_enabled(&client->group->node, true);
		wm_set_focus(wm, client->id);
		int open_ms = wm->animation_ms[ANIMATION_OPEN];
		if (open_ms > 0 && wm->animation_supported) {
			const int64_t now = animation_now(wm);
			const bool starting = wm->startup_inhibit > 0
				&& now >= wm->startup_ms
				&& now - wm->startup_ms < wm->startup_inhibit;
			if (!starting) {
				client_start_animation(wm, client, false, open_ms);
			}
		}
	}
	rules_wait_rearm(wm);
}

/* dwl's swap, and the walk it becomes when the key is pressed again: the first
 * press takes the window the walk started on and focuses the one after it in the
 * focus order — the window used before this one — and every press after that
 * moves one further, so a held key goes round the ring of windows on screen and
 * comes back to the one it began with. The anchor is what makes it a ring and
 * not a toggle: the focused window is the head of the order, so "the one after
 * the focused one" would bounce between two windows for ever. Letting go of the
 * keyboard (`focus_walk_end()`) ends the walk; so does anything else taking the
 * focus, which is why the next press is a swap again. */
void focus_last(struct wm *wm) {
	struct client *anchor = find_client(wm, wm->walk_anchor);
	if (wm->focused == 0) {
		return;
	}
	// A walk that was interrupted starts over where the focus is now: the window
	// it began on is gone, is off the screen, or something else was focused
	// since its last press
	if (anchor == NULL || !client_visible(wm, anchor)
			|| wm->focused != wm->walk_last) {
		anchor = find_client(wm, wm->focused);
		if (anchor == NULL) {
			return;
		}
	}
	// With nothing after the anchor the ring closes: the walk ends where it began
	int next = anchor->id;
	bool after = false;
	struct client *client;
	wl_list_for_each(client, &wm->focus_order, focus_link) {
		// A window on another workspace is in no ring: swapping with it would
		// put the keyboard into a surface nobody can see
		if (client == anchor) {
			after = true;
			continue;
		}
		if (after && client_visible(wm, client)) {
			next = client->id;
			break;
		}
	}
	wm_set_focus(wm, next);
	wm->walk_anchor = anchor->id;
	wm->walk_last = next;
}

void focus_walk_end(struct wm *wm) {
	wm->walk_anchor = 0;
	wm->walk_last = 0;
}

/* Super, as on every other compositor of this family: the keys shadowed here are
 * not sent to the client, and everything else is. */
/* A command a binding runs: its own session, so it outlives the compositor's
 * process group, and through /bin/sh, so the line is a command line and not one
 * program with the arguments already split. The child is not waited for — it is
 * not the compositor's — and a command that cannot be executed exits 127 in a
 * process nobody sees. */
static void spawn(const char *command, const char *name, const char *value) {
	pid_t pid = fork();
	if (pid < 0) {
		wlr_log(WLR_ERROR, "wet: cannot fork for %s", command);
		return;
	}
	if (pid == 0) {
		setsid();
		// The compositor's signal mask is inherited otherwise, and a client that
		// blocks everything gets nothing
		sigset_t signals;
		sigemptyset(&signals);
		sigprocmask(SIG_SETMASK, &signals, NULL);
		if (name != NULL) {
			setenv(name, value, 1);
		}
		execl("/bin/sh", "/bin/sh", "-c", command, NULL);
		_exit(127);
	}
}

void spawn_command(const char *command) {
	spawn(command, NULL, NULL);
}

void spawn_command_env(const char *command, const char *name,
		const char *value) {
	spawn(command, name, value);
}

/* One binding, done. The actions are the whole vocabulary of a key: whatever the
 * config file binds, it binds one of these. */
static void keybinding_run(struct wm *wm, const struct keybinding *binding) {
	switch (binding->action) {
	case BIND_QUIT:
		wl_display_terminate(wm->display);
		break;
	case BIND_CLOSE:
		client_send_close(find_client(wm, wm->focused));
		break;
	case BIND_SWAP:
		focus_last(wm);
		break;
	case BIND_FLOAT:
		toggle_floating(wm);
		break;
	case BIND_MENU:
		// The launcher's menu: a plate of ours that takes the keyboard for as
		// long as it is up (src/menu.c)
		menu_open(wm);
		break;
	case BIND_THEATER:
		opacity_mode_set(wm, wm->opacity_mode == OPACITY_MODE_THEATER
			? OPACITY_MODE_NONE : OPACITY_MODE_THEATER);
		break;
	case BIND_TRANSPARENCY:
		opacity_mode_set(wm, wm->opacity_mode == OPACITY_MODE_TRANSPARENCY
			? OPACITY_MODE_NONE : OPACITY_MODE_TRANSPARENCY);
		break;
	case BIND_WORKSPACE:
		workspace_switch(wm, binding->arg);
		break;
	case BIND_SEND:
		// The focused window, which is the one the WM acts on everywhere else
		workspace_move(wm, find_client(wm, wm->focused), binding->arg);
		break;
	case BIND_SEND_FOLLOW:
		// The same, and the screen goes with it: a window sent to a workspace
		// nobody switches to is a window out of sight
		workspace_move(wm, find_client(wm, wm->focused), binding->arg);
		workspace_switch(wm, binding->arg);
		break;
	case BIND_SPAWN:
		spawn_command(binding->command);
		break;
	case BIND_SHOT:
		// No path and no command: the file is named from `shot_dir` and the
		// answer is the line in the log, since nobody is waiting on a key
		shot_request(wm, (enum shot_target)binding->arg, NULL, NULL);
		break;
	case BIND_SETMFACT:
		set_mfact(wm, binding->arg);
		break;
	case BIND_INCNMASTER:
		inc_nmaster(wm, binding->arg);
		break;
	case BIND_ZOOM:
		zoom(wm);
		break;
	case BIND_LAYOUT:
		current_workspace(wm)->layout = (enum layout)binding->arg;
		// Float keeps the boxes the windows have, so there is nothing to do;
		// the other two place them
		arrange(wm);
		break;
	case BIND_FULLSCREEN:
		toggle_fullscreen(wm);
		break;
	case BIND_MAXIMIZE:
		toggle_maximize(wm);
		break;
	case BIND_MINIMIZE:
		// A window in use, off the screen and into a cell of the bar: the cell
		// is the way back, so the state and the bar move together
		client_set_minimized(wm, find_client(wm, wm->focused), true);
		break;
	case BIND_INHIBIT_IDLE:
		// The same switch as the infobar's dot, for a session whose bar is off
		// or whose hand is on the keys (src/idle.c)
		idle_inhibit_toggle(wm);
		break;
	case BIND_RELOAD: {
		char err[256];
		if (!config_reload(wm, err, sizeof(err))) {
			// The screen as well: `config_reload()` puts the message up, and this
			// is the line for the log a bug report carries
			wlr_log(WLR_ERROR, "wet: reload: %s", err);
		}
		break;
	}
	}
}

/* The binding on this key, if the config has one. The modifiers are part of what
 * the binding says and are matched as a whole, so Super+q and Super+Shift+q are
 * two different keys and Ctrl+q is a third. */
bool handle_keybinding(struct wm *wm, xkb_keysym_t sym, uint32_t mods) {
	const struct keybinding *binding = keybinding_find(wm, sym, mods);
	if (binding == NULL) {
		return false;
	}
	keybinding_run(wm, binding);
	return true;
}

void handle_keyboard_modifiers(struct wl_listener *listener,
		void *data) {
	struct keyboard *keyboard = wl_container_of(listener, keyboard, modifiers);
	// The mouse bindings are gated on it, and the pointer's device path runs
	// through the same press handler a scenario drives. `mod_key` is a mask, so
	// a file that asked for `alt+ctrl` gets a drag only with both held
	const uint32_t held = keyboard->wlr_keyboard->modifiers.depressed
		& KEYBINDING_MODIFIERS;
	keyboard->wm->held_mods = held;
	const uint32_t wanted = keyboard->wm->mod_key;
	keyboard->wm->mod_held = wanted != 0 && (held & wanted) == wanted;
	wlr_seat_set_keyboard(keyboard->wm->seat, keyboard->wlr_keyboard);
	wlr_seat_keyboard_notify_modifiers(keyboard->wm->seat,
		&keyboard->wlr_keyboard->modifiers);
}

/* Ctrl+Alt+F1..F12: the way out to another TTY. The keyboard belongs to this
 * process while the session runs — the kernel never sees these keys — so a
 * compositor that does not answer them is a session with no way out but a shell
 * on another machine; a config file that never binds `quit` is one, and it is the
 * easy file to write when the compositor is what you are testing. dwl asks the
 * same question behind a binding (`chvt`) and leaves it to the file; here the
 * keys are not a binding, because the keys that get you out cannot be left to a
 * file you cannot read from inside. The symbols live at the level Ctrl+Alt
 * selects — the first level of F1 is plain F1 — so they come from the state, not
 * from the levels a binding is looked up in. A nested session has no session to
 * switch and no console to switch to. */
static bool vt_switch_key(struct wm *wm, struct wlr_keyboard *keyboard,
		uint32_t keycode) {
	if (wm->session == NULL) {
		return false;
	}
	const xkb_keysym_t *syms = NULL;
	int count = xkb_state_key_get_syms(keyboard->xkb_state, keycode, &syms);
	for (int i = 0; i < count; i++) {
		if (syms[i] < XKB_KEY_XF86Switch_VT_1
				|| syms[i] > XKB_KEY_XF86Switch_VT_12) {
			continue;
		}
		unsigned vt = (unsigned)(syms[i] - XKB_KEY_XF86Switch_VT_1) + 1;
		wlr_log(WLR_INFO, "wet: switching to VT %u", vt);
		if (!wlr_session_change_vt(wm->session, vt)) {
			wlr_log(WLR_ERROR, "wet: cannot switch to VT %u", vt);
		}
		return true;
	}
	return false;
}

void handle_keyboard_key(struct wl_listener *listener, void *data) {
	struct keyboard *keyboard = wl_container_of(listener, keyboard, key);
	struct wm *wm = keyboard->wm;
	struct wlr_keyboard_key_event *event = data;
	struct wlr_keyboard *wlr_keyboard = keyboard->wlr_keyboard;

	idle_activity(wm);
	if (wm->lock != NULL) {
		// The lock's surface is what the keys are for: no binding of the file's
		// runs and no session action happens from a key while the session is
		// locked, whatever the modifiers are
		wlr_seat_set_keyboard(wm->seat, wlr_keyboard);
		wlr_seat_keyboard_notify_key(wm->seat, event->time_msec,
			event->keycode, event->state);
		return;
	}
	wlr_log(WLR_DEBUG, "wet: key %u %s", event->keycode,
		event->state == WL_KEYBOARD_KEY_STATE_PRESSED ? "down" : "up");

	// The menu takes the keyboard while it is up: its keys are the filter's and
	// never a binding's, and the client under it does not see the typing
	if (wm->menu.open && menu_key(wm, wlr_keyboard, event->keycode + 8,
			event->state == WL_KEYBOARD_KEY_STATE_PRESSED)) {
		return;
	}

	// xkb wants the evdev keycode, and the protocol carries it offset by eight
	uint32_t keycode = event->keycode + 8;

	// The modifiers the binding is matched against are read from the keyboard
	// itself, the same state the keysym came from, and masked to the four a
	// binding may name: Caps Lock is a lock and must not turn Alt+q into a key
	// nothing has a binding for
	const uint32_t mods = wlr_keyboard_get_modifiers(wlr_keyboard)
		& KEYBINDING_MODIFIERS;
	bool handled = false;
	if (event->state == WL_KEYBOARD_KEY_STATE_RELEASED) {
		// Letting go ends a walk through the focus order, so the next press is
		// dwl's swap again rather than the next step of a ring nobody is holding
		focus_walk_end(wm);
	}
	if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		// The way out first, and then the bindings — which the loop below
		// skips once this one has taken the key
		handled = vt_switch_key(wm, wlr_keyboard, keycode);
		// A binding is written with the key's name and not with the character
		// the layout makes of it: `alt+shift+2` is the 2 key, whose symbol under
		// Shift is `quotedbl` on most layouts. So the lookup is over the key's
		// own levels, as dwl's is, and the modifiers decide which binding wins
		// — the state's symbol would have made every shifted binding
		// unpressed-by-anyone
		xkb_layout_index_t layout = xkb_state_key_get_layout(
			wlr_keyboard->xkb_state, keycode);
		for (uint32_t level = 0; level < 2 && !handled; level++) {
			const xkb_keysym_t *level_syms = NULL;
			int count = xkb_keymap_key_get_syms_by_level(wlr_keyboard->keymap,
				keycode, layout, level, &level_syms);
			for (int i = 0; i < count; i++) {
				handled = handle_keybinding(wm, level_syms[i], mods)
					|| handled;
			}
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
		wlr_log(WLR_ERROR, "wet: no keymap for the keyboard");
		xkb_context_unref(context);
		free(keyboard);
		return;
	}
	wlr_keyboard_set_keymap(wlr_keyboard, keymap);
	xkb_keymap_unref(keymap);
	xkb_context_unref(context);
	// The file's numbers, which are 25 Hz after 600 ms unless it says otherwise
	wlr_keyboard_set_repeat_info(wlr_keyboard, wm->repeat_rate,
		wm->repeat_delay);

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

/* The autorepeat numbers are the keyboard's and not the file's, so a reload that
 * changes them has to walk the keyboards; a keyboard that arrives later is given
 * them where it is created. */
void keyboards_repeat_apply(struct wm *wm) {
	struct keyboard *keyboard;
	wl_list_for_each(keyboard, &wm->keyboards, link) {
		wlr_keyboard_set_repeat_info(keyboard->wlr_keyboard, wm->repeat_rate,
			wm->repeat_delay);
	}
}

/* A pointer's own settings, through libinput: the touchpad's tap switch and
 * tap-drag, natural scroll, left-handed buttons and acceleration. -1 in the
 * file is unset and the device keeps libinput's default; tap functions are
 * applied only where the device says it is a touchpad (a finger count), so a
 * mouse never gets a tap from a touchpad line. */
static void pointer_device_apply(struct wm *wm, struct wlr_input_device *device) {
	if (!wlr_input_device_is_libinput(device)) {
		return;
	}
	struct libinput_device *libinput = wlr_libinput_get_device_handle(device);
	if (libinput == NULL) {
		return;
	}
	const bool touchpad =
		libinput_device_config_tap_get_finger_count(libinput) > 0;
	if (touchpad && wm->tap_to_click >= 0
			&& libinput_device_config_tap_set_enabled(libinput,
				wm->tap_to_click ? LIBINPUT_CONFIG_TAP_ENABLED
					: LIBINPUT_CONFIG_TAP_DISABLED) != LIBINPUT_CONFIG_STATUS_SUCCESS) {
		wlr_log(WLR_ERROR, "wet: cannot set tap-to-click on %s", device->name);
	}
	if (touchpad && wm->tap_and_drag >= 0
			&& libinput_device_config_tap_set_drag_enabled(libinput,
				wm->tap_and_drag ? LIBINPUT_CONFIG_DRAG_ENABLED
					: LIBINPUT_CONFIG_DRAG_DISABLED) != LIBINPUT_CONFIG_STATUS_SUCCESS) {
		wlr_log(WLR_ERROR, "wet: cannot set tap-and-drag on %s", device->name);
	}
	if (wm->natural_scroll >= 0
			&& libinput_device_config_scroll_has_natural_scroll(libinput)
			&& libinput_device_config_scroll_set_natural_scroll_enabled(libinput,
				wm->natural_scroll) != LIBINPUT_CONFIG_STATUS_SUCCESS) {
		wlr_log(WLR_ERROR, "wet: cannot set natural scroll on %s", device->name);
	}
	if (wm->left_handed >= 0
			&& libinput_device_config_left_handed_is_available(libinput)
			&& libinput_device_config_left_handed_set(libinput,
				wm->left_handed) != LIBINPUT_CONFIG_STATUS_SUCCESS) {
		wlr_log(WLR_ERROR, "wet: cannot set left-handed on %s", device->name);
	}
	if (libinput_device_config_accel_is_available(libinput)) {
		if (wm->accel_profile != ACCEL_PROFILE_NONE
				&& libinput_device_config_accel_set_profile(libinput,
					wm->accel_profile == ACCEL_PROFILE_FLAT
						? LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT
						: LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE)
					!= LIBINPUT_CONFIG_STATUS_SUCCESS) {
			wlr_log(WLR_ERROR, "wet: cannot set accel profile on %s",
				device->name);
		}
		if (libinput_device_config_accel_set_speed(libinput,
				wm->accel_speed) != LIBINPUT_CONFIG_STATUS_SUCCESS) {
			wlr_log(WLR_ERROR, "wet: cannot set accel speed on %s",
				device->name);
		}
	}
}

static void handle_pointer_device_destroy(struct wl_listener *listener,
		void *data) {
	struct pointer_device *pointer = wl_container_of(listener, pointer,
		destroy);
	wl_list_remove(&pointer->destroy.link);
	wl_list_remove(&pointer->link);
	free(pointer);
}

void pointer_device_create(struct wm *wm, struct wlr_input_device *device) {
	struct pointer_device *pointer = calloc(1, sizeof(*pointer));
	if (pointer == NULL) {
		return;
	}
	pointer->wm = wm;
	pointer->device = device;
	pointer->destroy.notify = handle_pointer_device_destroy;
	wl_signal_add(&device->events.destroy, &pointer->destroy);
	wl_list_insert(&wm->pointer_devices, &pointer->link);
	pointer_device_apply(wm, device);
}

/* A reload that changes a pointer setting walks the devices that exist; one
 * that arrives later is given the settings where it is created. */
void pointer_devices_apply(struct wm *wm) {
	struct pointer_device *pointer;
	wl_list_for_each(pointer, &wm->pointer_devices, link) {
		pointer_device_apply(wm, pointer->device);
	}
}

void handle_new_input(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, new_input);
	struct wlr_input_device *device = data;

	wlr_log(WLR_DEBUG, "wet: input device %s", device->name);

	switch (device->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		keyboard_create(wm, device);
		// A keyboard that arrives after a window has the focus is the one that
		// will type into it, so the seat is told where the focus is again
		seat_set_focus_keyboard(wm, find_client(wm, wm->focused));
		break;
	case WLR_INPUT_DEVICE_POINTER:
		wlr_cursor_attach_input_device(wm->cursor, device);
		pointer_device_create(wm, device);
		break;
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
/* The pointer's images: a manager is one theme at one size, so a change of either
 * is a new manager. The cursor takes the default image until something under the
 * pointer names another, which is what the next motion does — a reload is rare
 * and the image of a hovered surface is not worth keeping a stale theme for. */
bool cursor_manager_apply(struct wm *wm) {
	if (wm->cursor_mgr != NULL) {
		wlr_xcursor_manager_destroy(wm->cursor_mgr);
		wm->cursor_mgr = NULL;
	}
	const char *theme = wm->cursor_theme[0] != '\0' ? wm->cursor_theme : NULL;
	wm->cursor_mgr = wlr_xcursor_manager_create(theme, wm->cursor_size);
	if (wm->cursor_mgr == NULL) {
		wlr_log(WLR_ERROR, "wet: no cursor manager for %s",
				theme != NULL ? theme : "the system's theme");
		return false;
	}
	if (wm->cursor == NULL) {
		// Before the input is set up: the manager is made from the config, and
		// the image is set once there is a cursor to set it on
		return true;
	}
	// The image is per scale, and a cursor set before an output exists is not
	// drawn: the first output is the moment it can be
	wlr_xcursor_manager_load(wm->cursor_mgr, 1);
	wlr_cursor_set_xcursor(wm->cursor, wm->cursor_mgr, "default");
	return true;
}

/* The cursor a client draws for itself: `wl_pointer.set_cursor` hands the
 * compositor a surface — or nothing, to hide the pointer — and this event is the
 * one place it arrives. A game is what asks: SDL makes a crosshair and hides the
 * system one, and without this the shape of the last window the pointer was over
 * stays on screen, which is a text cursor in the middle of a battlefield (measured
 * with 0ad). dwl's setcursor() is the same three answers: the surface replaces the
 * theme image, nothing hides the pointer, and only the client the pointer is over
 * may change it — a drag the WM is doing keeps its own image until it ends. */
static void handle_request_set_cursor(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, request_set_cursor);
	struct wlr_seat_pointer_request_set_cursor_event *event = data;

	if (wm->cursor_mode != CURSOR_PASSTHROUGH) {
		wlr_log(WLR_DEBUG, "wet: cursor image from a client while the WM "
			"has the pointer");
		return;
	}
	// The band around a float is the WM's to draw too: a client that sets a
	// text cursor as the pointer comes near its edge would take the resize
	// shape away just as it is needed
	if (wm->pointer_edges != 0) {
		wlr_log(WLR_DEBUG, "wet: cursor image from a client over the "
			"resize band");
		return;
	}
	if (event->seat_client != wm->seat->pointer_state.focused_client) {
		// Xwayland is one of these: it asks to hide the pointer on behalf of
		// an X11 window, and the X11 cursor reaches the screen through
		// `xwm_set_cursor()` and `wlr_xwayland_set_cursor()`, not through the
		// seat — the same division dwl has
		wlr_log(WLR_DEBUG, "wet: cursor image from a client with no "
			"pointer focus: %s",
			event->surface != NULL ? "a surface" : "hidden");
		return;
	}
	wlr_log(WLR_DEBUG, "wet: cursor image from the focused client: %s",
		event->surface != NULL ? "a surface" : "hidden");
	// The fixture has no cursor to draw on (cursor_shape.c says the same about
	// the theme), but the answer is the same one a session gives
	// Both answers are the client's image: a surface, or none at all. Hiding it
	// lasts while the pointer is over the client that asked, and
	// `cursor_restore()` puts the theme's back when the pointer leaves
	wm->cursor_client_image = true;
	if (wm->cursor != NULL) {
		wlr_cursor_set_surface(wm->cursor, event->surface, event->hotspot_x,
			event->hotspot_y);
	}
}

/* The seat has the event in the fixture too, where there is no cursor: the
 * answer is the same one a session gives, and what a scenario reads is that
 * answer (and, in a session, the pointer). */
void cursor_image_init(struct wm *wm) {
	wm->request_set_cursor.notify = handle_request_set_cursor;
	wl_signal_add(&wm->seat->events.request_set_cursor,
		&wm->request_set_cursor);
}

bool wm_input_init(struct wm *wm) {
	wm->cursor = wlr_cursor_create();
	if (wm->cursor == NULL) {
		return false;
	}
	wlr_cursor_attach_output_layout(wm->cursor, wm->output_layout);

	// The theme and the size are the file's (`cursor_theme`, `cursor_size`), or
	// the system's theme at dwl's 24 px when it names neither
	if (!cursor_manager_apply(wm)) {
		return false;
	}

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

/* How many floating windows are on this screen already: the number of steps a
 * new one is moved by, dwl's count over the monitor's floats. */
static int floating_on(struct wm *wm, struct wlr_output *wlr_output,
		struct client *client) {
	int count = 0;
	struct client *other;

	wl_list_for_each(other, &wm->clients, link) {
		if (other == client || !other->mapped || !other->floating) {
			continue;
		}
		struct output *output = output_of_client(wm, other);
		if (output != NULL && output->wlr_output == wlr_output) {
			count++;
		}
	}
	return count;
}

/* The output a floating window is placed on: the one its parent is on when it is
 * a dialog, otherwise the one the pointer is over — dwl's selmon, because the
 * screen a person is looking at is the one they started the program on. NULL when
 * the pointer is off the layout, which is what the first output that draws
 * answers. */
static struct output *place_output(struct wm *wm, struct client *client) {
	if (client_is_dialog(client)) {
		struct client *parent = client_parent(wm, client);
		struct output *output = parent != NULL
			? output_of_client(wm, parent) : NULL;
		if (output != NULL) {
			return output;
		}
	}
	struct wlr_output *at_point = wlr_output_layout_output_at(
		wm->output_layout, wm->pointer_x, wm->pointer_y);
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->wlr_output == at_point) {
			return output;
		}
	}
	return first_output(wm);
}

/* The screen a window that has just mapped is born on: the one the pointer is
 * over — dwl's selmon, because the screen a person is looking at is the one they
 * started the program on — or its parent's for a dialog. The layout reads a
 * window's screen from its corner, so this is a move into that screen's box and
 * nothing more: the tile it is given comes after it, from the same place. Called
 * in both modes, so the fixture a scenario drives answers the way a session
 * does. */
void client_open_on_pointer_screen(struct wm *wm, struct client *client) {
	struct output *output = place_output(wm, client);
	if (output == NULL) {
		return;
	}
	struct wlr_box box;
	wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &box);
	if (box.width <= 0 || box.height <= 0) {
		return;
	}
	client_set_position(client, box.x, box.y);
}

/* The area a floating window is placed in: the output's usable box, so a panel
 * is not a place for a window to hide, and the whole layout when the output has
 * not said what it reserves yet. */
static struct wlr_box place_area(struct wm *wm, struct output *output) {
	struct wlr_box box = {0};

	if (output != NULL) {
		if (output->usable.width > 0 && output->usable.height > 0) {
			return output->usable;
		}
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &box);
		if (box.width > 0 && box.height > 0) {
			return box;
		}
	}
	wlr_output_layout_get_box(wm->output_layout, NULL, &box);
	return box;
}

/* How much of a window at (x, y) the windows already on this output would cover:
 * the number `automatic` compares, in pixels. Everything visible counts, tiled or
 * floating — a tiled window is as much in the way of a question as another one. */
static int covered_area(struct wm *wm, struct client *client,
		struct output *output, struct wlr_box box) {
	int covered = 0;
	struct client *other;

	wl_list_for_each(other, &wm->clients, link) {
		if (other == client || !client_visible(wm, other)
				|| output_of_client(wm, other) != output) {
			continue;
		}
		// The scene's node is the surface's corner and the frame is drawn
		// outside it, so the box that takes up room starts a border to the left
		// and above it
		int other_border = client_border(other);
		struct wlr_box frame = client_frame_box(other);
		frame.x = other->group->node.x - other_border;
		frame.y = other->group->node.y - other_border;
		frame.width += 2 * other_border;
		frame.height += 2 * other_border;
		struct wlr_box overlap;
		if (wlr_box_intersection(&overlap, &box, &frame)) {
			covered += overlap.width * overlap.height;
		}
	}
	return covered;
}

/* The emptiest place for a window: a grid over the area, and the spot whose
 * windows it would cover least. A tie goes to the one nearest the middle, so an
 * empty screen puts the window in the centre and the answer is the same on every
 * run — a placement that depends on the scan order is a placement nobody can
 * describe. */
static void automatic_place(struct wm *wm, struct client *client,
		struct output *output, struct wlr_box area, int width, int height,
		int *out_x, int *out_y) {
	const int step = 20;
	int right = area.x + area.width - width;
	int bottom = area.y + area.height - height;
	int middle_x = area.x + area.width / 2;
	int middle_y = area.y + area.height / 2;
	int best = -1;
	int best_distance = 0;

	for (int y = area.y; ; y += step) {
		if (y > bottom) {
			y = bottom;
		}
		for (int x = area.x; ; x += step) {
			if (x > right) {
				x = right;
			}
			struct wlr_box spot = { .x = x, .y = y, .width = width,
				.height = height };
			int covered = covered_area(wm, client, output, spot);
			int dx = x + width / 2 - middle_x;
			int dy = y + height / 2 - middle_y;
			int distance = dx * dx + dy * dy;
			if (best < 0 || covered < best
					|| (covered == best && distance < best_distance)) {
				best = covered;
				best_distance = distance;
				*out_x = x;
				*out_y = y;
			}
			if (x >= right) {
				break;
			}
		}
		if (y >= bottom) {
			break;
		}
	}
}

/* Where a floating window appears, inside the area of its output and never
 * hanging off it: the cascade this WM has always had, the pointer's corner, the
 * middle, or the emptiest spot. The place is the *frame's* — the border is part
 * of the window on screen — and a window too big for the area is asked for the
 * size that fits first: half a window off the edge of the screen is not a window
 * a person can use, and placing it there hides the rest of it for good.
 *
 * A dialog is the exception, and it is the one that matters: the corner a cascade
 * starts in is not where a question goes — gcr's "Authentication required"
 * opened at the top-left of the screen reads as part of the wallpaper — so a
 * dialog is centered on its parent's screen, and each one already there pushes
 * the next one a step down-right so two prompts are two prompts. `placement` is
 * about the windows a person put on screen, not about the questions a program
 * asks. dwl centers its floats for the same reason (its map handler: cap, center,
 * then cascade). */
static void place_box(struct wm *wm, struct client *client, int width,
		int height) {
	struct output *output = place_output(wm, client);
	struct wlr_box area = place_area(wm, output);
	if (area.width <= 0 || area.height <= 0 || width < 1 || height < 1) {
		return;
	}

	int border = client_border(client);
	int title = client_titlebar(client);
	int fit_width = area.width - 2 * border;
	int fit_height = area.height - 2 * border - title;
	if (fit_width < 1) {
		fit_width = 1;
	}
	if (fit_height < 1) {
		fit_height = 1;
	}
	if (width > fit_width || height > fit_height) {
		width = width > fit_width ? fit_width : width;
		height = height > fit_height ? fit_height : height;
		client_set_size(client, width, height);
	}

	const int step = 40;
	int x, y;
	if (client->rule_float_pos == RULE_POS_ABSOLUTE) {
		// The rule's position is from the usable area's top-left corner, like
		// the placement the file's `placement` asks for; the fit below keeps
		// the frame inside the output
		x = area.x + client->rule_float_x;
		y = area.y + client->rule_float_y;
	} else if (client->rule_float_pos == RULE_POS_CENTER) {
		x = area.x + (area.width - width) / 2;
		y = area.y + (area.height - height) / 2;
	} else if (client_is_dialog(client)) {
		// The middle, plus a step for each dialog already on the screen: two
		// prompts are two prompts, not the same one twice
		int offset = floating_on(wm, output->wlr_output, client) * step;
		x = area.x + (area.width - width) / 2 + offset;
		y = area.y + (area.height - height) / 2 + offset;
	} else if (wm->placement == PLACEMENT_CURSOR) {
		x = wm->pointer_x;
		y = wm->pointer_y;
	} else if (wm->placement == PLACEMENT_CENTER) {
		x = area.x + (area.width - width) / 2;
		y = area.y + (area.height - height) / 2;
	} else if (wm->placement == PLACEMENT_AUTOMATIC && output != NULL) {
		// The grid is the frame's, which is what the other windows' frames are
		// compared against
		automatic_place(wm, client, output, area, width + 2 * border,
			height + 2 * border + title, &x, &y);
	} else {
		int offset = ((client->id - 1) % 8) * step;
		x = area.x + offset;
		y = area.y + offset;
	}

	int frame_width = width + 2 * border;
	int frame_height = height + 2 * border + title;
	if (x + frame_width > area.x + area.width) {
		x = area.x + area.width - frame_width;
	}
	if (y + frame_height > area.y + area.height) {
		y = area.y + area.height - frame_height;
	}
	if (x < area.x) {
		x = area.x;
	}
	if (y < area.y) {
		y = area.y;
	}
	// x and y are the frame's corner; the group's node is the surface's, and
	// the border and the bar are drawn outside it, to the left and above
	client_set_position(client, x + border, y + border + title);
}

/* The box a window is drawn in, as the setters leave it: where the group's node
 * is and the size the client was last configured to — the same box `state`
 * prints as `geom`. What the client draws may be smaller than that, which is
 * the difference client_frame_box() exists for.
 *
 * A box being drawn and a box being given are two different questions, and this
 * answers the first: a window in the middle of a slide has its node at the box
 * it is leaving, so the answer here is where it is on this frame and not where
 * it will be. A caller that wants the box the window is going to wants
 * `client->anim.to` while a slide runs (`workspace_switch()` did not, and slid
 * a window sent over from another workspace to the box it had there). The
 * setters write the node, so reading this after one gives the new box even
 * mid-slide: that is why the two `client_animation_start()` calls in
 * `float_box_apply()` and the one in `client_ask_box()` read it as a target
 * after moving the window and as a start before.
 *
 * A window nobody configured — one placed at the size it asked for, which is
 * every window that maps on a floating workspace — keeps its size in the
 * surface, and that is the size this answers: the configure is only one of the
 * two ways a window gets one. */
struct wlr_box drawn_box(struct client *client) {
	struct wlr_surface *surface = client_surface(client);
	return (struct wlr_box){
		.x = client->group->node.x,
		.y = client->group->node.y,
		.width = client->configured_width > 0 ? client->configured_width
			: (surface != NULL ? surface->current.width : 0),
		.height = client->configured_height > 0 ? client->configured_height
			: (surface != NULL ? surface->current.height : 0),
	};
}

/* A window the layout is not filling: its own size, placed by the rule above.
 * A `size` rule asks for that size instead, in the configure and in the box. */
void place_client(struct wm *wm, struct client *client) {
	struct wlr_surface *surface = client_surface(client);
	int width = client->rule_float_width > 0 ? client->rule_float_width
		: surface->current.width;
	int height = client->rule_float_height > 0 ? client->rule_float_height
		: surface->current.height;
	if (client->rule_float_width > 0 && client->rule_float_height > 0) {
		client_set_size(client, width, height);
	}
	place_box(wm, client, width, height);
}

/* The box a window has the first time it leaves the layout, and the box it has
 * every time after that. The first one is the size it asked for at map — a tiled
 * window was stretched to its tile, and the tile's box is the layout's answer,
 * not the window's — placed on its screen once. After that the box is the one it
 * kept: a float that was moved, resized or snapped comes back where the person
 * left it instead of being placed again, which is what makes a round through the
 * tiling (Super+f, Super+f) cost nothing. */
void float_box_apply(struct wm *wm, struct client *client) {
	// A float's own box is the content's, the bar is not in it
	client->bar_room = false;
	if (client->float_box_set) {
		// A copy: client_set_position() records the box it is given as the
		// window's own (`client_keep_float_box`), so reading the size out of the
		// field after the move would read the layout's size back
		struct wlr_box from = drawn_box(client);
		struct wlr_box box = client->float_box;
		client_set_position(client, box.x, box.y);
		client_set_size(client, box.width, box.height);
		client_animation_start(client, from, drawn_box(client));
		return;
	}
	int width = client->rule_float_width > 0 ? client->rule_float_width
		: client->wanted.width;
	int height = client->rule_float_height > 0 ? client->rule_float_height
		: client->wanted.height;
	if (width < 1 || height < 1) {
		struct wlr_surface *surface = client_surface(client);
		width = surface->current.width;
		height = surface->current.height;
	}
	if (width < 1 || height < 1) {
		return;
	}
	// Where it is drawn before the box changes: out of the layout a window
	// slides to the box it kept instead of jumping to it
	struct wlr_box from = drawn_box(client);
	// The size first: the frame is placed around the window it will be
	client_set_size(client, width, height);
	place_box(wm, client, width, height);
	client_animation_start(client, from, drawn_box(client));
}

/* The box the window is drawn in, kept as the float box it will come back to.
 * For a window a float rule is only waiting to be sure about: the box it was
 * drawn in at map is the box the rule keeps it in, and asking the placement
 * again when the title arrives would place the frame around a titlebar that
 * appeared in the meantime — the window would step down by the height of its
 * bar on the frame that names it. */
void float_box_remember(struct client *client) {
	if (client->group == NULL || !client->mapped) {
		return;
	}
	client->float_box = drawn_box(client);
	client->float_box_set = true;
}

/* The box a floating window has, kept for the next time it leaves the layout.
 * Called from the two setters, so every way a float changes its box — a drag, a
 * resize, `place`, a snap, the fit inside the screen — leaves the same record
 * behind, and nothing has to remember to call it. A tiled window, a maximized
 * one and one that has not mapped say nothing: their box is the layout's or the
 * state's, and it would overwrite the box a person made. */
void client_keep_float_box(struct client *client) {
	if (client->group == NULL || !client->floating || !client->mapped
			|| client->state != WINDOW_NORMAL) {
		return;
	}
	int width = client->configured_width;
	int height = client->configured_height;
	if (width < 1 || height < 1) {
		struct wlr_surface *surface = client_surface(client);
		width = surface->current.width;
		height = surface->current.height;
	}
	if (width < 1 || height < 1) {
		return;
	}
	client->float_box = (struct wlr_box){
		.x = client->group->node.x, .y = client->group->node.y,
		.width = width, .height = height,
	};
	client->float_box_set = true;
}

/* Where a window's box starts — and the one place the group is moved, so that the
 * menus hanging off it are placed again. A popup's place is computed once, from
 * where the window was at its first commit, and wlroots keeps it relative to the
 * window after that: without this, a window that moves leaves its menu behind,
 * half under the screen edge. dwl does the same recomputation on every geometry it
 * applies (its output_configure_scene loop over the popups). */
void client_set_position(struct client *client, int x, int y) {
	wlr_scene_node_set_position(&client->group->node, x, y);
	client_keep_float_box(client);
	// X11 has no "move": a window is where the server was told to put it, so a
	// move is a ConfigureWindow, and this is the one place the scene moves a
	// window. The size is the one the window has — a resize asks for its own
	// through client_set_size(), which carries the place with it — and telling X
	// is what keeps a menu, a tooltip or a dialog the client places relative to
	// itself where the window is, rather than at the corner the tiling left
	if (client->x11 != NULL) {
		// The size last asked for, not the one the surface still draws: a float
		// that comes back with a box of its own is moved with the size it was
		// just configured to, and the client answers that configure later
		struct wlr_surface *surface = client_surface(client);
		int width = client->configured_width > 0 ? client->configured_width
			: surface->current.width;
		int height = client->configured_height > 0 ? client->configured_height
			: surface->current.height;
		wlr_xwayland_surface_configure(client->x11, x, y, width, height);
	}
	popups_unconstrain(client);
	// The one place the group is moved is also the one place a window changes
	// screen: a bar shows the windows of the screen it is on
	foreign_toplevel_sync_output(client);
}

/* The output a window belongs to: the one its top-left corner is on, which is
 * where the layout put it. The corner and not the middle of the box, because the
 * box can be one configure behind the position: a window that is being told it
 * has a narrower tile still draws its old, wider self for a frame, and a middle
 * measured from that would fall on the output next door and take the window
 * there. A window dragged past the left or the top edge starts off the layout, so
 * then its middle decides — the screen that is showing it. */
struct output *output_of_client(struct wm *wm, struct client *client) {
	// No window is "the screen of the window with the focus" not answering, and
	// not a crash: the callers have their own fallback (the launcher's menu opens
	// on the first screen when nothing has the focus, which is a session whose
	// first key is the one that opens it)
	if (client == NULL) {
		return NULL;
	}
	int x = 0, y = 0;
	wlr_scene_node_coords(&client->group->node, &x, &y);
	struct wlr_output *wlr_output = wlr_output_layout_output_at(
		wm->output_layout, x, y);
	if (wlr_output == NULL) {
		struct wlr_surface *surface = client_surface(client);
		wlr_output = wlr_output_layout_output_at(wm->output_layout,
			x + surface->current.width / 2, y + surface->current.height / 2);
	}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->wlr_output == wlr_output) {
			return output;
		}
	}
	// Nothing on the layout: the first output that is drawing, because an
	// output that was switched off would take the window where nothing shows it
	return first_output(wm);
}

/* A screen a window has taken whole: a fullscreen window on this output. The
 * bars ask this before their strip answers, because a fullscreen window is a
 * person asking for the screen and a plate that slides out of its edge is the
 * compositor answering a question nobody asked. It is a window's state and not
 * its box: a maximized window is as big and is not this */
bool output_fullscreen(struct wm *wm, const struct output *output) {
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (client->state != WINDOW_FULLSCREEN
				|| !client_visible(wm, client)) {
			continue;
		}
		if (output_of_client(wm, client) == output) {
			return true;
		}
	}
	return false;
}

/* dwl's client_decorated(): whether a window is drawn with a frame at all. A
 * fullscreen window is the screen, and with `smart_border` a lone tiled window is
 * the desktop, so neither gets a frame, rounded corners or a shadow — an arc at
 * the edge of the desktop is a notch of backdrop in it. A floating window keeps
 * its frame whatever else is on screen: it is not part of the tiling the option
 * is about, and dwl draws it decorated too. The count is dwl's: the windows that
 * share the output and are neither floating nor fullscreen, the maximized one
 * included (it covers the others, it is not the only thing there). */
bool client_decorated(struct client *client) {
	struct wm *wm = client->wm;
	if (client->state == WINDOW_FULLSCREEN) {
		return false;
	}
	if (!wm->smart_border || client->floating) {
		return true;
	}
	struct output *output = output_of_client(wm, client);
	if (output == NULL) {
		return true;
	}
	int count = 0;
	struct client *other;
	wl_list_for_each(other, &wm->clients, link) {
		if (client_visible(wm, other) && !other->floating
				&& other->state != WINDOW_FULLSCREEN
				&& output_of_client(wm, other) == output) {
			count++;
		}
	}
	return count > 1;
}

/* The width of the frame, which is what the layout has to make room for: a
 * window without decorations is given the whole tile, so no ring of backdrop is
 * left around the only window on the screen. */
int client_border(struct client *client) {
	if (!client_decorated(client)) {
		return 0;
	}
	// A float may have a width of its own, or none at all: with a title bar
	// there is something else to see it by and to drag it by
	struct wm *wm = client->wm;
	if (client->floating && wm->float_border >= 0) {
		return wm->float_border;
	}
	return wm->border_width;
}

/* The box a tiled window's buffer gets: the tile less the border, which is drawn
 * outside the buffer — a window at the output's edge would otherwise have its
 * frame off screen — and never less than a pixel. */
static struct wlr_box tile_buffer(struct wm *wm, struct client *client,
		struct wlr_box tile) {
	int border = client_border(client);
	// The bar is above the tile, not in it: `titlebar = all` takes its height
	// off the top of every tile, and the window below keeps the rest
	int title = client_titlebar(client);
	tile.x += border;
	tile.y += border + title;
	tile.width -= 2 * border;
	tile.height -= 2 * border + title;
	if (tile.width <= 0) {
		tile.width = 1;
	}
	if (tile.height <= 0) {
		tile.height = 1;
	}
	return tile;
}

/* The one place a window is given a box: where its node goes, the size in the
 * configure, and the record of what was asked. The record is what keeps the
 * frame where the layout put it when the client answers with something smaller
 * (see client_frame_box()). */
static void client_ask_box(struct client *client, struct wlr_box box) {
	// Where it is drawn before the setters move it: the slide starts there and
	// not at the box the client is being configured to
	struct wlr_box from = drawn_box(client);
	const bool had_box = client->has_box;
	client_set_position(client, box.x, box.y);
	client_set_size(client, box.width, box.height);
	client->asked = box;
	// The first box is where the window appears: a window that maps in a tile
	// must not fly there from (0, 0) with the size its buffer had before the
	// layout placed it. From the next box on, the layout's move is animated.
	if (had_box) {
		client_animation_start(client, from, box);
	}
}

/* One window, given a tile: the size it is configured to and where its group
 * goes. Only a window whose size really changes has a commit to wait for — a
 * configure with the size it already has needs no ack, and the command that
 * asked for the arrangement would wait for one that never comes. The size to
 * compare against is the one last configured, not the one the client drew: a
 * client that rounds itself to its own grid (foot) draws smaller than its box,
 * so compared against the drawing every arrange would look like a resize.
 *
 * The layouts under src/layout/ are the callers: they decide the boxes, and this
 * is the one place a box turns into a configure and a node. */
void client_place_tile(struct wm *wm, struct client *client,
		struct wlr_box tile) {
	struct wlr_box buffer = tile_buffer(wm, client, tile);
	bool resized = buffer.width != client->configured_width
		|| buffer.height != client->configured_height;
	// The window is in the layout, and the configure that gives it the tile is
	// the one that says so: a client that rounds itself to its own grid (foot)
	// stops doing it, and fills the box it is given
	client_set_tiled(client, true);
	// A tile does not leave the bar's room for a `titlebar = float` window
	client->bar_room = false;
	client_ask_box(client, buffer);
	if (resized && !client->arrange_pending) {
		// The commit that acks is the first one the client makes after the
		// configure, and the count is of the commits handled so far — except
		// when the arrange itself runs inside that client's own commit: the
		// commit is counted once this handler returns and cannot answer what it
		// caused
		client->arrange_ack = client->commit_count
			+ (wm->arranging_client == client->id ? 1 : 0);
		client->arrange_pending = true;
		wm->arrange_pending++;
	}
}

/* Super+f: the focused window leaves the layout, or joins it again. Out of the
 * layout it gets the box it keeps — the size it asked for at map the first time,
 * the one it was left at after that — and back in the layout the tile gives it
 * another; nothing is remembered in that direction, the tile is the answer.
 *
 * dwl's togglefloating() keeps the box the window had, which makes every exit
 * from the layout the tile's (a window two thirds of the screen wide, at the
 * tile's corner) and forgets what the person did with it. The box a float has is
 * the float's, so it is kept here instead; see
 * docs/design-decisions/float-box-as-state.md in the project root. */
void client_set_floating(struct wm *wm, struct client *client, bool floating) {
	if (client == NULL || client->floating == floating) {
		return;
	}
	client->floating = floating;
	if (!client->floating) {
		// Back in the layout: the layout gives the geometry, not the snap
		client->snapped = false;
		// ...and at the end of the tiling order, so the windows that stayed
		// there keep the slots they had instead of making room in the middle
		// (a window floated out of the master column came back to it and moved
		// every tile twice). Before the state, so the arrange() it runs already
		// has the window where it belongs and there is one configure per
		// window and not two in the same tick
		client_join_layout(wm, client);
		// ...and not the state either: maximize and fullscreen are the
		// window's and not the flag's, and the layout places only windows whose
		// state is normal. A window that went float, filled the screen and left
		// the float again kept the state, so it went on filling it and the key
		// looked like it did nothing
		if (client->state != WINDOW_NORMAL) {
			client_set_state(wm, client, WINDOW_NORMAL);
		}
		// arrange() puts it back in its tile, and says so in that configure
	} else {
		// Out of the layout, so nothing is adjacent to it any more: a client
		// that has to round its floating window to its own grid may do it
		// again from this configure on
		client_set_tiled(client, false);
		// And the box it has out there: the one it kept, or its own size placed
		// once. Before the arrange() below, so what is written to `state` and
		// drawn is the box it will have and not the tile it just left
		float_box_apply(wm, client);
	}
	if (wm->wm_mode) {
		wlr_log(WLR_DEBUG, "wet: client %d %s", client->id,
			client->floating ? "floating" : "tiled");
	}
	arrange(wm);
	// The decorations follow what the window is and not the box it has: a window
	// that just became floating gets the bar `titlebar = float` gives it, and a
	// tiled one loses it, without waiting for a resize
	client_apply_effects(client);
}

void toggle_floating(struct wm *wm) {
	struct client *client = find_client(wm, wm->focused);
	if (client == NULL) {
		return;
	}
	client_set_floating(wm, client, !client->floating);
}

bool client_move_output(struct wm *wm, struct client *client, const char *name) {
	if (client == NULL || !client->mapped || name == NULL || name[0] == '\0') {
		return false;
	}
	struct output *target = NULL;
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (strcmp(output->wlr_output->name, name) == 0) {
			target = output;
			break;
		}
	}
	if (target == NULL || target->off || !target->wlr_output->enabled) {
		return false;
	}
	if (output_of_client(wm, client) == target) {
		return true;
	}
	struct wlr_box area = place_area(wm, target);
	if (area.width <= 0 || area.height <= 0) {
		return false;
	}
	if (client->floating
			|| wm->workspaces[client->workspace - 1].layout == LAYOUT_FLOAT) {
		struct wlr_box from = drawn_box(client);
		int width = from.width > 0 ? from.width : 1;
		int height = from.height > 0 ? from.height : 1;
		int x = area.x + (area.width - width) / 2;
		int y = area.y + (area.height - height) / 2;
		if (x + width > area.x + area.width) {
			x = area.x + area.width - width;
		}
		if (y + height > area.y + area.height) {
			y = area.y + area.height - height;
		}
		if (x < area.x) {
			x = area.x;
		}
		if (y < area.y) {
			y = area.y;
		}
		client_set_position(client, x, y);
	} else {
		struct wlr_box tile = layout_box(wm, target);
		if (tile.width <= 0 || tile.height <= 0) {
			tile = area;
		}
		client_set_position(client, tile.x, tile.y);
	}
	arrange(wm);
	return true;
}

/* dwl's setmfact(): the master column as a fraction of the width, moved by a
 * step in percent and clamped where dwl clamps it — a column of nothing is a
 * window nobody can see, and all of it leaves the stack no width at all. */
void set_mfact(struct wm *wm, int step) {
	struct workspace *workspace = current_workspace(wm);
	float mfact = workspace->mfact + step / 100.0f;
	if (mfact < 0.10f) {
		mfact = 0.10f;
	}
	if (mfact > 0.90f) {
		mfact = 0.90f;
	}
	if (mfact == workspace->mfact) {
		return;
	}
	workspace->mfact = mfact;
	arrange(wm);
}

/* dwl's incnmaster(): how many windows the master column holds. 0 is every
 * window in the stack — a column of full-width rows — and more than there are
 * windows leaves the column with the windows it has. */
void inc_nmaster(struct wm *wm, int step) {
	struct workspace *workspace = current_workspace(wm);
	int nmaster = workspace->nmaster + step;
	if (nmaster < 0) {
		nmaster = 0;
	}
	if (nmaster == workspace->nmaster) {
		return;
	}
	workspace->nmaster = nmaster;
	arrange(wm);
}

/* The first window the layout would put in the master column, from `start` on:
 * the predicate layout_tile() places by, so zoom moves a window to where the
 * layout already looks. */
static struct client *tiled_from(struct wm *wm, struct wl_list *start,
		struct output *output) {
	struct wl_list *link = start;
	while (link != &wm->clients) {
		struct client *client = wl_container_of(link, client, link);
		link = link->next;
		// A window waiting for the title its rules ask about is not in the
		// layout, so it is in no tile — the master included
		if (client_visible(wm, client) && !client->floating
				&& !client->rules_wait
				&& client->state == WINDOW_NORMAL
				&& output_of_client(wm, client) == output) {
			return client;
		}
	}
	return NULL;
}

/* Whether the layout draws this window in the master column: the first tiled
 * window of its output. The head of `wm->clients` is not the same thing — a
 * floating window joins there under `new_window = master`, and the layout skips
 * it — so this is what asks the layout's own question. */
bool client_is_master(struct wm *wm, struct client *client) {
	if (client->floating || client->state != WINDOW_NORMAL) {
		return false;
	}
	struct output *output = output_of_client(wm, client);
	return output != NULL
		&& tiled_from(wm, wm->clients.next, output) == client;
}

/* dwl's zoom(): the focused window takes the master column, and when it holds it
 * already, the next tiled one does — so the key walks the stack through the
 * master instead of doing nothing on the second press. The list is what the
 * layout reads, newest first, so being the master is being its head. */
void zoom(struct wm *wm) {
	struct client *client = find_client(wm, wm->focused);
	if (client == NULL || !client_visible(wm, client) || client->floating
			|| client->rules_wait || client->state != WINDOW_NORMAL) {
		return;
	}
	struct output *output = output_of_client(wm, client);
	struct client *master = tiled_from(wm, wm->clients.next, output);
	if (master == NULL) {
		return;
	}
	struct client *target = client == master
		? tiled_from(wm, master->link.next, output) : client;
	if (target == NULL || target == master) {
		return;
	}
	wl_list_remove(&target->link);
	wl_list_insert(&wm->clients, &target->link);
	arrange(wm);
}

/* The box a state gives a window: the whole output for fullscreen, the output
 * minus what the layer surfaces reserved for maximize. `border` is the ring the
 * window keeps — none when fullscreen, so the window is the screen. */
static struct wlr_box state_box(struct wm *wm, struct client *client) {
	struct output *output = output_of_client(wm, client);
	struct wlr_box box = {0};
	if (output == NULL) {
		return box;
	}
	if (client->state == WINDOW_MAXIMIZED) {
		box = output->usable;
	}
	if (box.width <= 0 || box.height <= 0) {
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &box);
	}
	int border = client_border(client);
	// A maximized window keeps its bar, above it and off the top of the screen's
	// box: the double click that filled the screen is what empties it again
	int title = client_titlebar(client);
	box.x += border;
	box.y += border + title;
	box.width -= 2 * border;
	box.height -= 2 * border + title;
	if (box.width <= 0 || box.height <= 0) {
		box.width = 1;
		box.height = 1;
	}
	return box;
}

/* Puts the window where its state says it goes, in the same configure that says
 * the state: a client that honours xdg-shell has nothing left to guess. Public
 * because a window that maps in one of the two states asks here again: the
 * configure sent before its first commit is one it may have drawn past, and the
 * layout does not place a window a state owns (`handle_client_map()`). */
void client_apply_state(struct wm *wm, struct client *client) {
	client_ask_box(client, state_box(wm, client));
}

/* An X11 window's own geometry request, which is the client's ConfigureRequest:
 * ICCCM says the WM answers it, and a client that is not answered waits for a
 * ConfigureNotify that never comes — libXt gives up after five seconds, and that
 * is what a bare `xterm` spent before its window appeared
 * (XtMakeGeometryRequest()). dwl's configurex11() is the decision here as well:
 * the layout's box for a window the layout places (a client does not get to
 * overrule the tiling with where it remembers being), the box it asked for for a
 * floating one (that is how an X11 client resizes itself), and for a window that
 * is not on screen yet the question echoed back, because there is no box of the
 * layout's to grant and the size it asked for is the size it has. */
void client_apply_configure_request(struct wm *wm, struct client *client,
		struct wlr_box box) {
	struct wlr_surface *surface = client_surface(client);

	if (client->state != WINDOW_NORMAL) {
		// The screen is not the client's to resize, but an answer is still owed,
		// and the answer is the box its state gives it
		client_apply_state(wm, client);
		return;
	}
	if (surface == NULL || !surface->mapped || client->group == NULL) {
		client->configured_width = box.width;
		client->configured_height = box.height;
		wlr_xwayland_surface_configure(client->x11, box.x, box.y, box.width,
			box.height);
		return;
	}
	if (client->floating) {
		// Its box, where it asked for it: client_ask_box() is the one place the
		// scene moves a window and X is told, so the position needs no second call
		client_ask_box(client, box);
		return;
	}
	arrange(wm);
}

/* Maximized and fullscreen are the same move with a different box, so they are
 * one function: what the window was is remembered (the NORMAL box, and the state
 * fullscreen goes back to), the state goes to the client in the configure, and
 * the way out puts the box back — for a tiled window the layout does that on the
 * next arrange(), a floating one keeps the box it was given.
 *
 * They are exclusive: a window cannot be maximized and fullscreen at once, and
 * asking for one leaves the other. Leaving fullscreen goes back to what it was
 * before, so a maximized window that went fullscreen comes back maximized. */
void client_set_state(struct wm *wm, struct client *client,
		enum window_state state) {
	if (client->state == state) {
		// The protocol wants an answer to every request, including one that
		// changes nothing — and one that arrives before the client's first
		// commit gets it from the initial configure
		client_schedule_configure(client);
		return;
	}
	if (client->toplevel != NULL && !client->toplevel->base->initialized) {
		// A request before the client's first commit: there is no configure to
		// answer it with (wlroots asserts on an uninitialized surface), and a
		// window that has not mapped has no box for a state to take. The initial
		// configure gives it the layout's, and a toolkit that still wants the
		// state asks again once it is on screen
		return;
	}
	struct wlr_surface *surface = client_surface(client);
	if (client->state == WINDOW_NORMAL) {
		client->restore = (struct wlr_box){ .x = client->group->node.x,
			.y = client->group->node.y, .width = surface->current.width,
			.height = surface->current.height };
	}
	if (state == WINDOW_FULLSCREEN) {
		client->previous_state = client->state;
	}
	client->state = state;
	if (state != WINDOW_NORMAL) {
		// The half a snap gave up its geometry for is not the state's box
		client->snapped = false;
	}
	if (client->x11 != NULL) {
		// The X11 side of the same two states: the window is told, and the WM
		// gives it the box
		wlr_xwayland_surface_set_fullscreen(client->x11,
			state == WINDOW_FULLSCREEN);
		wlr_xwayland_surface_set_maximized(client->x11,
			state == WINDOW_MAXIMIZED, state == WINDOW_MAXIMIZED);
	} else {
		wlr_xdg_toplevel_set_fullscreen(client->toplevel,
			state == WINDOW_FULLSCREEN);
		wlr_xdg_toplevel_set_maximized(client->toplevel,
			state == WINDOW_MAXIMIZED);
	}
	// A bar draws the two states as a button that is pressed, and the key that
	// set them is not the only way in: `fullscreen` on the list is the same call
	foreign_toplevel_update(client);

	if (state == WINDOW_NORMAL) {
		// The saved box is for the windows the layout does not place: a
		// floating one, or every window of a workspace laid out floating
		// (arrange() leaves those alone, so it is theirs to keep). A window
		// the layout places gets its box from arrange(), and asking the saved
		// one first is a configure arrange() undoes before either is sent —
		// with both in the same pass the client is told the size it already
		// has, so it has nothing to commit, and the ack `place()` waits for
		// (and the channel's reply behind it) never comes
		if (client->floating
				|| current_workspace(wm)->layout == LAYOUT_FLOAT) {
			client_ask_box(client, client->restore);
		}
		arrange(wm);
	} else {
		// Maximized and fullscreen are states of their own, and a window that
		// fills the screen is not in a grid any more (for a tiled window the
		// next arrange() says it again)
		client_set_tiled(client, false);
		client_apply_state(wm, client);
		// Above the rest of its workspace: covering it is the point, and the
		// stack knows which class the window just joined
		restack(wm);
	}
	client_schedule_configure(client);
	client_apply_effects(client);
	// A window that stops being the only thing on its output says so to the
	// others: with `smart_border` their frames are drawn for a count this one
	// has just changed, and the layout they were given is the same
	effects_refresh_frames(wm);
	// `state` has a word for this, and it is the file a bar reads: a tiled
	// window that goes back to normal is laid out again and `arrange()` writes
	// it, but maximize and fullscreen keep the box they were given and take no
	// such step, so the state is what has nothing else to write it. The state
	// alone: the config this window has not touched is not written again
	runtime_state_changed(wm);
	// A fullscreen window is the one that holds the clock on its own, and this
	// is the only place that state changes: maximize does not, but telling the
	// session twice for one of the two costs a comparison
	idle_sync(wm);
	if (wm->wm_mode) {
		wlr_log(WLR_DEBUG, "wet: client %d state %d", client->id,
			(int)state);
	}
}

void toggle_fullscreen(struct wm *wm) {
	struct client *client = find_client(wm, wm->focused);
	if (client == NULL) {
		return;
	}
	if (client->state == WINDOW_FULLSCREEN) {
		client_set_state(wm, client, client->previous_state);
	} else {
		client_set_state(wm, client, WINDOW_FULLSCREEN);
	}
}

void toggle_maximize(struct wm *wm) {
	struct client *client = find_client(wm, wm->focused);
	if (client == NULL || client->state == WINDOW_FULLSCREEN) {
		return;
	}
	client_set_state(wm, client,
		client->state == WINDOW_MAXIMIZED ? WINDOW_NORMAL
			: WINDOW_MAXIMIZED);
}

/* A window the tile placed, on a workspace that is now laid out floating: the
 * bar is the difference between the two, and it is a height the tile did not
 * leave. `titlebar = float` gives a tile no bar and a float one, so the box has
 * to give that height back — the surface moves down by it and shrinks by it, and
 * the frame around them lands where the tile was instead of one bar higher, off
 * the screen for a window at the top edge. The frame is rebuilt for the same
 * reason: nothing else would, `effects_refresh_frames()` only walks the windows
 * `smart_border` changed.
 *
 * A window that already wears its bar (`titlebar = all`), a float with a box of
 * its own, one still waiting for the title its rules ask about, one in a cell of
 * the bar, one on another workspace and one that is maximized or fullscreen are
 * all left alone: their boxes are not a tile's, and `titlebar = float` says
 * nothing about them. */
static void float_bar_make_room(struct wm *wm, struct client *client) {
	if (!client->mapped || client->floating || client->rules_wait
			|| client->minimized || client->state != WINDOW_NORMAL
			|| client->workspace != wm->workspace) {
		return;
	}
	if (client_titlebar_mode(client) != TITLEBAR_FLOAT) {
		return;
	}
	int bar = client_titlebar(client);
	if (bar <= 0) {
		return;
	}
	// The box is the room the window has already given: this window on the
	// second arrange() of the same layout is one with the bar's height taken
	// off, and taking it off again on every window that maps or closes — or on
	// every return from fullscreen, where the bar's node was destroyed and the
	// restore box already has the room — is what this answers
	if (client->bar_room) {
		return;
	}
	struct wlr_box box = drawn_box(client);
	if (box.height - bar < 1) {
		return;
	}
	client_set_position(client, box.x, box.y + bar);
	client_set_size(client, box.width, box.height - bar);
	client->bar_room = true;
	// ...and the frame, which nothing else would rebuild: this branch used to
	// leave it to `effects_refresh_frames()`, which walks a window only under
	// `smart_border` and only when `client->decorated` changed
	client_apply_effects(client);
}

void arrange(struct wm *wm) {
	struct workspace *workspace = current_workspace(wm);
	if (wm->shutting_down) {
		return;
	}
	// The boxes are about to change, and with them what the layout did to every
	// window: `state` is written here because this is where a layout change, a
	// new window and a workspace switch all arrive
	runtime_changed(wm);
	// `session` carries the workspaces' layout, mfact and nmaster and each
	// window's workspace, output and float flag: the same events change it
	runtime_session_changed(wm);
	// A workspace switch, a window that maps or is minimized: every one of them
	// can change which app a rule keeps the session awake for, and this is where
	// they all arrive (see rule_inhibits())
	idle_sync(wm);
	// Which windows are floating, and which workspace they are on, decides the
	// stack and not the box, so it is settled before the boxes are handed out
	restack(wm);		if (workspace->layout == LAYOUT_FLOAT) {
			// Float keeps the boxes the windows have, so there is nothing to place —
			// but they are all floating now, and a window told it is tiled would go
			// on filling whatever box it was given instead of rounding itself
			struct client *client;
			wl_list_for_each(client, &wm->clients, link) {
				client_set_tiled(client, false);
				// ...and a window that a tile placed is drawn as a float, which
				// is a bar it did not wear a frame ago: the frame is rebuilt
				// around it and the box gives the bar its room
				float_bar_make_room(wm, client);
			}
			// Every window is floating now, so a window that was undecorated as the
			// only tiled one has a frame again
			effects_refresh_frames(wm);
			// ...and the state is written again, for the reason the tiled path
			// below says: the one at the top of this function was written before a
			// single box was handed out, and this branch hands out some — the bar's
			// height off the top of every window that wears one now
			runtime_state_changed(wm);
			// A window raised itself while it was placed; the vignette goes over
			// whatever the restack left on top
			vignette_refresh(wm);
			return;
		}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->off) {
			// Nothing is drawn there, so no window belongs on it
			continue;
		}
		layout_apply(workspace->layout, wm, output);
	}
	// The boxes are handed out; the frames that were drawn for another set of
	// windows are not
	effects_refresh_frames(wm);
	// ...and the state is written again, because the one at the top of this
	// function was written before a single box was handed out: a switch reads as
	// every window of the new workspace still in the box it had on the old one,
	// which is the one thing `state` is asked to say and the one it had wrong
	runtime_state_changed(wm);
	// Last, and above the boxes: the vignette is drawn over every window the
	// restack put on top, and under the plates that raised themselves
	vignette_refresh(wm);
}

/* The theme the session's pictures come from. It lives here because it is the
 * session's answer and not one plate's: the bar's icons, the message plate's and
 * the menu's rows are one machine's icons, and a bar and a menu that named
 * different themes would be two desktops. GTK's `settings.ini` is where every bar
 * reads the desktop's choice, and `hicolor` is the theme every other inherits, so
 * a machine that says nothing still has the specification's fallback */
void wm_icon_theme_name(struct wm *wm, char *out, size_t len) {
	if (wm->config.icon_theme[0] != '\0') {
		snprintf(out, len, "%s", wm->config.icon_theme);
		return;
	}
	snprintf(out, len, "hicolor");
	const char *home = getenv("HOME");
	if (home == NULL) {
		return;
	}
	char path[PATH_MAX];
	snprintf(path, sizeof(path), "%s/.config/gtk-3.0/settings.ini", home);
	FILE *file = fopen(path, "r");
	if (file == NULL) {
		return;
	}
	char line[512];
	while (fgets(line, sizeof(line), file) != NULL) {
		if (strncmp(line, "gtk-icon-theme-name", 19) != 0) {
			continue;
		}
		char *value = strchr(line, '=');
		if (value == NULL) {
			continue;
		}
		value++;
		while (*value == ' ' || *value == '\t') {
			value++;
		}
		value[strcspn(value, "\r\n")] = '\0';
		if (*value == '"' || *value == '\'') {
			value++;
			value[strcspn(value, "\"'")] = '\0';
		}
		if (*value != '\0') {
			snprintf(out, len, "%s", value);
		}
		break;
	}
	fclose(file);
}
