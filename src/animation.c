/*
 * The open animation: a slot on a window's node, a program the renderer runs,
 * and a clock. The fixture pins the clock; nothing else here knows about time.
 */
#include "wm.h"

#include "infobar.h"

/* The open animation: the window fades in from black. At progress 1 this is the
 * frame the window has with no animation at all, which is why the slot is taken
 * off at that point instead of being drawn with a no-op program. */
const char *animation_source =
	"vec4 window(vec2 uv) {\n"
	"  vec4 src = umbriel_sample(uv);\n"
	"  return vec4(src.rgb * umbriel_clamped_progress, src.a);\n"
	"}\n";

/* The close animation is the same fade the other way round: at progress 0 the
 * frame is the window as it stands, and the last frame of it is black. */
const char *animation_close_source =
	"vec4 window(vec2 uv) {\n"
	"  vec4 src = umbriel_sample(uv);\n"
	"  return vec4(src.rgb * (1.0 - umbriel_clamped_progress), src.a);\n"
	"}\n";

/* The close animation: the window is copied where it stands, in the tree it was
 * drawn in, and the copy fades out. The copy is above the window in the sibling
 * order (it was created last), so it is what is seen while the client's own
 * nodes are still there — and it is all that is left of it a frame later. The
 * clock is the animation clock, so a scenario that pins it lands on a known
 * progress. */
bool close_animation_start(struct wm *wm, struct client *client) {
	int duration = wm->animation_ms[ANIMATION_CLOSE];
	if (wm->shutting_down || duration <= 0 || !wm->animation_supported) {
		return false;
	}
	struct wlr_scene_node *node = wlr_scene_node_snapshot(
		&client->group->node, client->group->node.parent, NULL);
	if (node == NULL) {
		return false;
	}
	struct fading_window *fading = calloc(1, sizeof(*fading));
	if (fading == NULL) {
		wlr_scene_node_destroy(node);
		return false;
	}
	fading->wm = wm;
	fading->node = node;
	fading->start_ms = animation_now(wm);
	fading->duration_ms = duration;
	wl_list_insert(&wm->fading, &fading->link);

	// The slot is set now, at progress 0, so the first frame after this is the
	// window as it stands and not one with no slot at all
	struct fx_animation_parameters parameters = {0};
	animation_set_slot(wm, node, true, &parameters);
	return true;
}

/* The area a window covers while it slides, which is what has to be redrawn: the
 * scene damages the nodes it moves, but not the size a clipped content leaves
 * behind, and not the frame the effects are rebuilt around */
static void damage_box(struct client *client, struct wlr_box box) {
	int margin = client_border(client) + client_titlebar(client);
	box.x -= margin;
	box.y -= margin;
	box.width += 2 * margin;
	box.height += 2 * margin;
	struct output *output = output_of_client(client->wm, client);
	if (output == NULL || output->scene_output == NULL) {
		return;
	}
	pixman_region32_t damage;
	pixman_region32_init_rect(&damage, box.x, box.y, box.width, box.height);
	wlr_scene_output_damage(output->scene_output, &damage);
	pixman_region32_fini(&damage);
}

/* The buffer of the window's own surface in its scene tree, not a popup or a
 * subsurface: the animation scales the window's content to the box the springs
 * draw, and that is this buffer. */
struct animation_surface_walk {
	struct wlr_surface *surface;
	struct wlr_scene_surface *found;
};

static void animation_surface_walk_buffer(struct wlr_scene_buffer *buffer,
		int sx, int sy, void *data) {
	struct animation_surface_walk *walk = data;
	if (walk->found != NULL) {
		return;
	}
	struct wlr_scene_surface *surface =
		wlr_scene_surface_try_from_buffer(buffer);
	if (surface != NULL && surface->surface == walk->surface) {
		walk->found = surface;
	}
}

static struct wlr_scene_buffer *animation_content_buffer(struct client *client) {
	if (client->scene_tree == NULL || client_surface(client) == NULL) {
		return NULL;
	}
	struct animation_surface_walk walk = { .surface = client_surface(client) };
	wlr_scene_node_for_each_buffer(&client->scene_tree->node,
		animation_surface_walk_buffer, &walk);
	if (walk.found == NULL || walk.found->buffer == NULL) {
		return NULL;
	}
	return walk.found->buffer;
}

static void animation_fit_content(struct client *client, struct wlr_box box) {
	struct wlr_scene_buffer *buffer = animation_content_buffer(client);
	if (buffer == NULL || buffer->buffer == NULL) {
		return;
	}
	// The client answers the configure at once, so on the way from a tile to a
	// smaller float its new buffer is smaller than the box the frame is still
	// springing out of. The clip alone only cuts an oversized buffer; it leaves
	// the smaller one at the top-left with the backdrop showing inside the
	// frame. Drawing the whole buffer at the animated size makes the content
	// follow the box in both directions until the client has its final size.
	// An X11 window has no clip tree, so the same scaling is its only fit: its
	// one surface is drawn at the animated size for the length of the arc.
	wlr_scene_buffer_set_source_box(buffer, NULL);
	wlr_scene_buffer_set_dest_size(buffer, box.width, box.height);
}

/* Put the content back to its own size at the end of an arc. The xdg clip is
 * reset by client_animation_stop(), which reconfigures its surface; X11 has no
 * clip and no subsurface tree to do that for it. */
static void animation_reset_content(struct client *client) {
	struct wlr_scene_buffer *buffer = animation_content_buffer(client);
	struct wlr_surface *surface = client_surface(client);
	if (buffer == NULL || surface == NULL) {
		return;
	}
	wlr_scene_buffer_set_source_box(buffer, NULL);
	wlr_scene_buffer_set_dest_size(buffer, surface->current.width,
		surface->current.height);
}

/* One frame of a slide: the group at the interpolated corner, the content clipped
 * to the interpolated size, and the frame built around it. The clip is what makes
 * a window that is still drawing its old, larger buffer fit the box it is being
 * given. Both the xdg tree's clip and the window buffer's own destination size
 * are set from the box, so an old buffer fits in either direction and a new
 * smaller one does not sit at the top-left with the backdrop inside the frame.
 * X11 has no tree to clip (one surface, no subsurfaces); its surface buffer is
 * still drawn at the animated size, which is what keeps its content in the
 * frame while the client catches up with the configure. */
static void animation_apply(struct client *client, struct wlr_box box) {
	struct wlr_box previous = client->anim.shown;
	client->anim.shown = box;

	wlr_scene_node_set_position(&client->group->node, box.x, box.y);
	if (client->toplevel != NULL) {
		// Clip in the content tree's own coordinates, which start at the
		// surface's corner: the window geometry is where the client says its
		// window starts, the client-side title bar above it included
		struct wlr_box geometry = client->toplevel->base->geometry;
		struct wlr_box clip = {
			.x = geometry.x,
			.y = geometry.y,
			.width = box.width,
			.height = box.height,
		};
		wlr_scene_subsurface_tree_set_clip(&client->scene_tree->node, &clip);
	}
	animation_fit_content(client, box);
	// The ring, the shadow, the blur and the bar are built from the box the
	// window has (client_frame_box() answers the one being drawn), so they follow
	// the slide instead of staying around the tile it left. Nothing about them
	// changes from one frame of a slide to the next but the box, so they are
	// moved and resized rather than built again — and on the frames where that is
	// not true (the first one of a slide into fullscreen, say) the frame is
	// rebuilt instead
	if (!client_frame_follow(client)) {
		client_apply_effects(client);
	}

	damage_box(client, previous);
	damage_box(client, box);
}

/* The springs of the tile's arc for this movement. `tile_spring = 1` keeps
 * wlr_fx_spring's own constants. More bounces lower the damping ratio so the
 * window passes its target again and again, each bounce smaller; the ratio is
 * chosen so the last requested bounce is about two pixels for the distance
 * the window is actually moving (the largest edge travel), and the next one is
 * under the settle threshold. Small moves therefore may settle before all
 * the bounces are seen, which is the eye's answer as well as the pixel's.
 * `tile_spring_speed` is applied to the interval the springs are stepped by,
 * not to their constants: the virtual time runs faster or slower, so the shape
 * and the bounce count stay exactly the same and only the clock changes. */
static void tile_spring_constants(const struct wm *wm, struct wlr_box from,
		struct wlr_box to, double *stiffness, double *damping) {
	const double pi = 3.14159265358979323846;
	const double bounce = 2.0;
	*stiffness = WLR_FX_SPRING_STIFFNESS_DEFAULT;
	*damping = WLR_FX_SPRING_DAMPING_DEFAULT;
	if (wm->tile_spring > 1) {
		// The four edges move by these amounts: x and y alone are not the
		// whole story when the box also changes size.
		double travel = fabs((double)to.x - from.x);
		double other = fabs((double)to.y - from.y);
		if (other > travel) {
			travel = other;
		}
		other = fabs((double)(to.x + to.width) - (from.x + from.width));
		if (other > travel) {
			travel = other;
		}
		other = fabs((double)(to.y + to.height) - (from.y + from.height));
		if (other > travel) {
			travel = other;
		}
		// D * r^(2*n - 1) is the nth overshoot past the target, with r the
		// decay per half cycle: r = exp(-pi*zeta/sqrt(1 - zeta^2)).
		double distance = travel > bounce * 2.0 ? travel : bounce * 2.0;
		double r = pow(bounce / distance,
			1.0 / (2.0 * wm->tile_spring - 1.0));
		double log_r = log(r);
		double zeta = -log_r / sqrt(pi * pi + log_r * log_r);
		*damping = 2.0 * zeta * sqrt(*stiffness);
	}
}

/* A window the layout (or a rule, or a toggle) has given a new box: it slides
 * there instead of jumping, when the animations are on. `from` is the box it is
 * drawn in now — the setters have already moved it to `to`, because the client is
 * configured with the box it will have whatever the frame shows — and the first
 * frame is `from`, so nothing is seen to jump before the slide starts. A second
 * box while it is still moving keeps the slide going from where it is: two
 * arrangements in the same frame are one movement, not two.
 *
 * Fullscreen and maximize are this too, and nothing more: their box is
 * `state_box()` and it is asked for the same way. What the frame is built for is
 * the state the window has, so a window going fullscreen drops its ring and its
 * bar at the first frame — the screen has no frame around it — and one leaving
 * fullscreen has them from the first frame, growing back with it. */
static void animation_start(struct client *client, struct wlr_box from,
		struct wlr_box to, int duration) {
	struct wm *wm = client->wm;
	// The spring does not take its length from `animations`: tile_spring > 0
	// is the arc even when animations[slide] = 0 turned the eased slide off
	const bool spring = wm->tile_spring > 0;
	if ((duration <= 0 && !spring) || !wm->animation_supported
			|| client->group == NULL || !client->mapped) {
		return;
	}
	if (client->anim.running) {
		from = client->anim.shown;
	} else {
		client->anim.start_ms = animation_now(wm);
		client->anim.duration_ms = duration;
	}
	// A window the layout gives a box is a window that stays on screen, whatever
	// it was doing before
	client->anim.leaving = false;
	client->anim.from = from;
	client->anim.to = to;
	if (wlr_box_equal(&from, &to)) {
		client_animation_stop(client);
		return;
	}
	// The tile's arc: four springs toward the new box, started where the
	// window is drawn now. A slide that is already running on its springs
	// retargets them — two arrangements in one frame are one movement, with
	// the velocity the motion had. A slide that was running on the eased clock
	// when the file turned the spring on gets fresh springs from the box it is
	// drawn in, not the leftovers of an older arc. What the spring does not
	// own is "already running": an eased slide that is switched to springs
	// starts where it is drawn.
	const bool spring_was = client->anim.running && client->anim.spring;
	client->anim.spring = spring;
	if (client->anim.spring) {
		double values[4] = { from.x, from.y, from.width, from.height };
		double targets[4] = { to.x, to.y, to.width, to.height };
		if (!spring_was) {
			double stiffness, damping;
			tile_spring_constants(wm, from, to, &stiffness, &damping);
			for (size_t i = 0; i < 4; i++) {
				wlr_fx_spring_init(&client->anim.springs[i], values[i]);
				wlr_fx_spring_set_constants(&client->anim.springs[i],
					stiffness, damping);
			}
		}
		for (size_t i = 0; i < 4; i++) {
			wlr_fx_spring_set_target(&client->anim.springs[i], targets[i]);
		}
		// The frame the springs are stepped from is now, not the start of a
		// slide that may have been running for a while: the interval since
		// the last frame was already integrated
		client->anim.spring_last_ms = animation_now(wm);
	}
	client->anim.running = true;
	animation_apply(client, from);
}

void client_animation_start(struct client *client, struct wlr_box from,
		struct wlr_box to) {
	animation_start(client, from, to,
		client->wm->animation_ms[ANIMATION_SLIDE]);
}

/* A window leaving the screen with the workspace it was on: the slide it would
 * have to any box, with the one difference that at the end it is not drawn. The
 * windows of a workspace that is not shown are out of the scene, so a switch has
 * to keep this one in it until it has gone — that is what `leaving` is for, and
 * what `client_animation_stop()` does with it. */
void client_animation_leave(struct client *client, struct wlr_box from,
		struct wlr_box to) {
	if (client->group == NULL) {
		return;
	}
	animation_start(client, client->anim.running ? client->anim.shown
		: from, to, client->wm->animation_ms[ANIMATION_SLIDE]);
	if (!client->anim.running) {
		// A renderer or a config with no slide: it is gone now, and the frame
		// is what it was — the next arrange builds it around the box the layout
		// will give
		wlr_scene_node_set_enabled(&client->group->node, false);
		client_arrange_abandon(client);
		return;
	}
	client->anim.leaving = true;
}

/* A window going into its infobar cell: the slide reaches the cell and the
 * window is not drawn there — the cell's icon is the picture that stays. It is
 * the same end as a window leaving with its workspace (off the scene, the node
 * back in the box it left), with the cell as the box it goes to. */
bool client_animation_minimize(struct client *client, struct wlr_box from,
		struct wlr_box to) {
	if (client->group == NULL) {
		return false;
	}
	animation_start(client, client->anim.running ? client->anim.shown
		: from, to, client->wm->animation_ms[ANIMATION_MINIMIZE]);
	if (!client->anim.running) {
		// No animation: the window is off the screen now, and the cell is
		// its only picture
		wlr_scene_node_set_enabled(&client->group->node, false);
		client_arrange_abandon(client);
		return false;
	}
	client->anim.leaving = true;
	return true;
}

/* The other half: the window grows out of the cell, from the square it was
 * drawn in (the cell's box, read before the row gave it up) to the box it kept
 * while it was away. */
bool client_animation_restore(struct client *client, struct wlr_box from,
		struct wlr_box to) {
	animation_start(client, client->anim.running ? client->anim.shown
		: from, to, client->wm->animation_ms[ANIMATION_MINIMIZE]);
	return client->anim.running;
}

/* The slide is over, or never was: the window is where it was going, the content
 * is not clipped any more, and the frame is built for the box it has. */
void client_animation_stop(struct client *client) {
	if (!client->anim.running) {
		return;
	}
	struct wlr_box last = client->anim.shown;
	client->anim.running = false;
	if (client->anim.leaving) {
		// Off the screen and out of the scene: the workspace it went to has no
		// place for it yet, and building the frame around the box it slid to
		// would be work nobody sees
		client->anim.leaving = false;
		wlr_scene_node_set_enabled(&client->group->node, false);
		client_arrange_abandon(client);
		if (client->toplevel == NULL) {
			animation_reset_content(client);
		}
		damage_box(client, last);
		if (client->minimized) {
			// The window has landed in its cell: the icon answers it with the
			// same clock, on the same duration, a little past its size
			client->taskbar_pop_ms = animation_now(client->wm);
		}
		// ...and the corner it slid to is a picture of a screen going away,
		// not where the window is. The node goes back to the box it slid from,
		// because that box is what the rest of the compositor reads while the
		// window is off screen: `drawn_box()` is where the next switch starts
		// its slide, what a configure is measured against, and what `state`
		// prints. A window the layout places gets a box again on the next
		// arrange and this would not matter, but a float, a maximized one, a
		// fullscreen one and every window of a floating layout are placed by
		// nobody — for them the slide would be the last word on where they
		// are, so they would come back a screen to the side of where they were,
		// off the screen, with the slide itself as the thing that moved them
		wlr_scene_node_set_position(&client->group->node,
			client->anim.from.x, client->anim.from.y);
		runtime_state_changed(client->wm);
		return;
	}
	wlr_scene_node_set_position(&client->group->node, client->anim.to.x,
		client->anim.to.y);
	if (client->toplevel != NULL) {
		wlr_scene_subsurface_tree_set_clip(&client->scene_tree->node, NULL);
	} else {
		animation_reset_content(client);
	}
	client_apply_effects(client);
	damage_box(client, last);
	damage_box(client, client->anim.to);
	// The box `state` prints is this one. While the slide was running it was the
	// box the window was leaving, which is the truth about what is drawn and not
	// about where the window is: a `state` read after a switch would keep saying
	// every window of the new workspace still sat where the old one had it
	runtime_state_changed(client->wm);
}

/* Moves every sliding window to the current clock, and answers whether any is
 * still on its way. */
/* A workspace switch in its fade form: `WLR_SCENE_ANIMATION_FADE_THROUGH` on
 * each window's group node. The leaving workspace runs the first half of the
 * shader's progress (1 -> 0, to black) and the arriving one the second (0 -> 1,
 * from black); one window or the other is on screen at a time, because the
 * incoming group is disabled until the halfway frame and the outgoing one is
 * disabled there. The clock is `animations[slide]`, the same line the sideways
 * slide uses. */
void workspace_fade_begin(struct wm *wm, int from, int to) {
	const int duration = wm->animation_ms[ANIMATION_SLIDE];
	const bool animate = duration > 0 && wm->animation_supported;
	bool any = false;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		const bool incoming = client->workspace == to;
		const bool outgoing = client->workspace == from;
		if (!incoming && !outgoing) {
			continue;
		}
		if (client->group == NULL || !client->mapped || client->minimized
				|| client->rules_hidden) {
			continue;
		}
		// A box slide the arrange started is settled first: a fade keeps every
		// window where the layout put it and only changes the picture.
		if (client->anim.running) {
			client_animation_stop(client);
		}
		if (!animate) {
			if (outgoing) {
				wlr_scene_node_set_enabled(&client->group->node, false);
				client_arrange_abandon(client);
			} else {
				wlr_scene_node_set_enabled(&client->group->node, true);
			}
			continue;
		}
		client->ws_fade.running = true;
		client->ws_fade.incoming = incoming;
		if (incoming) {
			wlr_scene_node_set_enabled(&client->group->node, false);
		} else {
			wlr_scene_node_set_enabled(&client->group->node, true);
			wlr_scene_node_set_animation_fade(&client->group->node,
				WLR_SCENE_ANIMATION_FADE_THROUGH, 0.0f);
		}
		any = true;
	}
	if (!animate || !any) {
		wm->workspace_fade_running = false;
		wm->workspace_fade_incoming = false;
		return;
	}
	wm->workspace_fade_running = true;
	wm->workspace_fade_incoming = false;
	wm->workspace_fade_start_ms = animation_now(wm);
	wm->workspace_fade_duration_ms = duration;
}

/* Forget a fade now: an arriving window is put on screen and a leaving one is
 * taken off it, with the slot cleared, so the next switch starts from a clean
 * scene whether it is a slide or a fade. */
void workspace_fade_cancel(struct wm *wm) {
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (!client->ws_fade.running) {
			continue;
		}
		const bool incoming = client->ws_fade.incoming;
		client->ws_fade.running = false;
		client->ws_fade.incoming = false;
		if (client->group == NULL) {
			continue;
		}
		wlr_scene_node_set_animation_fade(&client->group->node,
			WLR_SCENE_ANIMATION_FADE_THROUGH, 1.0f);
		if (incoming) {
			if (client->mapped && !client->minimized) {
				wlr_scene_node_set_enabled(&client->group->node, true);
			}
		} else {
			wlr_scene_node_set_enabled(&client->group->node, false);
			client_arrange_abandon(client);
		}
	}
	wm->workspace_fade_running = false;
	wm->workspace_fade_incoming = false;
}

bool workspace_fade_update(struct wm *wm) {
	if (!wm->workspace_fade_running) {
		return false;
	}
	const int64_t now = animation_now(wm);
	double progress = 1.0;
	if (wm->workspace_fade_duration_ms > 0) {
		progress = (double)(now - wm->workspace_fade_start_ms)
			/ (double)wm->workspace_fade_duration_ms;
	}
	if (progress < 0.0) {
		progress = 0.0;
	}
	if (progress > 1.0) {
		progress = 1.0;
	}

	// At the middle the old workspace has reached black and leaves the scene;
	// the new one takes its place and starts from black.
	if (!wm->workspace_fade_incoming && progress >= 0.5) {
		wm->workspace_fade_incoming = true;
		struct client *client;
		wl_list_for_each(client, &wm->clients, link) {
			if (!client->ws_fade.running) {
				continue;
			}
			if (client->ws_fade.incoming) {
				if (client->group != NULL && client->mapped
						&& !client->minimized) {
					wlr_scene_node_set_enabled(&client->group->node, true);
				} else {
					client->ws_fade.running = false;
					client->ws_fade.incoming = false;
				}
			} else {
				if (client->group != NULL) {
					wlr_scene_node_set_animation_fade(&client->group->node,
						WLR_SCENE_ANIMATION_FADE_THROUGH, 1.0f);
					wlr_scene_node_set_enabled(&client->group->node, false);
				}
				client_arrange_abandon(client);
				client->ws_fade.running = false;
			}
		}
	}

	bool running = false;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (!client->ws_fade.running) {
			continue;
		}
		if (client->group == NULL || !client->mapped || client->minimized) {
			client->ws_fade.running = false;
			client->ws_fade.incoming = false;
			continue;
		}
		if (progress >= 1.0) {
			wlr_scene_node_set_animation_fade(&client->group->node,
				WLR_SCENE_ANIMATION_FADE_THROUGH, 1.0f);
			if (client->ws_fade.incoming) {
				wlr_scene_node_set_enabled(&client->group->node, true);
			}
			client->ws_fade.running = false;
			client->ws_fade.incoming = false;
			continue;
		}
		if (client->ws_fade.incoming) {
			if (wm->workspace_fade_incoming) {
				wlr_scene_node_set_animation_fade(&client->group->node,
					WLR_SCENE_ANIMATION_FADE_THROUGH, (float)progress);
			}
		} else if (!wm->workspace_fade_incoming) {
			wlr_scene_node_set_animation_fade(&client->group->node,
				WLR_SCENE_ANIMATION_FADE_THROUGH, (float)progress);
		}
		running = true;
	}
	if (!running) {
		workspace_fade_cancel(wm);
		return false;
	}
	return true;
}

bool client_animation_update(struct wm *wm) {
	const int64_t now = animation_now(wm);
	bool running = false;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (!client->anim.running) {
			continue;
		}
		// A window that is gone, or that lost its group (a workspace change, a
		// client that unmapped mid-slide) has no box to be drawn in: what is
		// left of it is skipped rather than drawn at the last corner
		if (client->group == NULL || !client->mapped) {
			client_animation_stop(client);
			continue;
		}
		struct wlr_box box;
		if (client->anim.spring) {
			// The arc: the springs are stepped with the interval since the
			// last frame, and the box is where they are. The blur and the
			// frame follow the box animation_apply() builds, so they stay
			// rectangular and aligned while the window moves
			int64_t dt = now - client->anim.spring_last_ms;
			client->anim.spring_last_ms = now;
			if (dt < 0) {
				dt = 0;
			}
			double speed = wm->tile_spring_speed > 0.0f
				? (double)wm->tile_spring_speed : 1.0;
			bool active = false;
			for (size_t i = 0; i < 4; i++) {
				wlr_fx_spring_step(&client->anim.springs[i],
					(double)dt * speed);
				active |= wlr_fx_spring_active(&client->anim.springs[i]);
			}
			box = (struct wlr_box){
				.x = (int)lround(wlr_fx_spring_value(
					&client->anim.springs[0])),
				.y = (int)lround(wlr_fx_spring_value(
					&client->anim.springs[1])),
				.width = (int)lround(wlr_fx_spring_value(
					&client->anim.springs[2])),
				.height = (int)lround(wlr_fx_spring_value(
					&client->anim.springs[3])),
			};
			if (box.width < 1) {
				box.width = 1;
			}
			if (box.height < 1) {
				box.height = 1;
			}
			animation_apply(client, box);
			if (!active) {
				// Settled: the springs are on the box the layout gave, to
				// the pixel, and there is no damage left behind
				client_animation_stop(client);
			} else {
				running = true;
			}
			continue;
		}
		float progress = 1.0f;
		if (client->anim.duration_ms > 0) {
			progress = (float)(now - client->anim.start_ms)
				/ (float)client->anim.duration_ms;
		}
		if (progress >= 1.0f) {
			client_animation_stop(client);
			continue;
		}
		if (progress < 0.0f) {
			progress = 0.0f;
		}
		// Ease-out cubic: the window leaves the tile it had and settles into
		// the new one, fast at first and slow at the end
		float remaining = 1.0f - progress;
		float eased = 1.0f - remaining * remaining * remaining;
		box = (struct wlr_box){
			.x = (int)(client->anim.from.x
				+ (client->anim.to.x - client->anim.from.x) * eased),
			.y = (int)(client->anim.from.y
				+ (client->anim.to.y - client->anim.from.y) * eased),
			.width = (int)(client->anim.from.width
				+ (client->anim.to.width - client->anim.from.width) * eased),
			.height = (int)(client->anim.from.height
				+ (client->anim.to.height - client->anim.from.height) * eased),
		};
		if (box.width < 1) {
			box.width = 1;
		}
		if (box.height < 1) {
			box.height = 1;
		}
		animation_apply(client, box);
		running = true;
	}
	return running;
}

int64_t animation_now(struct wm *wm) {
	if (wm->animation_clock_pinned) {
		return wm->animation_clock_ms;
	}
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* Moves every running animation to the current clock, and returns whether any is
 * still running. The slot is the whole state: the scene draws it, and the
 * compositor only keeps the progress. */
/* The slot for a running animation: the compositor's own program where the
 * renderer compiles one, the built-in fade where the renderer draws the
 * built-ins itself (Vulkan). The parameters are the same either way. With
 * `window_transition = zoom` both renderers draw the built-in zoom, so no
 * program of the compositor's is involved and the two cannot disagree. */
void animation_set_slot(struct wm *wm, struct wlr_scene_node *node,
		bool closing, const struct fx_animation_parameters *parameters) {
	if (wm->window_transition == WINDOW_ZOOM) {
		wlr_scene_node_set_animation_zoom(node,
			closing ? WLR_SCENE_ANIMATION_ZOOM_OUT :
				WLR_SCENE_ANIMATION_ZOOM_IN,
			parameters->linear_progress);
		return;
	}

	if (wm->animation_shader != NULL) {
		wlr_scene_node_set_animation(node,
			closing ? FX_SLOT_WINDOWS_OUT : FX_SLOT_WINDOWS_IN,
			closing ? wm->animation_close_shader : wm->animation_shader,
			parameters);
		return;
	}

	wlr_scene_node_set_animation_builtin(node,
		closing ? FX_SLOT_WINDOWS_OUT : FX_SLOT_WINDOWS_IN,
		closing ? FX_ANIMATION_BUILTIN_FADE_OUT : FX_ANIMATION_BUILTIN_FADE_IN,
		parameters);
}

/*
 * The strength of a window is not a slot like the fades: it is a number on each
 * buffer of its tree, so the move towards the target is a walk over those
 * buffers, a frame at a time, on the same clock. A slot would be the renderer's
 * program and would have to fade through black; this fades through what is
 * behind the window, which is what "quieter" means here.
 */
bool opacity_update(struct wm *wm) {
	const int64_t now = animation_now(wm);
	bool running = false;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (!client->opacity_running) {
			continue;
		}
		float progress = 1.0f;
		if (client->opacity_duration_ms > 0) {
			progress = (float)(now - client->opacity_start_ms)
				/ (float)client->opacity_duration_ms;
		}
		if (progress < 0.0f) {
			progress = 0.0f;
		}
		if (progress >= 1.0f) {
			client->opacity = client->opacity_to;
			client->opacity_running = false;
			client_opacity_apply(client);
			continue;
		}
		client->opacity = client->opacity_from
			+ (client->opacity_to - client->opacity_from) * progress;
		client_opacity_apply(client);
		running = true;
	}
	return running;
}

/* The target the focus asks for, and the ramp that gets there. Setting the same
 * target twice starts nothing: a rebuild of the effects, or a reload that does
 * not touch the strength, must not restart a move that is under way */
void client_opacity_focus(struct client *client) {
	struct wm *wm = client->wm;
	float target = client_opacity_target(client);
	if (client->opacity_running && client->opacity_to == target) {
		return;
	}
	// A ramp that is running towards another target is a ramp that has to turn
	// round, not one that is skipped: a window that maps and takes this one's
	// focus within the fade turns it back where it is, and a window that stayed
	// on its way up would be whole forever (`test/focus_fade.py`, the third run)
	if (client->opacity_running || client->opacity != target) {
		client->opacity_from = client->opacity;
		client->opacity_to = target;
		client->opacity_start_ms = animation_now(wm);
		client->opacity_duration_ms = wm->animation_ms[ANIMATION_FOCUS];
		client->opacity_running = client->opacity_duration_ms > 0
			&& client->opacity_from != target;
		if (!client->opacity_running) {
			client->opacity = target;
			client_opacity_apply(client);
		}
	}
	// The blur waits for a window that is not translucent, and the walk above is
	// what makes it translucent: the node is there for the effect, its drawing
	// follows the target
	if (client->blur != NULL) {
		wlr_scene_node_set_enabled(&client->blur->node, target >= 1.0f);
	}
	// The black card under a quiet window follows the focus in the same pass: a
	// window that just gained the focus is lit again without waiting for a
	// rebuild of its effects
	client_dim_apply(client);
	// The colour of a quiet window follows the focus in the same pass, and it is
	// not a ramp: a filter either is the unfocused one or it is not
	client_filter_apply(client);
	// A frame that follows its window is painted with the strength it is heading
	// for, so the ring does not wait for the next focus change to notice
	client_paint_border(client);
}

/*
 * The ring follows the focus the same way the strength does: a number per window,
 * a target the focus sets, and a walk over the windows on the same clock. What is
 * different is where the number ends up — the ring is four rects and a bar
 * (`client_paint_border()`), so a frame of this ramp writes a colour into them
 * and the scene damages the rect it changed. That is the whole animation: no node
 * is built, no buffer is walked, and a renderer without an animation pass draws
 * it as well as any other.
 */
bool focus_update(struct wm *wm) {
	const int64_t now = animation_now(wm);
	bool running = false;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (!client->focus_running) {
			continue;
		}
		float progress = 1.0f;
		if (client->focus_duration_ms > 0) {
			progress = (float)(now - client->focus_start_ms)
				/ (float)client->focus_duration_ms;
		}
		if (progress < 0.0f) {
			progress = 0.0f;
		}
		if (progress >= 1.0f) {
			client->focus_strength = client->focus_to;
			client->focus_progress = 1.0f;
			client->focus_running = false;
			client_paint_border(client);
			continue;
		}
		client->focus_strength = client->focus_from
			+ (client->focus_to - client->focus_from) * progress;
		client->focus_progress = progress;
		client_paint_border(client);
		running = true;
	}
	return running;
}

/* What the focus asks the ring for, and the ramp that gets it there: the same
 * target twice starts nothing, so a rebuild of the effects does not restart a
 * move that is under way */
void client_focus_animation(struct client *client) {
	struct wm *wm = client->wm;
	const float target = client->id == wm->focused ? 1.0f : 0.0f;
	if (client->focus_running && client->focus_to == target) {
		return;
	}
	if (client->focus_running || client->focus_strength != target) {
		client->focus_from = client->focus_strength;
		client->focus_to = target;
		client->focus_start_ms = animation_now(wm);
		client->focus_duration_ms = wm->animation_ms[ANIMATION_FOCUS];
		client->focus_running = client->focus_duration_ms > 0;
		client->focus_progress = 0.0f;
		if (!client->focus_running) {
			client->focus_strength = target;
			client->focus_progress = 1.0f;
		}
	}
}

/* The mode, on or off or the other one: every window is told the new target and
 * the ramps do the rest. The keyboard focus is not moved — a window that is quiet
 * is still the one being typed into. The card a theater window is drawn over is
 * built and rebuilt with the effects, so the mode is applied there too: a switch
 * in or out of `theater` is a frame of every window (`runtime_changed()`), and
 * the nodes are what that frame needs */
void opacity_mode_set(struct wm *wm, enum opacity_mode mode) {
	if (wm->opacity_mode == mode) {
		return;
	}
	wm->opacity_mode = mode;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		// The card exists only while the theater is the mode: in and out of it
		// is a rebuild, and transparency needs no node at all
		client_apply_effects(client);
		client_opacity_focus(client);
	}
	// The frame a window redraws is not this: the target moved on every window,
	// and a frame has to be drawn for them to be seen. `runtime_changed()` asks
	// for one the same way an effects command does
	runtime_changed(wm);
}

bool animation_update(struct wm *wm) {
	// Before the fades: the walk over the buffers is what the frames below
	// commit, and it runs on a renderer without an animation pass too
	const bool quiet = opacity_update(wm);
	// The ring's colour moving to the window that has the focus, which is the
	// one animation that is only a colour: it needs no renderer pass either
	const bool ring = focus_update(wm);
	// The windows on their way to a new box: no renderer pass needed, the scene
	// draws them where they are told
	const bool sliding = client_animation_update(wm);
	// The workspace switch through black: a built-in slot, on both renderers
	const bool workspace_fading = workspace_fade_update(wm);
	// The cell a window just landed in: the icon is a buffer and a rect moved
	// around their middle, so it needs neither pass either
	const bool popping = infobar_taskbar_update(wm);
	// The light a title bar answers a focus with is a rect moved along the bar,
	// so it needs neither pass either
	const bool sweeping = titlebar_sweep_update(wm);
	if (!wm->animation_supported) {
		return quiet || ring || sliding || workspace_fading || popping || sweeping;
	}

	const int64_t now = animation_now(wm);
	bool running = false;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (!client->animation_running) {
			continue;
		}

		float progress = 1.0f;
		if (client->animation_duration_ms > 0) {
			progress = (float)(now - client->animation_start_ms) /
				(float)client->animation_duration_ms;
		}
		if (progress < 0.0f) {
			progress = 0.0f;
		}
		if (progress >= 1.0f) {
			client->animation_running = false;
			wlr_scene_node_set_animation(&client->group->node,
				client->animation_closing ? FX_SLOT_WINDOWS_OUT :
					FX_SLOT_WINDOWS_IN, NULL, NULL);
			if (client->animation_closing) {
				// The window has faded out: it leaves the scene now, which is
				// the unmap the animation was for (the client itself stays,
				// so a scenario can still name it)
				wlr_scene_node_set_enabled(&client->group->node, false);
				client->mapped = false;
			}
			continue;
		}

		struct fx_animation_parameters parameters = {0};
		parameters.progress = progress;
		parameters.linear_progress = progress;
		animation_set_slot(wm, &client->group->node, client->animation_closing,
			&parameters);
		running = true;
	}

	// The windows that are closing are copies, not clients: nothing takes them
	// out of the scene but this loop
	struct fading_window *fading, *next;
	wl_list_for_each_safe(fading, next, &wm->fading, link) {
		float progress = 1.0f;
		if (fading->duration_ms > 0) {
			progress = (float)(now - fading->start_ms) /
				(float)fading->duration_ms;
		}
		if (progress >= 1.0f) {
			wl_list_remove(&fading->link);
			wlr_scene_node_set_animation(fading->node,
				FX_SLOT_WINDOWS_OUT, NULL, NULL);
			wlr_scene_node_destroy(fading->node);
			free(fading);
			continue;
		}
		if (progress < 0.0f) {
			progress = 0.0f;
		}
		struct fx_animation_parameters parameters = {0};
		parameters.progress = progress;
		parameters.linear_progress = progress;
		animation_set_slot(wm, fading->node, true, &parameters);
		running = true;
	}
	return running || quiet || sliding || workspace_fading || popping || sweeping;
}

/*
 * animate [<id> open|close [duration_ms]]
 *
 * Starts an animation on a mapped window — `open` fades it in from black, `close`
 * fades it out and then takes it out of the scene — over the duration (200 ms by
 * default), driven by the animation clock. Nothing is answered later: the
 * animation ends on its own, and the reply is the ACK that it started. The
 * progress comes from the clock, so a scenario that pins it lands on the frame it
 * asks for.
 *
 * With no arguments it reports what is animating right now. That is the only
 * visible difference between "the animation ended" and "the program returns the
 * frame unchanged at progress 1": a scenario that only compared captures could
 * not tell them apart.
 */
/* The open (or close) animation of one window, the program the renderer runs on
 * its group node. The command asks for it with a clock, and the WM asks for it
 * when `animations` is on and a window maps. */
void client_start_animation(struct wm *wm, struct client *client,
		bool closing, int duration_ms) {
	client->animation_running = true;
	client->animation_closing = closing;
	client->animation_start_ms = animation_now(wm);
	client->animation_duration_ms = duration_ms;

	// One slot at a time, and the window is in the scene again: an open after a
	// close is a window that faded out and comes back, not two fades at once.
	wlr_scene_node_set_animation(&client->group->node, FX_SLOT_WINDOWS_IN, NULL,
		NULL);
	wlr_scene_node_set_animation(&client->group->node, FX_SLOT_WINDOWS_OUT, NULL,
		NULL);
	wlr_scene_node_set_enabled(&client->group->node, true);
	client->mapped = true;

	// The slot is set now, at progress 0, so the first frame after this is the
	// start of the animation and not the window it will become.
	struct fx_animation_parameters parameters = {0};
	animation_set_slot(wm, &client->group->node, closing, &parameters);
}
