/*
 * `ext-session-lock-v1`: the session lock, and what the compositor keeps while
 * it is up.
 *
 * A lock is one client's object with one surface per output. The surfaces are
 * the scene's topmost tree, and while the lock is up they are the only thing the
 * keyboard and the pointer hear: the bindings of the file, the drags, the bar,
 * the focus and the workspace switches all stop at the `wm->lock` they test
 * first, and `seat_focus_surface()` is pointed at the lock's own surface. That is
 * the whole of the promise the protocol makes, and it is why the gate is one
 * field and not a second copy of every path.
 *
 * The session is not hidden. A lock surface is drawn over the windows and not
 * instead of them, so a locker that paints a translucent screen shows the
 * session under it — with the blur and the effects already there, because they
 * are the scene's and the lock is one more tree in it. A locker that wants the
 * session blurred behind it asks for `ext-background-effect-v1`, which is a
 * client's request and not a lock's privilege. What keeps the session from being
 * *seen* before the locker has drawn anything, or after it is gone, is the black
 * rect `lock->backdrop`: it is on until the first lock surface commits, and again
 * when a locker dies.
 *
 * A locker that dies is the one case where the session does not come back. The
 * protocol says the compositor must stay locked, and there is nothing left to
 * draw but black: the black rect goes on, the input stays blocked, and the log
 * says so. Unlocking is then the person's — a VT switch, or a restart — and not a
 * `kill` of the locker.
 */
#include "wm.h"

// The one lock surface the keyboard is on: the first one whose output draws
// stays the answer while the lock is up (a second screen's surface only takes
// the pointer, which is placed by position and not by focus)
static void lock_focus(struct wm *wm);

/* One output's surface of the lock, with the tree it is drawn in and the point
 * the output's box has in the layout */
struct lock_surface {
	struct session_lock *lock;
	struct wlr_session_lock_surface_v1 *lock_surface;
	struct output *output;
	struct wlr_scene_tree *tree;
	// The first commit is the locker saying it has drawn something: until then
	// the black rect is what the screen shows
	struct wl_listener commit;
	struct wl_listener destroy;
	struct wl_list link; // session_lock.surfaces
};

struct session_lock {
	struct wm *wm;
	// NULL once the client is gone: the lock stays up, the surfaces are not
	struct wlr_session_lock_v1 *lock;
	struct wlr_scene_tree *tree;
	// Below the surfaces, and what a lock with nothing to draw shows
	struct wlr_scene_rect *backdrop;
	struct wl_list surfaces; // struct lock_surface.link
	struct wl_listener new_surface;
	struct wl_listener unlock;
	struct wl_listener destroy;
};

/* The output of ours that a lock surface is for: wlroots gives the surface its
 * `wlr_output`, and the box and the place are ours */
static struct output *output_of(struct wm *wm, struct wlr_output *wlr_output) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->wlr_output == wlr_output) {
			return output;
		}
	}
	return NULL;
}

/* Everything the session draws, as one box: the black a lock falls back to has to
 * cover every screen, and the layout's own box is the union of them */
static struct wlr_box layout_box(struct wm *wm) {
	struct wlr_box box = {0};
	bool first = true;
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->off || output->wlr_output->width == 0) {
			continue;
		}
		struct wlr_box one = output->box;
		if (first) {
			box = one;
			first = false;
			continue;
		}
		int x2 = box.x + box.width > one.x + one.width
			? box.x + box.width : one.x + one.width;
		int y2 = box.y + box.height > one.y + one.height
			? box.y + box.height : one.y + one.height;
		int x1 = box.x < one.x ? box.x : one.x;
		int y1 = box.y < one.y ? box.y : one.y;
		box = (struct wlr_box){ .x = x1, .y = y1,
			.width = x2 - x1, .height = y2 - y1 };
	}
	return box;
}

static void backdrop_place(struct wm *wm) {
	struct session_lock *lock = wm->lock;

	if (lock == NULL || lock->backdrop == NULL) {
		return;
	}
	struct wlr_box box = layout_box(wm);
	if (box.width == 0 || box.height == 0) {
		return;
	}
	wlr_scene_node_set_position(&lock->backdrop->node, box.x, box.y);
	wlr_scene_rect_set_size(lock->backdrop, box.width, box.height);
}

static void backdrop_set(struct wm *wm, bool on) {
	struct session_lock *lock = wm->lock;

	if (lock == NULL || lock->backdrop == NULL) {
		return;
	}
	if (lock->backdrop->node.enabled == on) {
		return;
	}
	wlr_scene_node_set_enabled(&lock->backdrop->node, on);
	if (on) {
		backdrop_place(wm);
		wlr_log(WLR_DEBUG, "wet: the lock is the screen until its client "
			"draws something");
	} else {
		wlr_log(WLR_DEBUG, "wet: the lock client's surface is up");
	}
}

struct wlr_scene_tree *lock_tree(struct wm *wm) {
	return wm->lock != NULL ? wm->lock->tree : NULL;
}

void lock_raise(struct wm *wm) {
	struct session_lock *lock = wm->lock;

	if (lock == NULL || lock->tree == NULL) {
		return;
	}
	// A node already on top is not touched: the call is free on the frames where
	// nothing moved, which is what lets the frame handler make it
	wlr_scene_node_raise_to_top(&lock->tree->node);
}

static void handle_lock_surface_commit(struct wl_listener *listener, void *data) {
	struct lock_surface *surface = wl_container_of(listener, surface, commit);

	if (!surface->lock_surface->surface->mapped) {
		return;
	}
	struct session_lock *lock = surface->lock;
	struct wm *wm = lock->wm;
	wl_list_remove(&surface->commit.link);
	wl_list_init(&surface->commit.link);
	// The black goes with the first frame the locker drew: from here the session
	// under the lock is the locker's business, translucent or not
	backdrop_set(wm, false);
}

static void handle_lock_surface_destroy(struct wl_listener *listener,
		void *data) {
	struct lock_surface *surface = wl_container_of(listener, surface, destroy);

	wl_list_remove(&surface->commit.link);
	wl_list_remove(&surface->destroy.link);
	wl_list_remove(&surface->link);
	surface->lock_surface->data = NULL;
	// The tree is the scene's: a subsurface tree destroys itself when the
	// surface it was made for goes, and the lock's own tree takes the rest with
	// it when the lock ends. Destroying it here as well would be the second
	// destroy of one node on the path where both happen
	free(surface);
}

static void handle_new_lock_surface(struct wl_listener *listener, void *data) {
	struct session_lock *lock = wl_container_of(listener, lock, new_surface);
	struct wm *wm = lock->wm;
	struct wlr_session_lock_surface_v1 *lock_surface = data;

	struct lock_surface *surface = calloc(1, sizeof(*surface));
	if (surface == NULL) {
		return;
	}
	surface->lock = lock;
	surface->lock_surface = lock_surface;
	surface->output = output_of(wm, lock_surface->output);
	surface->tree = wlr_scene_subsurface_tree_create(lock->tree,
		lock_surface->surface);
	if (surface->tree == NULL) {
		free(surface);
		return;
	}
	lock_surface->data = surface;
	wl_list_insert(&lock->surfaces, &surface->link);
	surface->commit.notify = handle_lock_surface_commit;
	wl_signal_add(&lock_surface->surface->events.commit, &surface->commit);
	surface->destroy.notify = handle_lock_surface_destroy;
	wl_signal_add(&lock_surface->events.destroy, &surface->destroy);

	// The size is the output's, and the configure is what tells the client to
	// paint it; a surface that comes before the output's place is configured
	// again by `lock_output_resized()`
	if (surface->output != NULL) {
		struct wlr_box box = surface->output->box;
		wlr_scene_node_set_position(&surface->tree->node, box.x, box.y);
		if (box.width > 0 && box.height > 0) {
			wlr_session_lock_surface_v1_configure(lock_surface,
				box.width, box.height);
		}
	}
	lock_raise(wm);
	lock_focus(wm);
}

static void lock_focus(struct wm *wm) {
	struct session_lock *lock = wm->lock;
	struct lock_surface *surface;

	if (lock == NULL) {
		return;
	}
	// A lock surface that already has the keyboard keeps it
	wl_list_for_each(surface, &lock->surfaces, link) {
		if (surface->lock_surface->surface
				== wm->seat->keyboard_state.focused_surface) {
			return;
		}
	}
	wl_list_for_each(surface, &lock->surfaces, link) {
		if (surface->output != NULL && !surface->output->off) {
			seat_focus_surface(wm, surface->lock_surface->surface);
			return;
		}
	}
	if (!wl_list_empty(&lock->surfaces)) {
		surface = wl_container_of(lock->surfaces.next, surface, link);
		seat_focus_surface(wm, surface->lock_surface->surface);
	}
}

/* The lock is over: the tree goes, the focus comes back to the window that was in
 * use, and the layout takes the screen again. A lock that ended because its
 * client died does not come here — that one keeps the tree and the black. */
static void lock_end(struct wm *wm) {
	struct session_lock *lock = wm->lock;

	if (lock == NULL) {
		return;
	}
	wl_list_remove(&lock->new_surface.link);
	wl_list_remove(&lock->unlock.link);
	wl_list_remove(&lock->destroy.link);

	struct lock_surface *surface, *next;
	wl_list_for_each_safe(surface, next, &lock->surfaces, link) {
		wl_list_remove(&surface->commit.link);
		wl_list_remove(&surface->destroy.link);
		wl_list_remove(&surface->link);
		surface->lock_surface->data = NULL;
		free(surface);
	}
	if (lock->tree != NULL) {
		wlr_scene_node_destroy(&lock->tree->node);
	}
	free(lock);
	wm->lock = NULL;
	if (wm->shutting_down) {
		// Nothing to give back: the windows are being destroyed with the display
		return;
	}
	// The keyboard goes back to the window it was on: the head of the focus
	// order, on the workspace on screen, and not a window the lock put there
	wm_set_focus(wm, workspace_top(wm));
	wlr_log(WLR_INFO, "wet: the session is unlocked");
}

static void handle_lock_unlock(struct wl_listener *listener, void *data) {
	struct session_lock *lock = wl_container_of(listener, lock, unlock);

	lock_end(lock->wm);
}

/* The client is gone while the session is locked. The protocol is clear that this
 * is not an unlock: the screens stay as they are — the black, since the surfaces
 * went with the client — and the input stays blocked. */
static void handle_lock_destroy(struct wl_listener *listener, void *data) {
	struct session_lock *lock = wl_container_of(listener, lock, destroy);
	struct wm *wm = lock->wm;

	wl_list_remove(&lock->new_surface.link);
	wl_list_remove(&lock->unlock.link);
	wl_list_remove(&lock->destroy.link);
	struct lock_surface *surface, *next;
	wl_list_for_each_safe(surface, next, &lock->surfaces, link) {
		wl_list_remove(&surface->commit.link);
		wl_list_remove(&surface->destroy.link);
		wl_list_remove(&surface->link);
		free(surface);
	}
	lock->lock = NULL;
	backdrop_set(wm, true);
	if (!wm->shutting_down) {
		wlr_log(WLR_ERROR, "wet: the lock client is gone while the session is "
			"locked: the screen stays locked and dark");
	}
}

static void handle_new_lock(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, new_session_lock);
	struct wlr_session_lock_v1 *session_lock = data;

	if (wm->lock != NULL) {
		// One lock at a time: the second program is answered with `finished`,
		// which is the protocol's no, and the session stays the one that is up
		wlr_log(WLR_INFO, "wet: the session is locked already");
		wlr_session_lock_v1_destroy(session_lock);
		return;
	}
	struct session_lock *lock = calloc(1, sizeof(*lock));
	if (lock == NULL) {
		wlr_session_lock_v1_destroy(session_lock);
		return;
	}
	wl_list_init(&lock->surfaces);
	lock->wm = wm;
	lock->lock = session_lock;
	// The last child of the scene: above the windows, the bars and the panels
	lock->tree = wlr_scene_tree_create(&wm->scene->tree);
	if (lock->tree == NULL) {
		free(lock);
		wlr_session_lock_v1_destroy(session_lock);
		return;
	}

	// The session lets go before the lock is in force: the focus leaves the
	// window, the drag in progress is dropped where it is, and nothing under the
	// lock hears the pointer. The order matters — `wm_set_focus()` refuses to
	// move the focus while `wm->lock` is set
	if (wm->grabbed != NULL) {
		wm->grabbed->reordering = false;
	}
	wm->cursor_mode = CURSOR_PASSTHROUGH;
	wm->grabbed = NULL;
	wm->reorder = false;
	wm->pointer_client = 0;
	wm->pointer_layer = 0;
	wm->pointer_on_surface = false;
	wm_set_focus(wm, 0);
	wlr_seat_pointer_clear_focus(wm->seat);

	wm->lock = lock;
	lock->new_surface.notify = handle_new_lock_surface;
	wl_signal_add(&session_lock->events.new_surface, &lock->new_surface);
	lock->unlock.notify = handle_lock_unlock;
	wl_signal_add(&session_lock->events.unlock, &lock->unlock);
	lock->destroy.notify = handle_lock_destroy;
	wl_signal_add(&session_lock->events.destroy, &lock->destroy);

	// Nothing is drawn yet: the screen is the lock's, and it is black until the
	// client paints a surface of its own
	struct wlr_box box = layout_box(wm);
	lock->backdrop = wlr_scene_rect_create(lock->tree,
		box.width > 0 ? box.width : 1, box.height > 0 ? box.height : 1,
		(float[4]){ 0, 0, 0, 1 });
	if (lock->backdrop != NULL) {
		wlr_scene_node_set_position(&lock->backdrop->node, box.x, box.y);
	}

	// A locker started by `spawn_client` is what that command was waiting for: it
	// has no window and no id, so the answer is the process it is (a scenario
	// that drives the lock with `--unlock-after` has no use for it, and one that
	// signals it has the pid)
	if (wm->spawn_pending) {
		pid_t pid = 0;
		uid_t uid;
		gid_t gid;
		wl_client_get_credentials(
			wl_resource_get_client(session_lock->resource), &pid, &uid, &gid);
		if (pid > 0 && getpgid(pid) == wm->spawn_pgid) {
			wm->spawn_pending = false;
			control_reply(wm->control, "OK spawn_client %d\n", (int)pid);
			control_reply_send(wm->control);
		}
	}

	wlr_session_lock_v1_send_locked(session_lock);
	wlr_log(WLR_INFO, "wet: the session is locked");
	runtime_changed(wm);
	idle_sync(wm);
}

bool lock_init(struct wm *wm) {
	wm->session_lock_manager = wlr_session_lock_manager_v1_create(wm->display);
	if (wm->session_lock_manager == NULL) {
		return false;
	}
	wm->new_session_lock.notify = handle_new_lock;
	wl_signal_add(&wm->session_lock_manager->events.new_lock,
		&wm->new_session_lock);
	return true;
}

struct wlr_surface *lock_surface_at(struct wm *wm, double lx, double ly,
		double *sx, double *sy) {
	struct session_lock *lock = wm->lock;
	struct lock_surface *surface;

	if (lock == NULL) {
		return NULL;
	}
	wl_list_for_each(surface, &lock->surfaces, link) {
		if (surface->output == NULL || surface->output->off) {
			continue;
		}
		struct wlr_box box = surface->output->box;
		if (lx < box.x || ly < box.y || lx >= box.x + box.width
				|| ly >= box.y + box.height) {
			continue;
		}
		*sx = lx - box.x;
		*sy = ly - box.y;
		return surface->lock_surface->surface;
	}
	return NULL;
}

void lock_output_resized(struct wm *wm, struct output *output) {
	struct session_lock *lock = wm->lock;
	struct lock_surface *surface;

	if (lock == NULL) {
		return;
	}
	backdrop_place(wm);
	if (lock->lock == NULL) {
		// A lock whose client died has no surface to place: the black is all
		return;
	}
	wl_list_for_each(surface, &lock->surfaces, link) {
		if (surface->output != output) {
			continue;
		}
		struct wlr_box box = output->box;
		wlr_scene_node_set_position(&surface->tree->node, box.x, box.y);
		if (box.width > 0 && box.height > 0) {
			wlr_session_lock_surface_v1_configure(surface->lock_surface,
				box.width, box.height);
		}
	}
}
