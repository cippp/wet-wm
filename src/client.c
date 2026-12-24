/*
 * A toplevel's life: the client from the moment its surface exists to the
 * moment it goes, its decorations (server side, both protocols), and the commits
 * that resize it or change it.
 */
#include "wm.h"

#include <wlr/util/log.h>

#include "infobar.h"
#include "thumbnail.h"

/* What the scene is drawing, and therefore what can be focused, clicked, laid
 * out or swapped with: the window is mapped and it is on the workspace that is
 * on screen. Every decision about a window goes through this, so a hidden
 * workspace needs no second list of windows — it is the same one, filtered. */
bool client_visible(struct wm *wm, struct client *client) {
	return client->mapped && client->workspace == wm->workspace
		&& !client->minimized && !client->rules_hidden;
}

/* Off the screen on purpose: the window is not drawn, the layout does not count
 * it and the focus cannot land on it, and the infobar carries a cell that brings
 * it back. The box is kept (`float_box`), so it comes back where it was.
 *
 * Only a float: a tiled window's box is the layout's answer, and taking it out of
 * the tile is what `send` to another workspace already is. And only with a bar to
 * come back from — with `infobar` off there would be no way back at all. */
/* Whether a press that minimizes this window would get anywhere, without
 * saying anything about it: the bar draws the button only when the answer is
 * yes, so the menu of buttons is this window's answer and not a table. It is
 * one predicate for the two callers — the press and the bar — because a button
 * offered and then refused is worse than a button that was not there. */
bool client_can_minimize(struct wm *wm, struct client *client) {
	if (client == NULL || !client->mapped) {
		return false;
	}
	// A window is the layout's unless it floats: its own flag, or a workspace
	// laid out floating, which arrange() leaves alone too
	if (!client->floating && wm->workspaces[client->workspace - 1].layout
			!= LAYOUT_FLOAT) {
		return false;
	}
	if (!wm->config.infobar_shown) {
		return false;
	}
	return wm->infobar.taskbar_count < INFOBAR_TASKBAR;
}

/* Pinned to the infobar: its cell is drawn on every workspace and a press on
 * it shows the window's workspace and focuses it. The window itself stays on
 * its workspace — this is a shortcut to it, not a window drawn everywhere. */
bool client_set_sticky(struct wm *wm, struct client *client, bool sticky) {
	if (client == NULL || !client->mapped) {
		return false;
	}
	if (client->sticky == sticky) {
		return true;
	}
	if (sticky && !wm->config.infobar_shown) {
		wlr_log(WLR_INFO, "wet: no infobar, so there is no cell for a "
				"sticky window");
		return false;
	}
	client->sticky = sticky;
	infobar_taskbar(wm);
	client_titlebar_icon_update(client);
	runtime_changed(wm);
	return true;
}

bool client_set_minimized(struct wm *wm, struct client *client,
		bool minimized) {
	if (client == NULL || !client->mapped
			|| client->minimized == minimized) {
		return client != NULL && client->minimized == minimized;
	}
	if (minimized && !client_can_minimize(wm, client)) {
		// Why it did not happen, for the key and for the channel: the bar's
		// button is not drawn at all in this state
		if (!client->floating && wm->workspaces[client->workspace - 1].layout
				!= LAYOUT_FLOAT) {
			wlr_log(WLR_DEBUG, "wet: client %d is tiled, so it is not "
				"minimized: the tile is the layout's", client->id);
		} else if (!wm->config.infobar_shown) {
			wlr_log(WLR_INFO, "wet: no infobar, so there is no way back "
				"for a minimized window");
		} else {
			wlr_log(WLR_INFO, "wet: the bar is full of minimized windows "
				"(%d), so client %d stays where it is",
				INFOBAR_TASKBAR, client->id);
		}
		return false;
	}
	// The cell's picture is the window as it looks now, rendered from its own
	// node at the cell's size before anything moves or disables it. One-shot
	// and static: the window is going off the screen, and without a render the
	// cell falls back to the application icon
	if (minimized) {
		if (client->taskbar_thumb != NULL) {
			wlr_buffer_drop(client->taskbar_thumb);
			client->taskbar_thumb = NULL;
		}
		int size = wm->config.icon_size;
		struct wlr_box extents;
		if (size > 0 && wlr_scene_node_get_extents(&client->group->node,
				&extents) && extents.width > 0 && extents.height > 0) {
			int longest = extents.width > extents.height
				? extents.width : extents.height;
			client->taskbar_thumb = thumbnail_capture(&client->group->node,
				wm->renderer, wm->allocator,
				wl_display_get_event_loop(wm->display),
				(double)size / (double)longest);
		}
	}
	// The box the window is drawn in, read before anything moves: where a
	// minimize starts and where a restore ends. A window that is away has its
	// node at the box it kept, so the answer is the box it comes back to
	struct wlr_box box = drawn_box(client);
	// The cell is the other end of the slide. A restore reads it before the row
	// gives it up; a minimize reads it after the row has grown it
	struct wlr_box cell;
	bool has_cell = !minimized && infobar_taskbar_cell(wm, client, &cell);

	client->minimized = minimized;
	// A pop belongs to the cell just landed in; a state change is a new gesture
	// and the cell it belonged to is gone or about to appear
	client->taskbar_pop_ms = 0;
	if (minimized) {
		// The cell is its only picture now, so nothing will ack the configure
		// it had in flight: see client_arrange_abandon()
		client_arrange_abandon(client);
	}
	if (minimized && wm->focused == client->id) {
		// The keyboard cannot stay on a surface nobody can see: it goes to
		// the next window of the workspace, or nowhere
		wm_set_focus(wm, workspace_top(wm));
	}
	foreign_toplevel_update(client);
	infobar_taskbar(wm);
	if (!minimized && client->taskbar_thumb != NULL) {
		wlr_buffer_drop(client->taskbar_thumb);
		client->taskbar_thumb = NULL;
	}

	if (minimized) {
		has_cell = infobar_taskbar_cell(wm, client, &cell);
		// The window is drawn on its way into the cell, and the cell is what
		// stays: the slide stops on a frame nobody can tell from the cell. No
		// cell, or no animation, and the group goes on this frame instead
		if (!has_cell || !client_animation_minimize(client, box, cell)) {
			wlr_scene_node_set_enabled(&client->group->node, false);
		}
		return true;
	}

	// Coming back: the group is off the scene and is put on it for the slide
	// to grow from the cell's square
	wlr_scene_node_set_enabled(&client->group->node, true);
	if (!has_cell || !client_animation_restore(client, cell, box)) {
		// Nothing to slide from: the window is back at once, with the frame
		// built for the box it has (a minimize that had an animation left it
		// built around the cell)
		client_apply_effects(client);
	}
	return true;
}

/* A window asked to be brought forward while it was not on screen: it is not
 * brought, the screen under the person typing is not taken from them, but it is
 * not dropped either — the infobar shows its name, and the press on that cell is
 * what moves the screen to it. */
void client_set_urgent(struct wm *wm, struct client *client, bool urgent) {
	if (client->urgent == urgent) {
		return;
	}
	client->urgent = urgent;
	infobar_urgent(wm);
}

/* The difference between the two shells, in the three places everything else
 * asks about: the surface, the name the rules and a bar read, and the title. An
 * X11 window has the class and instance instead of an app_id — dwl's appid()
 * takes the class and falls back to the instance, which is what a rule written
 * for `XTerm` matches — and "" for a window that has said neither yet. */
struct wlr_surface *client_surface(struct client *client) {
	if (client->toplevel != NULL) {
		return client->toplevel->base->surface;
	}
	return client->x11 != NULL ? client->x11->surface : NULL;
}

const char *client_app_id(struct client *client) {
	if (client->toplevel != NULL) {
		return client->toplevel->app_id != NULL ? client->toplevel->app_id : "";
	}
	if (client->x11 == NULL) {
		return "";
	}
	if (client->x11->class != NULL) {
		return client->x11->class;
	}
	return client->x11->instance != NULL ? client->x11->instance : "";
}

const char *client_title(struct client *client) {
	if (client->toplevel != NULL) {
		return client->toplevel->title != NULL ? client->toplevel->title : "";
	}
	if (client->x11 == NULL || client->x11->title == NULL) {
		return "";
	}
	return client->x11->title;
}

/* A size, wherever the window lives. xdg-shell has a configure of its own for
 * it; X11 has one ConfigureWindow message, and it carries the place as well, so
 * the window is told both where the scene put it and how big it is — which is
 * also what keeps an X11 client's own idea of where it is (its menus, its
 * tooltips) in step with the tiling. */
void client_set_size(struct client *client, int width, int height) {
	client->configured_width = width;
	client->configured_height = height;
	// A float that is resized keeps the new size as its box (see
	// client_keep_float_box()); a tiled window's size is the layout's
	client_keep_float_box(client);
	if (client->toplevel != NULL) {
		wlr_xdg_toplevel_set_size(client->toplevel, width, height);
		return;
	}
	if (client->x11 != NULL) {
		wlr_xwayland_surface_configure(client->x11, client->group->node.x,
			client->group->node.y, width, height);
	}
}

void client_send_close(struct client *client) {
	if (client == NULL) {
		return;
	}
	// Whether the window then goes away is the client's answer: a client that
	// ignores the request is still closed, and this line is what a scenario
	// can see of the request itself
	wlr_log(WLR_DEBUG, "wet: client %d close requested", client->id);
	if (client->toplevel != NULL) {
		wlr_xdg_toplevel_send_close(client->toplevel);
	} else if (client->x11 != NULL) {
		// WM_DELETE_WINDOW, which is the same request the xdg protocol's close
		// is: the client decides, and saves what it has open
		wlr_xwayland_surface_close(client->x11);
	}
}

/* The window that opened this one, if it is one of ours: `set_transient_for`
 * names a toplevel, and the client list is the way back to the window the WM
 * knows — its workspace, its output, and the place the dialog belongs over. */
struct client *client_parent(struct wm *wm, struct client *client) {
	struct client *other;

	if (client->x11 != NULL) {
		struct wlr_xwayland_surface *parent = client->x11->parent;
		if (parent == NULL) {
			return NULL;
		}
		wl_list_for_each(other, &wm->clients, link) {
			if (other != client && other->x11 == parent) {
				return other;
			}
		}
		return NULL;
	}

	struct wlr_xdg_toplevel *parent = client->toplevel->parent;
	if (parent == NULL) {
		return NULL;
	}
	wl_list_for_each(other, &wm->clients, link) {
		if (other != client && other->toplevel == parent) {
			return other;
		}
	}
	return NULL;
}

/* A dialog, which no layout can hold: a window another window opened for itself
 * (a question, a file chooser, a prompt — gcr's "Authentication required" is
 * one), or a window that asked for a size it cannot be given (`min_size` equal
 * to `max_size` on an axis, which is how a toolkit says "this box is the box").
 *
 * dwl's client_is_float_type() asks the same two questions, and the answer has to
 * be the same or a compositor stretches a box that was measured for a sentence
 * and cut a password field off the bottom of it. Everything else is the layout's,
 * so a rule in the config is still what decides about the windows that are not
 * dialogs. */
bool client_is_dialog(struct client *client) {
	if (client->x11 != NULL) {
		// The same two questions through ICCCM's size hints: a transient for
		// another window, or a fixed size (min and max equal on an axis)
		if (client->x11->parent != NULL) {
			return true;
		}
		xcb_size_hints_t *hints = client->x11->size_hints;
		if (hints == NULL
				|| !(hints->flags & XCB_ICCCM_SIZE_HINT_P_MIN_SIZE)
				|| !(hints->flags & XCB_ICCCM_SIZE_HINT_P_MAX_SIZE)) {
			return false;
		}
		return hints->min_width > 0 && hints->min_height > 0
			&& (hints->min_width == hints->max_width
				|| hints->min_height == hints->max_height);
	}

	const struct wlr_xdg_toplevel_state *state = &client->toplevel->current;

	if (client->toplevel->parent != NULL) {
		return true;
	}
	return state->min_width > 0 && state->min_height > 0
		&& (state->min_width == state->max_width
			|| state->min_height == state->max_height);
}

/* Applies the effects the scenario asked for to one window, in rendering order:
 * the blur of the backdrop, then the shadow, then the border, then the window
 * itself. The group's children are re-created in that order every time, because
 * the scene renders them in insertion order — and the order is dwl's, where the
 * blur is lowered below the shadow: the blur then samples the backdrop and not
 * the shadow, which is what makes a capture of a blurred window mean the same
 * thing in both compositors. */
/* wp-fractional-scale-v1: the preferred scale is the output's, and it is said to
 * every surface that exists when the output's scale changes (cmd_output_scale)
 * and to every surface that appears after it. wlroots remembers the scale of a
 * surface it has seen, but a client that binds the object later starts from
 * nothing, so this is called on each commit — notify_scale() does nothing when
 * the value has not moved. */
void notify_preferred_scale(struct wm *wm, struct wlr_surface *surface) {
	struct output *output = first_output(wm);
	if (output == NULL) {
		return;
	}
	wlr_fractional_scale_v1_notify_scale(surface, output->wlr_output->scale);
}

/* Tells the client what xdg-shell calls its tiled state: the four edges are the
 * tiling grid's, and the window is not free to choose how much of the box it
 * fills. A tiling compositor owes the client this, and foot is the client that
 * shows what it is worth: `resize-by-cells` in foot.ini rounds a window down to
 * its own cell grid and "only applies to floating windows", so a window that is
 * not told it is tiled draws a surface up to a cell short of the tile and
 * leaves the strip of wallpaper inside the border. dwl sends the same state at
 * the client's first commit; here it goes out with the configure that gives the
 * window its tile (place()), and none with the one that takes it back out of
 * the layout.
 *
 * All four edges, because every side of a tiled window is against another tile
 * or the edge of the output; a floating window sends none, so foot rounds
 * itself again when it is dragged by the edge — which is what a floating window
 * is allowed to do. Only when the edges change: the state is a property of the
 * layout, not of the box, and the layout does not change on every arrange.
 *
 * wlroots sends these four states only to a client whose xdg-shell version
 * knows them, and older ones are out of this protocol's reach. */
void client_set_tiled(struct client *client, bool tiled) {
	uint32_t edges = tiled ? (WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT
		| WLR_EDGE_RIGHT) : WLR_EDGE_NONE;
	if (client->tiled == edges) {
		return;
	}
	client->tiled = edges;
	// X11 has no tiled state: a window is told a size, and whether it fills it
	// is its own business. The field is still kept, because the rest of the WM
	// reads it to know what the layout told the window
	if (client->toplevel == NULL) {
		return;
	}
	wlr_xdg_toplevel_set_tiled(client->toplevel, edges);
}

/* The window leaves the screen: a client that closed, or one that hid itself.
 * Its nodes go with the surface, so a fade-out has to run on a copy of it — that
 * is the whole of what this does, and the copy takes care of itself. */
void handle_client_unmap(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, unmap);

	close_animation_start(client->wm, client);
}

/* The window's name, which may arrive after it is on screen: a rule that matches
 * on a title cannot be applied to a window that has not said what it is called
 * yet. `rules_apply()` applies all rules while `rules_pending` is set and only
 * the `follow` rules once the one-shot decision is settled, so the rename a
 * browser does on every page only reaches a rule that asked to follow it. */
static void handle_client_set_title(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, set_title);
	// The title that clears the wait ends it inside rules_apply(), once the
	// rules have said what it means
	rules_apply(client->wm, client);
	// A bar's entry says the window's name, on every page the browser goes to
	foreign_toplevel_update(client);
	// ...and so does the infobar's cell, for a window waiting to be let in
	if (client->urgent) {
		infobar_urgent(client->wm);
	}
	// ...and so does the title bar: it is redrawn only when the name changed,
	// because a client may say the same thing twice
	client_titlebar_update(client);
}

static void handle_client_set_app_id(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, set_app_id);
	rules_apply(client->wm, client);
	foreign_toplevel_update(client);
	client_titlebar_update(client);
}

/* Where a window that maps joins the tiling order, which is the list the layout
 * walks newest first: its head is the master column, its tail the last row of the
 * stack. `new_window` picks the place — `master` is what this WM has always done
 * (the window takes the master column), `top` is the first row of the stack and
 * `bottom` the last. The place is found among the windows of the window's own
 * workspace: the list holds all of them, and a window that maps on workspace 3 is
 * neither the master nor the last row of the one on screen. */
static void client_attach(struct wm *wm, struct client *client) {
	wl_list_remove(&client->link);

	if (wm->new_window == NEW_WINDOW_BOTTOM) {
		wl_list_insert(wm->clients.prev, &client->link);
		return;
	}
	if (wm->new_window == NEW_WINDOW_TOP) {
		// After the master column: the first `nmaster` windows of this workspace
		// that the layout sees
		int masters = wm->workspaces[client->workspace - 1].nmaster;
		struct client *other;
		struct client *last_master = NULL;
		int before = 0;
		wl_list_for_each(other, &wm->clients, link) {
			if (other->workspace != client->workspace) {
				continue;
			}
			if (before == masters) {
				break;
			}
			last_master = other;
			before++;
		}
		if (last_master != NULL) {
			wl_list_insert(&last_master->link, &client->link);
		} else {
			wl_list_insert(&wm->clients, &client->link);
		}
		return;
	}
	wl_list_insert(&wm->clients, &client->link);
}

/* A window that joins the layout from `float`, after `new_window` has already
 * decided where a window that maps goes: it goes to the end of the tiling order,
 * so the windows that were in the layout keep the slots they had — the master
 * included. Without this the list would put it back where it was before it
 * floated, and a window floated out of the master column came back to it and
 * moved everything twice. `client_is_master()` and `zoom()` read the same list,
 * so both agree once the link has moved. */
void client_join_layout(struct wm *wm, struct client *client) {
	// Already the tail: removing and inserting again is the same list
	if (client->link.next == &wm->clients) {
		return;
	}
	wl_list_remove(&client->link);
	wl_list_insert(wm->clients.prev, &client->link);
}

void handle_client_map(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, map);
	// A window that maps belongs to the workspace on screen: there is no other
	// way to get it where you can see it, and a client that unmaps and maps
	// again comes back to the one you are looking at
	client->workspace = client->wm->workspace;
	// A dialog is its parent's, not the workspace's: it floats, and it comes up
	// with the window it was opened from even when the person is looking at
	// another workspace. The rules are the windows' that have no parent — dwl
	// skips them for a client that has one, and a file that says where a browser
	// goes should not decide where its password prompt goes
	struct client *parent = client_parent(client->wm, client);
	if (parent != NULL) {
		client->floating = true;
		client->workspace = parent->workspace;
		client->rules_pending = false;
	} else {
		// Before anything is placed or laid out: a rule that floats the window or
		// puts it on another workspace changes both, and both are decided here
		rules_apply(client->wm, client);
		// A size the client cannot give up is a box the layout cannot fill, so it
		// floats even when the rules said nothing — dwl ORs the two as well
		if (client_is_dialog(client)) {
			client->floating = true;
		}
	}
	// The workspace is known and the rules have spoken, so the window joins the
	// tiling order where the file asks for it
	client_attach(client->wm, client);
	// A buffer is what gives the surface a size, and the effects are sized from it
	struct wlr_surface *mapped_surface = client_surface(client);
	wlr_log(WLR_DEBUG, "wet: client %d mapped (%dx%d)", client->id,
		mapped_surface->current.width, mapped_surface->current.height);
	// The size it asked for, before the layout configures it: a rule that only
	// arrives with the title and takes it out of the layout gives it back
	client->wanted = (struct wlr_box){
		.width = mapped_surface->current.width,
		.height = mapped_surface->current.height,
	};
	client->mapped = true;
	if (client->rules_pending
			&& client_app_id(client)[0] != '\0'
			&& client_title(client)[0] != '\0') {
		// Both halves of the name were there when the window mapped: the
		// one-shot decision is made here, after the workspace it maps on is
		// known; later renames reach the `follow` rules and the title rules
		// that have not matched yet
		client->rules_pending = false;
		client->rules_pending_until = 0;
	}
	if (client->rule_sticky && !client->sticky) {
		client_set_sticky(client->wm, client, true);
	}
	// A window whose rules ask about a title it has not given yet is not in the
	// layout: it is drawn where a float would be, and the layout takes it when
	// the rules can answer. Taking it in here and out again when the title names
	// the rule is the flick — two boxes a frame apart, with the wallpaper
	// showing between them (see rules_await_title())
	bool await_title = rules_await_title(client->wm, client);
	if (!client->floating && await_title) {
		client->rules_wait = true;
		client->rules_hidden = rules_title_moves_workspace(client->wm,
				client);
		rules_wait_start(client->wm, client);
		float_box_apply(client->wm, client);
		// No slide: the window has not been drawn yet, so it appears where it is
		// placed instead of travelling there from the corner its buffer has
		client_animation_stop(client);
		// The box it is drawn in is the box it keeps: a title that floats it
		// later leaves it there instead of placing the frame again around a
		// titlebar that has appeared in the meantime
		float_box_remember(client);
	}
	if (client->rules_pending) {
		// A client may send its title before its app_id; the rules settle once
		// both halves are here, or at this deadline when one never arrives
		rules_settle_start(client->wm, client);
	}
	// A window a bar can see, from the moment it is on screen
	foreign_toplevel_add(client);
	// The scene turns the surface's node on when it maps, and this window may not
	// belong to the workspace on screen: a rule put it on another one, or it is a
	// dialog of a window there. Left on, it is drawn over a workspace it is not
	// on, which is the one thing a workspace is supposed to prevent
	wlr_scene_node_set_enabled(&client->group->node,
		client_visible(client->wm, client));
	if (!client->placed && !client->rules_wait) {
		client->placed = true;
		// The screen the window is born on: the pointer's, which is dwl's
		// selmon — a tiled window is moved onto it, and the layout hands out
		// the tile from there
		if (!client->floating) {
			client_open_on_pointer_screen(client->wm, client);
		}
		// The placement is for a window the layout has not placed yet. One that
		// maps maximized or fullscreen has a box from its state and not from the
		// layout, and placing it would configure it to its own size — the
		// state's box is asked for again instead, because the configure sent
		// before the first buffer is one a client may have drawn past (Vivaldi
		// maps 1346x1258 into a maximize it asked for, and the tile layout
		// leaves a window a state owns alone)
		if (client->state != WINDOW_NORMAL) {
			client_apply_state(client->wm, client);
		} else if (client->rule_state != WINDOW_NORMAL) {
			client_set_state(client->wm, client, client->rule_state);
		} else if ((client->wm->wm_mode
				|| client->rule_float_pos != RULE_POS_NONE
				|| client->rule_float_width > 0)
				&& (client->floating
				|| current_workspace(client->wm)->layout == LAYOUT_FLOAT)) {
			// Only a float is given a box here: a tiled window's is the
			// layout's, and the arrange() below gives it the tile — placing
			// it first would draw it at its own size in the middle of the
			// screen on the frame before the tile arrives (Vivaldi's own
			// 1346x1258, with the wallpaper around it)
			place_client(client->wm, client);
		}
	}
	// A window takes its place in the layout, and the others make room: the
	// cascade is only where an unplaced window would land. On a float layout
	// the arrange is what gives a window the bar the layout draws, so a window
	// that maps there needs it as much as one a tile placed before the layout
	// changed
	// This handler runs inside the commit that maps the surface, so the
	// configure the arrange sends belongs before it (see place())
	client->wm->arranging_client = client->id;
	arrange(client->wm);
	client->wm->arranging_client = 0;
	client_apply_effects(client);
	// The first box is where the window appears (the layout's tile, its float
	// placement or its state): the next box a rule or a toggle gives it moves
	// on a spring or a slide, this one does not (`client_ask_box()`)
	client->has_box = true;
	// A new window fades in, if the compositor was asked to animate them —
	// unless the session is still in its first moments and `startup_inhibit`
	// says the login batch appears at once. A pinned test clock can be behind
	// the startup stamp, and that is not a session that has just started
	int open_ms = client->wm->animation_ms[ANIMATION_OPEN];
	if (open_ms > 0 && client->wm->animation_supported
			&& !client->rules_hidden) {
		const int64_t now = animation_now(client->wm);
		const bool starting = client->wm->startup_inhibit > 0
			&& now >= client->wm->startup_ms
			&& now - client->wm->startup_ms < client->wm->startup_inhibit;
		if (!starting) {
			client_start_animation(client->wm, client, false, open_ms);
		}
	}
	// A new window takes the focus, and a scenario says otherwise with `focus` —
	// unless a rule put it on another workspace, where nothing of it is on screen
	// and focusing it would be typing into a surface nobody can see
	if (client_visible(client->wm, client)) {
		wm_set_focus(client->wm, client->id);
	}

	if (client->wm->map_wait == client->id) {
		client->wm->map_wait = 0;
		control_reply_ok(client->wm->control, "wait_mapped");
		control_reply_send(client->wm->control);
	}
}

/* A configure cannot be scheduled before the client's first commit: wlroots
 * asserts on an uninitialized surface and the compositor dies of it. Some
 * clients ask for fullscreen or maximize before that commit — GTK does it with a
 * window the session saved that way, which is what made meld take the WM down —
 * and the answer they get is the initial configure, which is sent at that commit
 * anyway. */
void client_schedule_configure(struct client *client) {
	// An X11 client is configured when it is given a size, and there is no
	// pending request to answer: nothing to schedule
	if (client->toplevel == NULL) {
		return;
	}
	if (client->toplevel->base->initialized) {
		wlr_xdg_surface_schedule_configure(client->toplevel->base);
	}
}

/* The client's own fullscreen request. xdg-shell emits it with NULL data
 * (wlroots sends requests without an argument that way), so the client is the one
 * the listener lives in; the requested state is on the toplevel. The answer is a
 * configure in both directions, and the protocol wants one even when the state
 * does not change. */
static void handle_request_fullscreen(struct wl_listener *listener,
		void *data) {
	struct client *client = wl_container_of(listener, client,
		request_fullscreen);
	bool fullscreen = client->x11 != NULL ? client->x11->fullscreen
		: client->toplevel->requested.fullscreen;
	if (fullscreen == (client->state == WINDOW_FULLSCREEN)) {
		client_schedule_configure(client);
		return;
	}
	client_set_state(client->wm, client,
		fullscreen ? WINDOW_FULLSCREEN : WINDOW_NORMAL);
}

/* An X11 window asking for another geometry, which only ICCCM has: dwl answers it
 * with `configurex11()`, and a compositor that does not leaves the client waiting
 * for a ConfigureNotify — five seconds, in libXt's case (an `xterm` that took
 * that long to appear). The decision itself is in wm.c, next to the boxes it
 * chooses between. */
static void handle_request_configure(struct wl_listener *listener, void *data) {
	struct client *client =
		wl_container_of(listener, client, request_configure);
	struct wlr_xwayland_surface_configure_event *event = data;

	client_apply_configure_request(client->wm, client,
		(struct wlr_box){ .x = event->x, .y = event->y,
			.width = event->width, .height = event->height });
}

/* Whether the layout gives this window its box, which is the question the two
 * ways a client asks for a state turn on. A window that has not mapped has no
 * workspace of its own yet (`client->workspace` is 0, and the one it will map
 * on is the one on screen), a float has its own box in every layout, and a
 * workspace laid out floating is dwl's `layout == LAYOUT_FLOAT` — a window
 * there is a float even when its own flag says otherwise. */
static bool client_tiled(struct client *client) {
	int workspace = client->workspace > 0 ? client->workspace
		: client->wm->workspace;
	return !client->floating
		&& client->wm->workspaces[workspace - 1].layout != LAYOUT_FLOAT;
}

/* The client's own maximize request, on the same listener pattern: the state is
 * on the toplevel and the answer is a configure in both directions. It is
 * ignored while the window is fullscreen — fullscreen is the larger state — and
 * answered with the configure the protocol asks for anyway.
 *
 * It is ignored in a tile as well, which is the layout's whole point: a tiled
 * window's box is the tile's, and a client that could fill the screen from the
 * grid would be laying itself out. Dwm has no maximize at all, and this one is
 * for the windows the layout does not place — a float, or every window of a
 * workspace laid out floating, where the box is the client's own. Fullscreen is
 * another state and stays the client's call in every layout, because a video
 * player covering the screen from the grid is what the state is for. */
static void handle_request_maximize(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, request_maximize);
	bool maximized = client->x11 != NULL
		? client->x11->maximized_horz || client->x11->maximized_vert
		: client->toplevel->requested.maximized;

	if (client_tiled(client)) {
			// Answered anyway: the protocol wants a configure for every request,
		// and the answer is the tile the layout gives the window
		client_schedule_configure(client);
		return;
	}
	if (client->state == WINDOW_FULLSCREEN
			|| maximized == (client->state == WINDOW_MAXIMIZED)) {
		client_schedule_configure(client);
		return;
	}
	client_set_state(client->wm, client,
		maximized ? WINDOW_MAXIMIZED : WINDOW_NORMAL);
}

/* A window that leaves the screen will not ack the configure the layout sent
 * it: a client that gets no frame callback stops drawing, so the commit
 * `handle_client_commit()` waits for never comes and the count never reaches
 * zero — and `layout`, `key` and `workspace` all answer when it does. The
 * pending ack goes with the window: it is arranged again when it comes back,
 * in the box it has then, and a configure for a box nobody is looking at
 * answers nobody.
 *
 * Every place a living window leaves the scene calls this: the workspace it
 * left, the one it was sent to, the bar's cell (minimize) and the slide that
 * ends off screen. */
void client_arrange_abandon(struct client *client) {
	struct wm *wm = client->wm;
	if (!client->arrange_pending) {
		return;
	}
	client->arrange_pending = false;
	if (--wm->arrange_pending == 0 && wm->arrange_reply_pending) {
		wm->arrange_reply_pending = false;
		control_reply_ok(wm->control, wm->arrange_reply);
		control_reply_send(wm->control);
	}
}

/* Every commit of the client's surface, counted, so that `wait_committed` can
 * answer at the next one. The scene's own listener was registered first, so the
 * damage of the commit has already been applied when this runs. */
void handle_client_commit(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, commit);
	struct wm *wm = client->wm;

	TRACY_ZONE_BEGIN(commit_ctx, "wet_client_commit");
	client->commit_count++;

	if (client->arrange_pending && client->commit_count > client->arrange_ack) {
		// Its ack of the configure: the window is the size the layout asked for
		client->arrange_pending = false;
		if (--wm->arrange_pending == 0 && wm->arrange_reply_pending) {
			wm->arrange_reply_pending = false;
			control_reply_ok(wm->control, wm->arrange_reply);
			control_reply_send(wm->control);
		}
	}

	// The blur region of a surface with an effect object is the scene's business
	// (F3): it follows the commit by itself, node and size. What is left for this
	// compositor is the object appearing or going away, because that decides
	// whether it keeps a whole-surface blur of its own — and only when it really
	// changed, since the decorations are destroyed and rebuilt on every call and
	// a client commits on every frame it draws
	if (client->mapped) {
		struct wlr_surface *surface = client_surface(client);
		bool has_effect = wlr_ext_background_effect_v1_get_surface_state(
			surface) != NULL;
		// A client that resizes (a terminal draws its own title bar, and a
		// tiled one is configured) needs its decorations cut again for the new
		// box: the border sized for the first one is a frame around a window that
		// outgrew it. The box follows the window geometry, so a client that moves
		// its own title bar counts as a change too
		struct wlr_box box = client_frame_box(client);
		bool resized = !wlr_box_equal(&client->effect_box, &box);
		if (has_effect != client->has_effect_object || resized) {
			client->has_effect_object = has_effect;
			client_apply_effects(client);
		}
		// The corners follow what the buffers are, and a commit can change that
		// without changing the box: the first buffer arrives, a subsurface
		// appears, the client moves its window inside its surface
		client_apply_corner_radii(client);
		// The scene surface writes its own opacity on every commit (1.0 for a
		// surface that did not ask for less); the window's strength has to be
		// written again or a rule's opacity would vanish on the next frame
		client_opacity_apply(client);
	}
	// A carded window that draws again has a new picture, so the card follows
	// it: an overview shows what the window draws, not the frame it had when
	// the card was made. Only the window's own commits — a card does not commit
	if (wm->card_client == client->id && client->mapped) {
		card_build(wm, client);
	}

	if (wm->commit_wait == client->id &&
			client->commit_count > wm->commit_wait_count) {
		wm->commit_wait = 0;
		control_reply_ok(wm->control,
			wm->commit_wait_reply[0] != '\0'
				? wm->commit_wait_reply : "wait_committed");
		control_reply_send(wm->control);
	}
	TRACY_ZONE_END(commit_ctx);
}

/* A client does not map until it has been configured. The toplevel exists before
 * the client's initial commit, and wlr_xdg_surface_schedule_configure() asserts
 * on an uninitialized surface — so the configure is sent on that commit, which
 * is the first moment it is legal.
 *
 * Without it every client waits forever, nothing maps, and the effects have
 * nothing to attach to: a capture would only ever see an empty scene. */
/* The client a toplevel or a surface belongs to. Both decoration protocols carry
 * a surface, and the two are the same window. */
struct client *client_for_toplevel(struct wm *wm,
		struct wlr_xdg_toplevel *toplevel) {
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (client->toplevel == toplevel) {
			return client;
		}
	}
	return NULL;
}

/* The client asked for a decoration; this compositor answers with the server
 * side, so the window gives up its title bar and the border around the box is the
 * only frame. What the client paints then is the window itself, which is what
 * makes a border at the box edge visible instead of buried under the client's own
 * frame (docs/wet-wm.md).
 *
 * The answer cannot be given when the decoration is created. foot and alacritty
 * ask before their first commit, the surface is not initialized then, and
 * wlr_xdg_surface_schedule_configure() asserts on that — the compositor dies of
 * it. dwl guards the same call the same way (`c->surface.xdg->initialized`). The
 * reply goes out at the first commit instead, and again whenever the client asks
 * a second time. */
void client_apply_decoration_mode(struct client *client) {
	// X11 windows have no decoration protocol: what the WM draws is all there
	// is, and the client's own frame is its own business (ICCCM's _MOTIF_WM_HINTS
	// would be the place to ask, and nothing here does)
	if (client->decoration == NULL || client->toplevel == NULL
			|| !client->toplevel->base->initialized) {
		return;
	}
	client->decoration_mode = wlr_xdg_toplevel_decoration_v1_set_mode(
		client->decoration, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	wlr_log(WLR_DEBUG, "wet: client %d: decorations server side", client->id);
}

/* data is NULL here: wlroots emits request_mode with no argument, so the
 * decoration and the window come from the listener the client owns */
void handle_decoration_request_mode(struct wl_listener *listener,
		void *data) {
	struct client *client = wl_container_of(listener, client,
		decoration_request_mode);
	client_apply_decoration_mode(client);
}

void handle_decoration_destroy(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, decoration_destroy);
	// wlroots asserts both signal lists are empty right after this event, so a
	// listener that stays is a crash, decoration or client destroyed first
	if (client->decoration_listeners_added) {
		wl_list_remove(&client->decoration_request_mode.link);
		wl_list_remove(&client->decoration_destroy.link);
		client->decoration_listeners_added = false;
	}
	client->decoration = NULL;
	client->decoration_mode = WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_NONE;
}

void handle_new_decoration(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, new_decoration);
	struct wlr_xdg_toplevel_decoration_v1 *decoration = data;

	struct client *client = client_for_toplevel(wm, decoration->toplevel);
	if (client == NULL) {
		wlr_log(WLR_ERROR, "wet: a decoration for an unknown toplevel");
		return;
	}
	client->decoration = decoration;
	client->decoration_request_mode.notify = handle_decoration_request_mode;
	wl_signal_add(&decoration->events.request_mode,
		&client->decoration_request_mode);
	client->decoration_destroy.notify = handle_decoration_destroy;
	wl_signal_add(&decoration->events.destroy, &client->decoration_destroy);
	client->decoration_listeners_added = true;

	client_apply_decoration_mode(client);
}

void handle_client_initial_commit(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, initial_commit);

	if (!client->toplevel->base->initialized) {
		return;
	}
	wl_list_remove(&client->initial_commit.link);
	client->initial_commit_added = false;

	// The surface exists now, so the decoration can be answered (a configure
	// before this point is not allowed)
	client_apply_decoration_mode(client);

	// 0x0 is "size yourself": this WM does not arrange anything
	wlr_xdg_toplevel_set_size(client->toplevel, 0, 0);
	wlr_xdg_surface_schedule_configure(client->toplevel->base);
}

/* The client is gone: its listeners, its place in the lists, its nodes. One body
 * for the three ways that happens — an xdg toplevel destroyed, an X11 window
 * destroyed, and an X11 surface dissociated before either — because everything
 * after the listeners is the same window leaving. */
static void client_destroy(struct client *client) {
	// The model a drag left on this window is the window's: it goes with it,
	// before the nodes it damages are destroyed
	warp_forget(client->wm, client);
	// A window that was asking for the screen is going away: the bar's cell goes
	// with it, from the state and not from a press
	client_set_urgent(client->wm, client, false);
	// A window that was away is not the bar's any more: the cell it had goes
	// with it, and so does the title a hover put up for that cell
	bool was_minimized = client->minimized;
	client->minimized = false;
	if (client->taskbar_icon != NULL) {
		wlr_buffer_drop(client->taskbar_icon);
		client->taskbar_icon = NULL;
	}
	if (client->titlebar_icon != NULL) {
		wlr_buffer_drop(client->titlebar_icon);
		client->titlebar_icon = NULL;
	}
	if (client->taskbar_thumb != NULL) {
		wlr_buffer_drop(client->taskbar_thumb);
		client->taskbar_thumb = NULL;
	}
	// Before the window is gone from the list, so a bar sees `closed` and not a
	// handle it can still press
	foreign_toplevel_remove(client);
	if (client->initial_commit_added) {
		wl_list_remove(&client->initial_commit.link);
	}
	if (client->decoration_listeners_added) {
		wl_list_remove(&client->decoration_request_mode.link);
		wl_list_remove(&client->decoration_destroy.link);
		client->decoration_listeners_added = false;
	}
	// Every listener that was added has to go, or wlroots asserts on the way
	// out: a popup belongs to xdg-shell alone, the rest are on both surfaces
	if (client->toplevel != NULL) {
		wl_list_remove(&client->new_popup.link);
	}
	wl_list_remove(&client->map.link);
	wl_list_remove(&client->unmap.link);
	wl_list_remove(&client->commit.link);
	wl_list_remove(&client->destroy.link);
	wl_list_remove(&client->request_fullscreen.link);
	wl_list_remove(&client->request_maximize.link);
	if (client->x11 != NULL) {
		wl_list_remove(&client->request_configure.link);
	}
	// The toplevel is destroyed with its listeners still on it otherwise, and
	// wlroots asserts on exactly that: a listener whose signal went away is a
	// use-after-free waiting for the next title
	wl_list_remove(&client->set_title.link);
	wl_list_remove(&client->set_app_id.link);
	if (client->x11 != NULL) {
		// Removed even when this is the dissociate listener itself: the event is
		// over, and the window's surface is about to go
		wl_list_remove(&client->dissociate.link);
	}

	// Who takes over: the window that had the focus before this one is the head
	// of the focus order once the dead one is out of it, and it is what moves
	// into the master column when the master is the window that went away
	struct wm *wm = client->wm;
	struct client *successor = NULL;
	struct client *other;
	wl_list_for_each(other, &wm->focus_order, focus_link) {
		if (other != client && client_visible(wm, other)) {
			successor = other;
			break;
		}
	}
	// The master column, not the head of the list: a floating window joins at the
	// head under `new_window = master` and is never the master, so promoting
	// someone when it closes moves a tiled window that never lost its place
	bool was_master = client_is_master(wm, client);

	wl_list_remove(&client->focus_link);
	wl_list_remove(&client->link);
	// The one tiled place a `tiled_first` rule gave it comes free: the next
	// window of that app takes the layout, as the first one did
	for (int i = 0; i < wm->rules_count; i++) {
		if (wm->rule_first[i] == client->id) {
			wm->rule_first[i] = 0;
		}
	}
	if (was_master && successor != NULL) {
		wl_list_remove(&successor->link);
		wl_list_insert(&wm->clients, &successor->link);
	}
	// Nothing will ack that configure now; the command cannot wait for it
	client_arrange_abandon(client);
	if (!client->wm->shutting_down
			&& current_workspace(client->wm)->layout != LAYOUT_FLOAT) {
		// The space it had is the space the others share now
		arrange(client->wm);
	}
	if (was_minimized) {
		// Only now that it is out of the list: the cells are rebuilt from the
		// list, and a cell left behind is a press that names no window
		infobar_taskbar(client->wm);
	}
	if (client->wm->map_wait == client->id) {
		// The window it was waiting for is gone; the command can only be told
		client->wm->map_wait = 0;
	}
	if (client->wm->commit_wait == client->id) {
		client->wm->commit_wait = 0;
	}
	if (wm->focused == client->id) {
		// The focus goes to the window that had it before this one — the same
		// window that just moved into the master column — and to nobody when
		// there is nothing left
		wm_set_focus(wm, successor != NULL ? successor->id : 0);
	}
	if (client->wm->card_client == client->id) {
		// A card of a window that is gone has nothing left to stand for
		card_clear(client->wm);
	}
	// The group is the window and its effects. Its scene tree goes with the xdg
	// surface, which wlroots destroys on its own, but the border, the shadow and
	// the blur are nodes this compositor made: a client that dies — a crash, not
	// a tidy unmap — left its frame drawn over whatever was behind it
	if (client->group != NULL) {
		wlr_scene_node_destroy(&client->group->node);
		client->group = NULL;
	}
	// Out of the list, so out of `state` — including in the float layout, where
	// nothing above arranges and the line would stay for a window that is gone
	runtime_changed(wm);
	runtime_session_changed(wm);
	free(client);
}

void handle_client_destroy(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, destroy);

	client_destroy(client);
}

/* The X11 window's surface went away before its window did: an unmap, or the end
 * of the session. The client goes with it — there is nothing left to draw, and
 * every listener on that surface has to be off it before wlroots frees it, which
 * is the assertion that took the compositor down the first time this ran. */
static void handle_client_dissociate(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, dissociate);

	client_destroy(client);
}

/* The topmost window under a point in layout coordinates, and the surface inside
 * it: a popup or a subsurface belongs to its window and gets the pointer events.
 * The scene decides the order — the focused window was raised — so the node under
 * the cursor names the group the window lives in, and the group names the client.
 * The surface comes back NULL over a decoration (a border or a shadow), which is
 * still a window to click on. */
struct client *client_at(struct wm *wm, double lx, double ly,
		struct wlr_surface **surface, double *sx, double *sy) {
	struct wlr_scene_node *node = wlr_scene_node_at(&wm->scene->tree.node,
		lx, ly, NULL, NULL);
	if (node == NULL) {
		return NULL;
	}
	while (node->parent != NULL && node->parent != &wm->scene->tree) {
		node = &node->parent->node;
	}

	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (&client->group->node != node) {
			continue;
		}
		int gx, gy;
		if (!wlr_scene_node_coords(&client->group->node, &gx, &gy)) {
			return NULL;
		}
		// The group starts at the window's box, and the surface inside it may
		// start somewhere else: the scene puts a client's surface tree at
		// (-geometry.x, -geometry.y) so that the box is the window's frame. The
		// point has to come back to the surface's own coordinates, or a client
		// that draws its title bar above its buffer gets every pointer event a
		// title bar too low — and a click at the bottom lands outside it
		struct wlr_box box = client_box(client);
		if (client->x11 != NULL) {
			// One surface and no subsurfaces of its own: the scene puts it at
			// the group's origin, and the same surface takes the event
			*surface = client->x11->surface;
			*sx = lx - gx + box.x;
			*sy = ly - gy + box.y;
			return client;
		}
		*surface = wlr_xdg_surface_surface_at(client->toplevel->base,
			lx - gx + box.x, ly - gy + box.y, sx, sy);
		return client;
	}
	return NULL;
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
	// No button under the pointer yet: 0 would be the close button lit
	client->titlebar_hover = -1;
	// The file's `titlebar`, until a rule says otherwise for this window
	client->titlebar_rule = -1;
	// The file's opacity/blur/shadow, until a rule says otherwise: -1 inherits
	client->rule_opacity = -1;
	client->rule_blur = -1;
	client->rule_shadow = -1;
	client->rule_invert = -1;
	// Opaque, or quiet at once when the session is already in the theater mode
	client->opacity = client_opacity_target(client);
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
	// Before the scene builds its own nodes for the surface: on an unmap the
	// scene disables them, and the close animation copies the window as it was
	// a moment earlier. Listeners run in the order they were added, so this one
	// has to come first.
	client->unmap.notify = handle_client_unmap;
	wl_signal_add(&toplevel->base->surface->events.unmap, &client->unmap);

	client->scene_tree = wlr_scene_xdg_surface_create(client->group,
		toplevel->base);
	if (client->scene_tree == NULL) {
		wl_list_remove(&client->unmap.link);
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
	client->request_fullscreen.notify = handle_request_fullscreen;
	wl_signal_add(&toplevel->events.request_fullscreen,
		&client->request_fullscreen);
	client->request_maximize.notify = handle_request_maximize;
	wl_signal_add(&toplevel->events.request_maximize,
		&client->request_maximize);
	client->set_title.notify = handle_client_set_title;
	wl_signal_add(&toplevel->events.set_title, &client->set_title);
	client->set_app_id.notify = handle_client_set_app_id;
	wl_signal_add(&toplevel->events.set_app_id, &client->set_app_id);
	// The rules get one more chance, when the name they match on arrives
	client->rules_pending = true;
	client->initial_commit.notify = handle_client_initial_commit;
	wl_signal_add(&toplevel->base->surface->events.commit,
		&client->initial_commit);
	client->initial_commit_added = true;
	wl_list_insert(&wm->clients, &client->link);
	wl_list_insert(&wm->focus_order, &client->focus_link);

	// Before the client's first commit, so its first buffer is already the size
	// the preferred scale asks for
	notify_preferred_scale(wm, toplevel->base->surface);

	wlr_log(WLR_DEBUG, "wet: client %d", client->id);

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

/* X11: the same window, from the other shell.
 *
 * Xwayland publishes an X window twice. `new_surface` comes when it learns of the
 * window, and there is no wlr_surface yet; `associate` comes when the surface the
 * window draws with exists, and it is the first moment there is something to put
 * in the scene. So the client is made at the associate, and a window that goes
 * away in between takes its watcher with it — the surface it never got is the
 * reason not to make one at new_surface and fill it in later: everything this WM
 * does with a window (its box, its frame, its place) reads the surface.
 *
 * An override-redirect window is not a client. A menu, a tooltip, a drag icon is
 * what X11 calls a popup: placed by the program that opened it, and steered by
 * nobody — a WM that tiled one would move a menu away from the window it belongs
 * to. It is drawn where the program put it, above the windows, and the layout,
 * the rules and the focus never see it.
 */
struct x11_pending {
	struct wm *wm;
	struct wlr_xwayland_surface *surface;
	struct wl_listener associate;
	struct wl_listener destroy;
	// An X11 window asks for its geometry before it maps, which is before it is
	// a client (the associate signal is the map request): the request is
	// answered here, and the client's own handler takes over once it has a box
	// of the layout's to grant
	struct wl_listener request_configure;
};

struct x11_unmanaged {
	struct wm *wm;
	struct wlr_xwayland_surface *surface;
	struct wlr_scene_tree *tree;
	struct wl_list link; // wm->unmanaged
	struct wl_listener set_geometry;
	struct wl_listener destroy;
};

static void x11_client_create(struct wm *wm, struct wlr_xwayland_surface *xs);
static void handle_xwayland_associate(struct wl_listener *listener, void *data);
static void handle_xwayland_pending_destroy(struct wl_listener *listener,
		void *data);

static void handle_unmanaged_set_geometry(struct wl_listener *listener,
		void *data) {
	struct x11_unmanaged *unmanaged = wl_container_of(listener, unmanaged,
		set_geometry);

	wlr_scene_node_set_position(&unmanaged->tree->node,
		unmanaged->surface->x, unmanaged->surface->y);
}

static void handle_unmanaged_destroy(struct wl_listener *listener,
		void *data) {
	struct x11_unmanaged *unmanaged = wl_container_of(listener, unmanaged,
		destroy);

	wl_list_remove(&unmanaged->set_geometry.link);
	wl_list_remove(&unmanaged->destroy.link);
	wl_list_remove(&unmanaged->link);
	// The tree goes with the surface; the record is ours
	free(unmanaged);
}

static void x11_unmanaged_create(struct wm *wm, struct wlr_xwayland_surface *xs) {
	if (xs->surface == NULL) {
		return;
	}
	struct x11_unmanaged *unmanaged = calloc(1, sizeof(*unmanaged));
	if (unmanaged == NULL) {
		return;
	}
	unmanaged->wm = wm;
	unmanaged->surface = xs;
	// A tree of its own at the root of the scene: a later tree is drawn above
	// an earlier one, and this one is made when the menu appears, so it lands
	// over the windows it belongs to
	unmanaged->tree = wlr_scene_tree_create(&wm->scene->tree);
	if (unmanaged->tree == NULL
			|| wlr_scene_surface_create(unmanaged->tree, xs->surface) == NULL) {
		free(unmanaged);
		return;
	}
	wlr_scene_node_set_position(&unmanaged->tree->node, xs->x, xs->y);
	wl_list_insert(&wm->unmanaged, &unmanaged->link);
	unmanaged->set_geometry.notify = handle_unmanaged_set_geometry;
	wl_signal_add(&xs->events.set_geometry, &unmanaged->set_geometry);
	unmanaged->destroy.notify = handle_unmanaged_destroy;
	wl_signal_add(&xs->events.destroy, &unmanaged->destroy);
}

/* The pointer over a menu: the one place an unmanaged X11 window takes input.
 * The scene answers which node is under the point in the window's own tree, and
 * the rest is the xwm's question — a window that punches holes in itself with an
 * input shape makes the point over a hole a point on nothing. */
struct wlr_surface *x11_unmanaged_surface_at(struct wm *wm, double lx,
		double ly, double *sx, double *sy) {
	struct x11_unmanaged *unmanaged;

	wl_list_for_each(unmanaged, &wm->unmanaged, link) {
		if (unmanaged->surface->surface == NULL) {
			continue;
		}
		double nx = 0, ny = 0;
		if (wlr_scene_node_at(&unmanaged->tree->node, lx, ly, &nx, &ny)
				== NULL) {
			continue;
		}
		if (!wlr_xwayland_surface_point_accepts_input(unmanaged->surface,
				nx, ny)) {
			continue;
		}
		*sx = nx;
		*sy = ny;
		return unmanaged->surface->surface;
	}
	return NULL;
}

/* A window that is not on screen yet has no tile to be given, so the geometry it
 * asks for is the one it gets — the same answer dwl gives a surface that is not
 * mapped. It is not a courtesy: a client that gets no ConfigureNotify waits for
 * one (five seconds, in libXt), and that is what a bare `xterm` spent before its
 * window appeared. */
static void handle_pending_request_configure(struct wl_listener *listener,
		void *data) {
	struct x11_pending *pending = wl_container_of(listener, pending,
		request_configure);
	struct wlr_xwayland_surface_configure_event *event = data;

	wlr_xwayland_surface_configure(pending->surface, event->x, event->y,
		event->width, event->height);
}

static void handle_xwayland_associate(struct wl_listener *listener,
		void *data) {
	struct x11_pending *pending = wl_container_of(listener, pending,
		associate);
	struct wm *wm = pending->wm;
	struct wlr_xwayland_surface *xs = pending->surface;

	wl_list_remove(&pending->associate.link);
	wl_list_remove(&pending->destroy.link);
	wl_list_remove(&pending->request_configure.link);
	bool override_redirect = xs->override_redirect;
	free(pending);
	if (override_redirect) {
		x11_unmanaged_create(wm, xs);
		return;
	}
	x11_client_create(wm, xs);
}

static void handle_xwayland_pending_destroy(struct wl_listener *listener,
		void *data) {
	struct x11_pending *pending = wl_container_of(listener, pending, destroy);

	wl_list_remove(&pending->associate.link);
	wl_list_remove(&pending->destroy.link);
	wl_list_remove(&pending->request_configure.link);
	free(pending);
}

void handle_xwayland_new_surface(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, xwayland_new_surface);
	struct wlr_xwayland_surface *xs = data;

	if (xs->surface != NULL) {
		// A surface that is already there: nothing to wait for
		if (xs->override_redirect) {
			x11_unmanaged_create(wm, xs);
		} else {
			x11_client_create(wm, xs);
		}
		return;
	}

	struct x11_pending *pending = calloc(1, sizeof(*pending));
	if (pending == NULL) {
		return;
	}
	pending->wm = wm;
	pending->surface = xs;
	pending->associate.notify = handle_xwayland_associate;
	wl_signal_add(&xs->events.associate, &pending->associate);
	pending->destroy.notify = handle_xwayland_pending_destroy;
	wl_signal_add(&xs->events.destroy, &pending->destroy);
	pending->request_configure.notify = handle_pending_request_configure;
	wl_signal_add(&xs->events.request_configure, &pending->request_configure);
}

void handle_xwayland_ready(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, xwayland_ready);
	const char *name = wm->xwayland->display_name;

	if (name == NULL) {
		return;
	}
	// Everything this compositor starts — a binding, an `exec` line, a channel's
	// spawn_client — inherits this process's environment. It is set when Xwayland
	// is created (main.c) and again here, for a server that was restarted on a
	// display name of its own
	if (setenv("DISPLAY", name, 1) != 0) {
		wlr_log(WLR_ERROR, "wet: cannot set DISPLAY for Xwayland");
		return;
	}
	wlr_log(WLR_INFO, "wet: Xwayland on %s", name);
}

void handle_xwayland_destroy(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, xwayland_destroy);

	// wlroots asserts on the way out that nothing listens any more, and this
	// handler is one of the three listeners
	wl_list_remove(&wm->xwayland_ready.link);
	wl_list_remove(&wm->xwayland_new_surface.link);
	wl_list_remove(&wm->xwayland_destroy.link);
	wm->xwayland = NULL;
}

/* The window itself, once it has a surface. Everything below is what a Wayland
 * toplevel gets in handle_new_toplevel(), listener for listener: the same map,
 * commit, unmap and destroy, and the title and class where xdg-shell has the
 * title and app_id. The differences are the ones the protocol makes — no initial
 * commit to answer, because an X11 window is configured and not negotiated (its
 * first size is the one in the arrange that follows the map), and no popups,
 * because X11 has none: a menu is an override-redirect window, drawn above the
 * windows and unmanaged. */
static void x11_client_create(struct wm *wm, struct wlr_xwayland_surface *xs) {
	struct wlr_surface *surface = xs->surface;
	if (surface == NULL) {
		return;
	}

	struct client *client = calloc(1, sizeof(*client));
	if (client == NULL) {
		return;
	}
	client->wm = wm;
	client->id = ++wm->next_client_id;
	client->x11 = xs;
	client->titlebar_hover = -1;
	client->titlebar_rule = -1;
	client->rule_opacity = -1;
	client->rule_blur = -1;
	client->rule_shadow = -1;
	client->rule_invert = -1;
	client->opacity = client_opacity_target(client);
	// The window's own process, from _NET_WM_PID: the Wayland client behind an
	// X11 surface is Xwayland, so the surface's credentials name one process for
	// every X11 window there is and a spawn_client would answer with the wrong
	// window
	client->pid = xs->pid;

	client->group = wlr_scene_tree_create(&wm->scene->tree);
	if (client->group == NULL) {
		free(client);
		return;
	}
	// Before the scene's own nodes, as for a Wayland window
	client->unmap.notify = handle_client_unmap;
	wl_signal_add(&surface->events.unmap, &client->unmap);
	// A tree of its own for the surface, under the group: the rest of the WM
	// walks `scene_tree` for the window's buffers (the card, the corner radii)
	client->scene_tree = wlr_scene_tree_create(client->group);
	if (client->scene_tree == NULL
			|| wlr_scene_surface_create(client->scene_tree, surface) == NULL) {
		wl_list_remove(&client->unmap.link);
		wlr_scene_node_destroy(&client->group->node);
		free(client);
		return;
	}

	client->map.notify = handle_client_map;
	wl_signal_add(&surface->events.map, &client->map);
	client->commit.notify = handle_client_commit;
	wl_signal_add(&surface->events.commit, &client->commit);
	client->destroy.notify = handle_client_destroy;
	wl_signal_add(&xs->events.destroy, &client->destroy);
	client->dissociate.notify = handle_client_dissociate;
	wl_signal_add(&xs->events.dissociate, &client->dissociate);
	client->request_fullscreen.notify = handle_request_fullscreen;
	wl_signal_add(&xs->events.request_fullscreen, &client->request_fullscreen);
	client->request_maximize.notify = handle_request_maximize;
	wl_signal_add(&xs->events.request_maximize, &client->request_maximize);
	client->request_configure.notify = handle_request_configure;
	wl_signal_add(&xs->events.request_configure, &client->request_configure);
	client->set_title.notify = handle_client_set_title;
	wl_signal_add(&xs->events.set_title, &client->set_title);
	client->set_app_id.notify = handle_client_set_app_id;
	wl_signal_add(&xs->events.set_class, &client->set_app_id);
	// The rules get their chance at the title and the class, as for a Wayland
	// window: `app_id XTerm` catches an xterm, `title` its window name
	client->rules_pending = true;
	wl_list_insert(&wm->clients, &client->link);
	wl_list_insert(&wm->focus_order, &client->focus_link);

	notify_preferred_scale(wm, surface);

	wlr_log(WLR_DEBUG, "wet: client %d (X11 %s)", client->id,
		client_app_id(client));

	if (!wm->spawn_pending) {
		return;
	}
	if (client->pid <= 0 || getpgid(client->pid) != wm->spawn_pgid) {
		return;
	}
	wm->spawn_pending = false;
	control_reply(wm->control, "OK spawn_client %d\n", client->id);
	control_reply_send(wm->control);
}
