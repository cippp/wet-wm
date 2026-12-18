/*
 * The effects, built on the window's own node: the border that says who has
 * the focus, the shadow, the blur of the backdrop, the rounded corners — and the
 * boxes they are built from.
 */
#include "wm.h"
#include "bar.h"
#include "infobar.h"

/* The focused ring's plain colour, in the file's `#RRGGBB` order — the #005577
 * dwl's test configuration starts from. A file that asks for a gradient paints
 * the ring with its first stop instead (see `wm_border_focus()`), and the bar
 * over the window is painted with the same one, so the two cannot drift apart. */
#define BORDER_FOCUSED 0xff005478

static float frame_alpha(struct client *client);
static void frame_colour(struct client *client, uint32_t colour,
		float out[4]);
// The backdrop defaults to #00ff00 (see struct background for the pattern a
// scenario can ask for instead). The shadow is blue by default, like dwl's test
// configuration, for the reason it is blue there: over a green background only
// the blue channel says where the shadow is, and a scenario written for one
// compositor can assert its numbers on the other. `shadow_color` is the key that
// names another colour.

/* The radii a window's buffers are given: the corners of the window's own box,
 * and only those. Every buffer of the tree used to get all four, which rounds
 * the corners of a subsurface that sits *inside* the window — a notch of the
 * parent at the corner of a video or a toolbar, which is a shape the client did
 * not ask for. The radius belongs to the window's outer edge, and a buffer takes
 * a corner's radius only when it reaches both edges of that corner; the other
 * way round, a client that draws its title bar in a subsurface above its buffer
 * has the window's top corners in the subsurface, where they belong, and the
 * buffer under it is square there.
 *
 * `box` is in the coordinates of the tree being walked, which for a window is
 * its surface's: the xdg geometry, whose origin is where the window starts. */
struct corner_source {
	struct fx_corner_radii radii;
	struct wlr_box box;
};

static void set_all_corner_radii(struct wlr_scene_buffer *buffer, int sx, int sy,
		void *data) {
	wlr_scene_buffer_set_corner_radii(buffer,
		*(const struct fx_corner_radii *)data);
}

void set_corner_radii(struct wlr_scene_buffer *buffer, int sx, int sy,
		void *data) {
	const struct corner_source *source = data;
	int width = buffer->dst_width > 0 ? buffer->dst_width
		: buffer->buffer != NULL ? buffer->buffer->width : 0;
	int height = buffer->dst_height > 0 ? buffer->dst_height
		: buffer->buffer != NULL ? buffer->buffer->height : 0;
	if (width <= 0 || height <= 0) {
		// Nothing to place: the radii are the window's, as they always were
		wlr_scene_buffer_set_corner_radii(buffer, source->radii);
		return;
	}
	const struct wlr_box *box = &source->box;
	bool left = sx <= box->x;
	bool right = sx + width >= box->x + box->width;
	bool top = sy <= box->y;
	bool bottom = sy + height >= box->y + box->height;
	wlr_scene_buffer_set_corner_radii(buffer, corner_radii_new(
		top && left ? source->radii.top_left : 0,
		top && right ? source->radii.top_right : 0,
		bottom && right ? source->radii.bottom_right : 0,
		bottom && left ? source->radii.bottom_left : 0));
}

/* The radii for every buffer of one tree, and the box the radii belong to */
static void apply_corner_radii(struct wlr_scene_tree *tree, struct wlr_box box,
		struct fx_corner_radii radii) {
	struct corner_source source = { .radii = radii, .box = box };
	wlr_scene_node_for_each_buffer(&tree->node, set_corner_radii, &source);
}

/* A window at less than full strength: every buffer of its surface's tree is
 * drawn with that alpha, which is what `opacity` asks for and what the scene
 * blends. The popups in the same tree come along, or a menu over a translucent
 * window would be the one opaque thing in it */
static void set_opacity(struct wlr_scene_buffer *buffer, int sx, int sy,
		void *data) {
	wlr_scene_buffer_set_opacity(buffer, *(const float *)data);
}

/* Whether this window is one of the quiet ones: a mode is on and it is not the
 * window in use. The two modes differ only in what is drawn under it — see
 * `client_opacity_target()` and the black card `client_apply_effects()` puts
 * behind a window in the theater */
static bool client_quiet(struct client *client) {
	struct wm *wm = client->wm;
	return wm->opacity_mode != OPACITY_MODE_NONE
		&& client->id != wm->focused;
}

/* The strength this window should be drawn at: `opacity`, unless a mode is on
 * and the window is not the one in use — then the mode's own number.
 *
 * In `transparency` that alpha is the whole effect: the window is blended with
 * the wallpaper. In `theater` the same alpha is over black, and the black is the
 * card `client_apply_effects()` draws behind the window: the window is quieter
 * and nothing behind it shows, which is what makes the focused one the lit one.
 * The bar, the ring and the blur are not part of this: they read the same answer
 * only when `opacity_effects` asks them to */
float client_opacity_target(struct client *client) {
	struct wm *wm = client->wm;
	if (client_quiet(client)) {
		if (wm->opacity_mode == OPACITY_MODE_THEATER) {
			return (float)wm->theater_focus / 100.0f;
		}
		return (float)wm->opacity_unfocused / 100.0f;
	}
	return (float)wm->opacity / 100.0f;
}

/* The value the buffers carry: `client_opacity()`'s ramp, or the target once it
 * has arrived. The popups in the same tree come along, or a menu over a quiet
 * window would be the one loud thing on screen */
void client_opacity_apply(struct client *client) {
	float opacity = client->opacity;
	wlr_scene_node_for_each_buffer(&client->scene_tree->node, set_opacity,
		&opacity);
}

/* The colour filter of one buffer: the three knobs are the whole of it, and a
 * filter of all ones is the identity the shader skips */
static void set_color_filter(struct wlr_scene_buffer *buffer, int sx, int sy,
		void *data) {
	wlr_scene_buffer_set_color_filter(buffer, data);
}

void client_filter_apply(struct client *client) {
	struct wm *wm = client->wm;
	struct fx_color_filter filter = client->id == wm->focused
		? FX_COLOR_FILTER_NONE : wm->filter_unfocused;
	wlr_scene_node_for_each_buffer(&client->scene_tree->node, set_color_filter,
		&filter);
}

/* The card under a quiet window, on or off. The mode says whether there is one
 * at all, the focus says which windows it is under, and both of them move
 * without the effects being rebuilt — so every place that changes either one
 * calls this, and a window that gains the focus is lit again in the same pass */
void client_dim_apply(struct client *client) {
	if (client->dim == NULL) {
		return;
	}
	bool on = client->wm->opacity_mode == OPACITY_MODE_THEATER
		&& client_quiet(client);
	wlr_scene_node_set_enabled(&client->dim->node, on);
}

bool corner_radii_is_empty(struct fx_corner_radii radii) {
	return radii.top_left == 0 && radii.top_right == 0 &&
		radii.bottom_right == 0 && radii.bottom_left == 0;
}

/* The frame's radii are the window's, one border width further out, so the ring
 * has the same width around every arc. */
struct fx_corner_radii corner_radii_grow(struct fx_corner_radii radii,
		int grow) {
	return corner_radii_new(radii.top_left + grow, radii.top_right + grow,
		radii.bottom_right + grow, radii.bottom_left + grow);
}

/* Destroys the effect nodes of a client. "The effect is off" means the nodes are
 * gone, not that they draw nothing: an invisible blur still sits in the render
 * list and still blocks direct scanout. */
void client_clear_border(struct client *client) {
	for (int i = 0; i < client->border_count; i++) {
		if (client->border[i] != NULL) {
			wlr_scene_node_destroy(&client->border[i]->node);
			client->border[i] = NULL;
		}
	}
	client->border_count = 0;
}

void client_clear_effects(struct client *client) {
	// Nothing below can be moved in place any more: what the nodes were made for
	// is no longer what is there
	client->frame_shape.valid = false;
	client_clear_border(client);
	// The bar goes with the rest of the decorations: it is rebuilt from the box
	// the window has now, and a bar left behind would be a bar of the old size
	if (client->titlebar != NULL) {
		wlr_scene_node_destroy(&client->titlebar->node);
		client->titlebar = NULL;
	}
	for (int i = 0; i < TITLEBAR_BUTTONS; i++) {
		if (client->titlebar_button[i] != NULL) {
			wlr_scene_node_destroy(&client->titlebar_button[i]->node);
			client->titlebar_button[i] = NULL;
		}
	}
	if (client->titlebar_icon_slot != NULL) {
		wlr_scene_node_destroy(&client->titlebar_icon_slot->node);
		client->titlebar_icon_slot = NULL;
	}
	if (client->titlebar_icon_node != NULL) {
		wlr_scene_node_destroy(&client->titlebar_icon_node->node);
		client->titlebar_icon_node = NULL;
	}
	if (client->titlebar_text_node != NULL) {
		wlr_scene_node_destroy(&client->titlebar_text_node->node);
		client->titlebar_text_node = NULL;
	}
	// The sweep's node goes with the bar it was made for. The sweep itself is
	// not the node's: a window that is moved or resized while its bar is lit
	// keeps the light running, on the bar it is rebuilt with
	if (client->titlebar_sweep != NULL) {
		wlr_scene_node_destroy(&client->titlebar_sweep->node);
		client->titlebar_sweep = NULL;
	}
	client->titlebar_title_width = 0;
	if (client->blur != NULL) {
		wlr_scene_node_destroy(&client->blur->node);
		client->blur = NULL;
	}
	if (client->shadow != NULL) {
		wlr_scene_node_destroy(&client->shadow->node);
		client->shadow = NULL;
	}
	if (client->glow != NULL) {
		wlr_scene_node_destroy(&client->glow->node);
		client->glow = NULL;
	}
	if (client->dim != NULL) {
		wlr_scene_node_destroy(&client->dim->node);
		client->dim = NULL;
	}
}

/* One channel of a 0xRRGGBB colour as the renderer wants it: linear-ish 0..1,
 * alpha 1 so the premultiplied value is the colour itself */
static float color_channel(uint32_t color, int shift) {
	return (float)((color >> shift) & 0xff) / 255.0f;
}

/* A colour as the scene wants it: 0xAARRGGBB in, premultiplied floats out. The
 * alpha is the file's `#RRGGBBAA` last two digits (0xff when it named six), and
 * the scene blends premultiplied, so the channels are scaled by it here — a
 * colour that is only transparent in its alpha byte would be added over what is
 * under it, brightening instead of fading. */
void color_rgba(uint32_t color, float out[4]) {
	float alpha = color_channel(color, 24);
	out[0] = color_channel(color, 16) * alpha;
	out[1] = color_channel(color, 8) * alpha;
	out[2] = color_channel(color, 0) * alpha;
	out[3] = alpha;
}

/* Whether the window is a float as the decorations see it: the layout's reorder
 * drag lifts a tiled window out for the length of the gesture and draws it like
 * a float, but it is not one — the release puts it back into the tiling order.
 * `shadow_tiled` is the line that decides whether it has a shadow, so a shadow
 * that appeared on the press and left on the drop was the window changing
 * places with itself. The bar asks the same question of `reordering` in
 * client_titlebar() and answers it the same way. */
static bool client_float_drawn(struct client *client) {
	return client->floating && !client->reordering;
}

/* A window's glow is on when the config asks for a colour and a range */
static bool client_glow_active(struct wm *wm) {
	return wm->glow > 0 && wm->glow_range > 0.0f && wm->glow_power > 0.0f
		&& (wm->glow_color >> 24) != 0;
}

static int client_glow_range(struct wm *wm) {
	return (int)(wm->glow_range + 0.5f);
}

/* The shadow a window has: `shadow_color`, or `shadow_focus_color` while it is
 * the window in use. The focus moves often, so this is a setter on the node that
 * already exists rather than a rebuild. The glow is painted here too: it
 * follows the window's strength and the config's `glow` percentage. */
static void client_paint_shadow(struct client *client) {
	struct wm *wm = client->wm;
	if (client->shadow != NULL) {
		uint32_t color = client->id == wm->focused
			? wm->shadow_focus_color : wm->shadow_color;
		float rgba[4];
		frame_colour(client, color, rgba);
		wlr_scene_shadow_set_color(client->shadow, rgba);
	}
	if (client->glow != NULL) {
		float rgba[4];
		frame_colour(client, wm->glow_color, rgba);
		rgba[3] *= (float)wm->glow / 100.0f;
		wlr_scene_shadow_set_color(client->glow, rgba);
	}
}

/* The colour of a focused frame: the gradient's first stop when the file asks
 * for a gradient, and the plain focus colour otherwise. This is the one place
 * that decides it, and the bar over the window paints with it too */
uint32_t wm_border_focus(struct wm *wm) {
	return wm->gradient ? wm->gradient_from : BORDER_FOCUSED;
}

/* The colour a frame is drawn with while the focus moves: `colour` is the one it
 * is heading for — the focus colour, or a stop of the gradient — and the
 * unfocused ring is what it is leaving, so the frame is `strength` of the one
 * over the other. The mix is of the two straight colours, before the alpha the
 * window's strength asks for, and it is nothing of the window: a frame of the
 * ramp is four rects and a bar told a new colour, which is what makes this the
 * cheap animation (no node built, no buffer walked) */
uint32_t client_focus_colour(struct client *client, uint32_t colour) {
	const float strength = client->focus_strength;
	if (strength >= 1.0f) {
		return colour;
	}
	const uint32_t unfocused = client->wm->border_unfocused;
	if (strength <= 0.0f) {
		return unfocused;
	}
	uint32_t mixed = 0;
	for (int shift = 24; shift >= 0; shift -= 8) {
		const float from = color_channel(unfocused, shift);
		const float to = color_channel(colour, shift);
		const float value = from + (to - from) * strength;
		mixed |= ((uint32_t)(value * 255.0f + 0.5f)) << shift;
	}
	return mixed;
}

/* The colour of the sweep's line: the focus colour with every channel lifted
 * towards white, so the front reads on a dark ring without being a white bar. The
 * alpha is kept, so it follows the window's strength like the rest of the frame */
static uint32_t focus_line_colour(uint32_t colour) {
	uint32_t out = colour & 0xff000000;
	for (int shift = 16; shift >= 0; shift -= 8) {
		const int channel = (int)((colour >> shift) & 0xff);
		const int lifted = channel + (int)((255 - channel) * FOCUS_SWEEP_LIGHT);
		out |= (uint32_t)(lifted > 255 ? 255 : lifted) << shift;
	}
	return out;
}

/* How much of the ring, the bar and the shadow is drawn: a window at less than
 * full strength takes them with it when `opacity_effects` asks for that, and
 * leaves them opaque otherwise. The strength is the window's own target and not
 * the file's number, so the theater mode dims the frame of a window it dims */
static float frame_alpha(struct client *client) {
	return client->wm->opacity_effects ? client_opacity_target(client) : 1.0f;
}

/* A frame colour in the scene's terms: the alpha the window's strength asks for,
 * and the channels already scaled by it, because the scene blends premultiplied
 * — an alpha on its own would add the full colour and brighten what is under it */
static void frame_colour(struct client *client, uint32_t colour, float out[4]) {
	color_rgba(colour, out);
	float alpha = frame_alpha(client);
	for (int i = 0; i < 3; i++) {
		out[i] *= alpha;
	}
	out[3] *= alpha;
}

/* The gradient of a frame, measured against the window's box and not against the
 * rect that draws a piece of it: the four opaque strips, the rounded ring and the
 * bar above them all get the same range, so the ring reads as one gradient all
 * the way round and the bar continues it upwards instead of starting a gradient
 * of its own (which is the seam a bar with a range of its own would show at the
 * corners). A strip that lies outside the range (the top one above the window,
 * say) gets the stop the range's end has, which is the colour that side of the
 * ring should be. */
static void frame_set_gradient(struct client *client,
		struct wlr_scene_rect *rect) {
	struct wm *wm = client->wm;
	float alpha = frame_alpha(client);
	// Both stops move towards the unfocused colour together, so a gradient that
	// is fading out fades as one ring and not as two colours meeting
	const uint32_t from = client_focus_colour(client, wm->gradient_from);
	const uint32_t to = client_focus_colour(client, wm->gradient_to);
	const float colors[8] = {
		color_channel(from, 16) * alpha,
		color_channel(from, 8) * alpha,
		color_channel(from, 0) * alpha, alpha,
		color_channel(to, 16) * alpha,
		color_channel(to, 8) * alpha,
		color_channel(to, 0) * alpha, alpha,
	};
	struct wlr_box box = client->effect_box;
	struct fx_gradient gradient = {
		.kind = FX_GRADIENT_LINEAR,
		.angle = wm->gradient_angle,
		.range = {
			.x = box.x - (int)rect->node.x,
			.y = box.y - (int)rect->node.y,
			.width = box.width,
			.height = box.height,
		},
		.origin = { 0.5f, 0.5f },
		.blend = true,
		.colors_size = 2,
		.colors = colors,
	};
	wlr_scene_rect_set_gradient(rect, &gradient);
}

/* The sweep: the frame is two colours with a front between them, and the front
 * stands where the walk has got to (`client->focus_progress`). What is left of it
 * is the colour the window is walking to — the focus colour for the one that
 * takes the focus, the unfocused ring for the one that gives it up — and what is
 * ahead of it is the one it is leaving.
 *
 * The front is a gradient whose *range* is the band and nothing more: to the left
 * of the range the first stop, to the right the last, and a few pixels of blend
 * between them. A rect that the band does not reach gets one stop or the other
 * and is a solid colour, which is what makes this a wipe and not a gradient
 * across the window. The middle stop is the same two colours lightened, so the
 * front reads as a line without being white.
 *
 * A configured `gradient` is not drawn while the sweep runs: two gradients on one
 * rect is one too many, and the ramp is over in `animations[focus]` ms anyway. */
static void frame_set_sweep(struct client *client,
		struct wlr_scene_rect *rect) {
	struct wm *wm = client->wm;
	const bool gaining = client->focus_to > 0.5f;
	const uint32_t ahead = gaining ? wm_border_focus(wm) : wm->border_unfocused;
	const uint32_t behind = gaining ? wm->border_unfocused
		: wm_border_focus(wm);
	const uint32_t line = focus_line_colour(wm_border_focus(wm));

	const float alpha = frame_alpha(client);
	const float colours[12] = {
		color_channel(ahead, 16) * alpha, color_channel(ahead, 8) * alpha,
		color_channel(ahead, 0) * alpha, alpha,
		color_channel(line, 16) * alpha, color_channel(line, 8) * alpha,
		color_channel(line, 0) * alpha, alpha,
		color_channel(behind, 16) * alpha, color_channel(behind, 8) * alpha,
		color_channel(behind, 0) * alpha, alpha,
	};

	// The front in the frame's own coordinates (`effect_box` is the box the frame
	// is built around), from off the left edge to off the right one, so the first
	// frame is the whole of the old colour and the last the whole of the new
	int width = client->effect_box.width;
	float front = -(float)FOCUS_SWEEP_WIDTH / 2.0f
		+ client->focus_progress * (float)(width + FOCUS_SWEEP_WIDTH);
	struct wlr_box range = {
		.x = (int)front - (int)rect->node.x - FOCUS_SWEEP_WIDTH / 2,
		.y = (int)client->effect_box.y - (int)rect->node.y,
		.width = FOCUS_SWEEP_WIDTH,
		.height = client->effect_box.height,
	};
	struct fx_gradient gradient = {
		.kind = FX_GRADIENT_LINEAR,
		.angle = 90,
		.range = range,
		.origin = { 0.5f, 0.5f },
		.blend = true,
		.colors_size = 3,
		.colors = colours,
	};
	wlr_scene_rect_set_gradient(rect, &gradient);
}

/* The bar is painted with the ring's colour and, when there is one, the ring's
 * gradient against the ring's own range: the window's box grown by the bar, so the
 * colour runs from the top of the bar down the sides with no seam where they
 * meet. A gradient measured against the bar alone would restart at its top */
void client_paint_titlebar(struct client *client) {
	if (client->titlebar == NULL) {
		return;
	}
	struct wm *wm = client->wm;
	if (client->focus_running && wm->focus_transition == FOCUS_SWEEP) {
		frame_set_sweep(client, client->titlebar);
		return;
	}
	if (wm->gradient) {
		frame_set_gradient(client, client->titlebar);
		return;
	}
	float colour[4];
	frame_colour(client, client_focus_colour(client, wm_border_focus(wm)),
		colour);
	wlr_scene_rect_set_color(client->titlebar, colour);
}

/* The border of the focused window as a gradient of two stops, when the config
 * asks for one; a window with no focus keeps a solid ring. The bar above the
 * window is the same frame, so it is painted here too, with the same colour and
 * range.
 *
 * What the focus is, exactly, is `client_focus_colour()`: it mixes the frame
 * towards the unfocused ring by `client->focus_strength`, which is 1 for the
 * window that has the focus, 0 for the others and somewhere in between while one
 * hands it to another. That is why the paint below asks for the *focused* colour
 * and not the one this window should show: a window that is losing the focus is
 * still painted with the colour it is leaving, and the strength is what takes it
 * down, frame by frame. A window that is not focused and was not a moment ago has
 * 0 there, so the unfocused ring is what it gets, as before. */
void client_paint_border(struct client *client) {
	struct wm *wm = client->wm;
	if (client->focus_running && wm->focus_transition == FOCUS_SWEEP) {
		for (int i = 0; i < client->border_count; i++) {
			frame_set_sweep(client, client->border[i]);
		}
	} else if (wm->gradient) {
		for (int i = 0; i < client->border_count; i++) {
			frame_set_gradient(client, client->border[i]);
		}
	} else {
		float colour[4];
		frame_colour(client, client_focus_colour(client, wm_border_focus(wm)),
			colour);
		for (int i = 0; i < client->border_count; i++) {
			wlr_scene_rect_set_color(client->border[i], colour);
		}
	}
	client_paint_titlebar(client);
}

/* The border is the only feedback the focus has, so it is redrawn from the
 * focused id every time it might have changed. */
void client_apply_focus(struct client *client) {
	// The ring's colour moves to the window that has the focus and away from the
	// one that lost it; the paint right after it is the first frame of that move
	client_focus_animation(client);
	client_paint_border(client);
	client_paint_shadow(client);
	client_titlebar_focus(client);
	// The window's strength is the focus's too, in the theater mode: the ramp
	// starts here, and the frame that it moves is not the ring but the buffers
	client_opacity_focus(client);
	// The colour filter is the focus's, and it is not a ramp: a window either is
	// the quiet one or it is not, so it is written here rather than walked
	client_filter_apply(client);
	// X11 wants to be told, even though the keys do not depend on it: the seat
	// hands them to the surface and Xwayland routes them to the X window it has
	// told X is focused, so typing works without this — what does not is the
	// window knowing (FocusIn, _NET_ACTIVE_WINDOW), which is what an X11 client
	// draws its "I am focused" state from. Measured: an xterm types into its pty
	// with this line removed, which is why the scenario does not test it
	if (client->x11 != NULL) {
		wlr_xwayland_surface_activate(client->x11,
			client->wm->focused == client->id);
	}
	// The bar's entry says which window is in use (foreign-toplevel-management),
	// and this is the one place the focus changes; the setter is a no-op when
	// the bit is already what it asks for
	foreign_toplevel_update(client);
	// The stack itself is `restack()`: it is one pass over every window, and
	// this one is called once per window
}

/* The order the windows are drawn in, bottom to top: the tiled ones, the
 * floating ones when `float_ontop` asks for it, then a fullscreen window above
 * everything. Within a class the focus order decides, the window in use last, so
 * the window you are working in is not covered by one you are not — and a
 * floating window over a tiled one is what `float_ontop` is for: a dialog or a
 * video that loses the focus stays where it can be seen instead of sliding under
 * the tiling.
 *
 * A fullscreen window stays above its workspace even without the focus:
 * covering the screen is the point of it, and a Super+Tab that raised another
 * window over it would make the state a lie. */
void restack(struct wm *wm) {
	struct wlr_scene_node *top_window = NULL;
	for (int layer = 0; layer <= 2; layer++) {
		struct client *client;
		wl_list_for_each_reverse(client, &wm->focus_order, focus_link) {
			// A window waiting for the title its rules ask about is drawn as a
			// float, and stacks as one with `float_ontop`
			int own = client->state == WINDOW_FULLSCREEN ? 2
				: ((client->floating || client->rules_wait)
					&& wm->float_ontop ? 1 : 0);
			if (own != layer || !client_visible(wm, client)) {
				continue;
			}
			wlr_scene_node_raise_to_top(&client->group->node);
			top_window = &client->group->node;
		}
	}
	// A window that closed is a copy fading over the windows it covered. It
	// was created after the closed window, so it starts above them, but the
	// pass above raises every surviving window over it: the fade would run
	// behind the window that took the focus, and a slot on a node below an
	// opaque one is clipped away (see scene_node_get_visible_region()). Put the
	// copies just above the window stack and below the plates, where the window
	// they copy stood.
	if (top_window != NULL) {
		struct fading_window *fading;
		wl_list_for_each(fading, &wm->fading, link) {
			wlr_scene_node_place_above(fading->node, top_window);
			top_window = fading->node;
		}
	}
	// The vignette is the screen's: above every window the restack just raised,
	// and under the plates below. A frame that renders between this pass and the
	// arrange() that follows would otherwise show the effect gone (or, with the
	// rect on top, a screen no click could reach)
	vignette_raise(wm);
	// The bar is not a client and is not in the focus order: it is above
	// whatever a client does, and a restack in progress can put a window over
	// it without knowing it is there
	bar_raise(wm);
	infobar_raise(wm);
	// ...and the lock, when there is one, is above all of it: its tree is the
	// last child, and every raise above took a window or a plate over it
	lock_raise(wm);
}

/* The box a window occupies, in the surface's own coordinates.
 *
 * It is the xdg window geometry, not the surface: a client that draws its own
 * frame (there is no xdg-decoration here, so every client does) puts the title
 * bar and the frame in subsurfaces that hang outside the toplevel's buffer, and
 * says so with a window geometry larger than the surface and starting above it.
 * foot, for one, commits 700x462 and declares (0, -26, 700, 488). The frame
 * around the *surface* is then a frame around three quarters of the window: the
 * title bar sticks out at the top and the client's own bottom bar at the
 * bottom. wlroots keeps this intersection for us (update_geometry() in
 * types/xdg_shell/wlr_xdg_surface.c), and it falls back to the surface extents
 * for a client that never sets a geometry — which is every test client. */
struct wlr_box client_box(struct client *client) {
	if (client->x11 != NULL) {
		// An X11 window has no window geometry of its own: the box is the
		// surface, and the frame around it is this WM's
		struct wlr_surface *x11_surface = client->x11->surface;
		return (struct wlr_box){ .width = x11_surface->current.width,
			.height = x11_surface->current.height };
	}

	struct wlr_xdg_surface *xdg = client->toplevel->base;
	if (!wlr_box_empty(&xdg->geometry)) {
		return xdg->geometry;
	}
	struct wlr_surface *surface = xdg->surface;
	return (struct wlr_box){ .width = surface->current.width,
		.height = surface->current.height };
}

/* The area the frame goes around: everything the client paints, not only the box
 * it calls its window.
 *
 * A client-side decoration is a title bar in subsurfaces (foot puts them above
 * its surface, outside the window) or a shadow drawn in the surface around the
 * window (GTK does that, and rounds the window's corners as well). The frame
 * around the *box* then lands inside the client's own frame: over the title bar,
 * or inside the shadow where the client's rounded corner leaves a wedge of
 * wallpaper between the arc and our square corner. Around the extents the frame
 * touches none of that — the title bar is outside it, and the wedge is filled by
 * the client's own shadow, so the rounded corner reads as deliberate.
 *
 * The coordinates are the group's, which start at the box: the extents are in
 * surface coordinates, and the surface tree sits at (-geometry.x, -geometry.y)
 * (scene_xdg_surface_update_position()). */
struct wlr_box client_frame_box(struct client *client) {
	struct wlr_box frame = client_box(client);
	frame.x = 0;
	frame.y = 0;

	// On its way to a new box the window is drawn in the one the slide is at: the
	// surface answers the configure when it can, and a frame built around the old
	// buffer would be left behind by the slide — the ring around the tile the
	// window has already left
	if (client->anim.running) {
		return (struct wlr_box){ .width = client->anim.shown.width,
			.height = client->anim.shown.height };
	}

	// An X11 window draws in one surface and has no extents to hang outside it:
	// its frame is its box, and `extents` below would be the same box again
	if (client->x11 != NULL) {
		return frame;
	}

	struct wlr_xdg_surface *xdg = client->toplevel->base;

	// `frame = geometry` is the other half of the same question, and it is the
	// client's answer that differs: a toolkit insets its window inside a surface
	// carrying a CSD shadow (GTK), and there the extents *are* the shadow — the
	// ring around them sits a shadow's width off the content, with the backdrop
	// showing in between (docs/wet-wm.md, the CSD measurement). The ring on the
	// window is then the window the client says it is, and its shadow spills
	// outside it. A client that puts its title bar outside its buffer (foot) is
	// the other way round, which is why `extents` is the default
	struct wlr_box extents;
	wlr_surface_get_extents(xdg->surface, &extents);
	if (client->wm->frame == FRAME_GEOMETRY) {
		extents = (struct wlr_box){0};
	}
	if (!wlr_box_empty(&extents)) {
		extents.x -= xdg->geometry.x;
		extents.y -= xdg->geometry.y;

		int left = frame.x < extents.x ? frame.x : extents.x;
		int top = frame.y < extents.y ? frame.y : extents.y;
		int right = frame.x + frame.width > extents.x + extents.width
			? frame.x + frame.width : extents.x + extents.width;
		int bottom = frame.y + frame.height > extents.y + extents.height
			? frame.y + frame.height : extents.y + extents.height;
		frame = (struct wlr_box){ .x = left, .y = top, .width = right - left,
			.height = bottom - top };
	}

	// The frame is the box the layout gave, even when the client drew something
	// smaller: foot rounds a window down to its own cell grid and lands up to a
	// cell short, and a frame built around what it drew leaves that difference
	// outside the border, where an 8px gap reads as 17px of wallpaper and the
	// column looks misaligned. Inside the border it is the same leftover dwl
	// has, and the tiles stay where the layout put them. A floating window is
	// given no box by anyone, so there its own size is the frame.
	if (!client->floating && !wlr_box_empty(&client->asked)) {
		if (frame.width < client->asked.width) {
			frame.width = client->asked.width;
		}
		if (frame.height < client->asked.height) {
			frame.height = client->asked.height;
		}
	}
	return frame;
}

/* The corners of the window's buffers, and nothing else: the radii the current
 * state and the config ask for, given to the buffers that reach the window's
 * edges. A commit can change that without changing the window's box — a client's
 * first buffer arrives after the map, a subsurface appears, `--geometry` moves
 * the box inside the surface — so this also runs on every commit of a mapped
 * window, where it costs a walk and, unless the corners changed, no damage. */
/* The blur a client asked for through ext-background-effect-v1 is the scene's
 * node (F3), but its shape and its backdrop are the window's: the same rounded
 * corners the window has, and the same cached backdrop the WM's own blur uses.
 * A square sheet under a rounded window is blur leaking through the corners. */
struct protocol_blur_style {
	struct fx_corner_radii radii;
	bool set_radii;
	bool cache;
	bool set_cache;
};

static void protocol_blur_style_buffer(struct wlr_scene_buffer *buffer, int sx,
		int sy, void *data) {
	const struct protocol_blur_style *style = data;
	struct wlr_scene_surface *surface =
		wlr_scene_surface_try_from_buffer(buffer);
	if (surface == NULL) {
		return;
	}
	struct wlr_scene_blur *blur =
		wlr_scene_surface_get_background_effect(surface);
	if (blur == NULL) {
		return;
	}
	if (style->set_radii) {
		wlr_scene_blur_set_corner_radii(blur, style->radii);
	}
	if (style->set_cache) {
		wlr_scene_blur_set_should_only_blur_bottom_layer(blur,
			style->cache);
	}
}

static void client_apply_protocol_blur_style(struct client *client,
		struct fx_corner_radii radii, bool set_radii) {
	if (client == NULL || client->scene_tree == NULL) {
		return;
	}
	struct protocol_blur_style style = {
		.radii = radii,
		.set_radii = set_radii,
		.cache = client->wm->blur_cache,
		.set_cache = true,
	};
	wlr_scene_node_for_each_buffer(&client->scene_tree->node,
		protocol_blur_style_buffer, &style);
}

void client_apply_corner_radii(struct client *client) {
	struct wm *wm = client->wm;
	struct fx_corner_radii radii = client->state == WINDOW_NORMAL
		&& client_decorated(client) ? wm->corner_radii
		: (struct fx_corner_radii){0};
	// The window's box in the tree's coordinates: the walk starts at the surface
	// tree, whose own node sits at (-geometry.x, -geometry.y) (see
	// scene_xdg_surface_update_position()), so the box always begins at the
	// tree's origin and is as big as the window geometry — the buffers inside
	// land where the window is, title bar in a subsurface above it included
	// An X11 window has no xdg toplevel: its surface is the whole window
	struct wlr_box box = {0};
	if (client->toplevel != NULL) {
		box = client->toplevel->base->geometry;
	}
	struct wlr_surface *surface = client_surface(client);
	if (box.width <= 0 || box.height <= 0) {
		box = (struct wlr_box){ .width = surface->current.width,
			.height = surface->current.height };
	}
	box.x = box.y = 0;
	// A window with a bar is not round at the top, because that edge of the
	// surface is not the window's edge: the bar covers it, and it is a node of
	// the group, above this tree. Left in, the body rounded its own top corners
	// under a straight bar and the wallpaper showed through the notch, on both
	// ends of the bar. The box grows up by the bar so no buffer in the tree
	// reaches its top edge — the bar shorter than the radius is the one case
	// this does not answer, there the outer arc runs over both (TODO.md)
	int title = client_titlebar(client);
	if (title > 0) {
		box.y = -title;
		box.height += title;
	}
	apply_corner_radii(client->scene_tree, box, radii);
	// The protocol blur is rounded like the window's body: the top corners are
	// square when a bar covers that edge, the same rule client->blur follows
	struct fx_corner_radii blur_radii = radii;
	if (title > 0) {
		blur_radii.top_left = blur_radii.top_right = 0;
	}
	client_apply_protocol_blur_style(client, blur_radii, true);
}

static struct frame_shape frame_shape_of(struct client *client);

void client_apply_effects(struct client *client) {
	struct wm *wm = client->wm;
	struct wlr_surface *surface = client_surface(client);
	// The group is where the window box starts, not the surface: the scene puts
	// the surface's own tree at (-geometry.x, -geometry.y) (see
	// scene_xdg_surface_update_position() in types/scene/xdg_shell.c), so a node
	// at (0,0) in the group is the window's top-left, title bar included. The
	// frame may reach outside that box, which is why every node below is placed
	// at the frame's own corner.
	struct wlr_box box = client_frame_box(client);
	// The bar is drawn above the window's box and is not part of it: the frame
	// the shadow and the ring go around grows up by the bar, while the surface
	// keeps the place and size the layout gave it
	int title = client_titlebar(client);
	int surface_x = box.x;
	int surface_y = box.y;
	int surface_width = box.width;
	int surface_height = box.height;
	box.y -= title;
	box.height += title;
	int width = box.width;
	int height = box.height;
	// A fullscreen window is the screen: no frame, and no rounded corners either
	// — an arc at the screen's edge is a piece of desktop showing through it.
	// With `smart_border` the same goes for the only tiled window on an output:
	// it is the desktop
	bool decorated = client_decorated(client);
	struct fx_corner_radii radii = client->state == WINDOW_NORMAL
		&& decorated ? wm->corner_radii : (struct fx_corner_radii){0};
	// What the nodes below are built for, so that a later arrange() can tell
	// whether another window's arrival changed this one's frame
	client->decorated = decorated;

	client_clear_effects(client);
	if (width <= 0 || height <= 0) {
		return;
	}

	// The card the theater mode draws a quiet window over: black and opaque,
	// exactly the frame the window occupies. The window's own strength is then
	// over black instead of over the wallpaper — the same alpha as
	// `transparency` and a different picture, which is the whole difference
	// between the two modes. It is built with the mode on and switched by
	// `client_dim_apply()`, so a focus change costs nothing here
	if (wm->opacity_mode == OPACITY_MODE_THEATER) {
		float black[4] = { 0, 0, 0, 1 };
		// The ring is drawn outside the frame, and it is dimmed with the window:
		// a card the size of the frame would leave the ring blended with the
		// wallpaper, which is the one thing the theater says does not happen
		int border = decorated ? client_border(client) : 0;
		client->dim = wlr_scene_rect_create(client->group,
			width + 2 * border, height + 2 * border, black);
		if (client->dim != NULL) {
			// Below the window's own content and above the blur: a card under
			// what the window draws, not a plate over what is behind it
			wlr_scene_node_place_below(&client->dim->node,
				&client->scene_tree->node);
			wlr_scene_node_set_position(&client->dim->node,
				box.x - border, box.y - border);
			if (!corner_radii_is_empty(radii)) {
				wlr_scene_rect_set_corner_radii(client->dim,
					corner_radii_grow(radii, border));
			}
			client_dim_apply(client);
		}
	}

	bool shadowed = wm->shadow_tiled || client_float_drawn(client);
	if (client->state == WINDOW_NORMAL && decorated && shadowed
			&& wm->shadow_sigma > 0.0f) {
		// The node is the window grown by one sigma on each side and moved in by
		// one: the blur ramps down inside that ring, so the shadow is strongest
		// at the window and gone at the node's edge. dwl places its shadow the
		// same way, which is what lets one scenario's numbers mean something on
		// both.
		// The shadow rounds with the window's corners, per corner: a window with
		// one rounded corner has a shadow with one rounded corner
		int sigma = (int)(wm->shadow_sigma + 0.5f);
		float rgba[4];
		color_rgba(client->id == wm->focused
			? wm->shadow_focus_color : wm->shadow_color, rgba);
		client->shadow = wlr_scene_shadow_create(&wm->scene->tree,
			width + 2 * sigma, height + 2 * sigma, 0, wm->shadow_sigma,
			rgba);
		if (client->shadow != NULL) {
			wlr_scene_shadow_set_corner_radii(client->shadow, radii);
			// The window's own box is carved out of the node, as dwl carves it
			// (patches.c, update_client_decorations()): a shadow is the ring
			// around a window, not a plate under it. Without this the plate is
			// opaque behind a translucent window and hides the blur, which is
			// how a fully transparent window came out solid shadow-blue.
			wlr_scene_shadow_set_clipped_region(client->shadow,
				(struct clipped_region) {
					.area = { sigma, sigma, width, height },
					.corners = radii,
				});
			// It belongs to the window's group, behind everything else in it
			wlr_scene_node_reparent(&client->shadow->node, client->group);
			wlr_scene_node_set_position(&client->shadow->node,
				box.x - sigma, box.y - sigma);
		}
	}

	if (client->state == WINDOW_NORMAL && decorated && shadowed
			&& client_glow_active(wm) && client_glow_range(wm) > 0) {
		int range = client_glow_range(wm);
		float rgba[4];
		frame_colour(client, wm->glow_color, rgba);
		rgba[3] *= (float)wm->glow / 100.0f;
		client->glow = wlr_scene_shadow_create(&wm->scene->tree,
			width + 2 * range, height + 2 * range, 0, 0.0f, rgba);
		if (client->glow != NULL) {
			wlr_scene_shadow_set_corner_radii(client->glow, radii);
			wlr_scene_shadow_set_glow(client->glow, (float)range,
				wm->glow_power);
			wlr_scene_shadow_set_clipped_region(client->glow,
				(struct clipped_region) {
					.area = { range, range, width, height },
					.corners = radii,
				});
			wlr_scene_node_reparent(&client->glow->node, client->group);
			wlr_scene_node_set_position(&client->glow->node,
				box.x - range, box.y - range);
		}
	}

	if (client->state != WINDOW_FULLSCREEN && wm->blur_passes > 0
			&& wm->blur_radius > 0) {
		// ext-background-effect-v1 is wlroots' job now: a surface with an effect
		// object gets its blur node from the scene, the size and place of the
		// region the client committed, and this compositor draws nothing for it
		// (F3, types/scene/surface.c). The whole surface is the blur this WM
		// keeps for the surfaces that did not ask for one — every other scenario
		// draws a window like that.
		bool has_effect = wlr_ext_background_effect_v1_get_surface_state(surface)
			!= NULL;
		if (!has_effect) {
			client->blur = wlr_scene_blur_create(client->group,
				surface_width, surface_height);
			if (client->blur != NULL) {
				wlr_scene_node_set_position(&client->blur->node, surface_x,
					surface_y);
			}
		}
		if (client->blur != NULL) {
			// A translucent window has no blur of its own: the node is opaque by
			// nature, and behind a window at 60% it would be a sharp-edged sheet
			// of blurred backdrop in the middle of the pane. It is disabled rather
			// than destroyed because the focus moves back and forth — the node
			// exists for as long as the effect does, and only the drawing waits
			wlr_scene_node_set_enabled(&client->blur->node,
				client_opacity_target(client) >= 1.0f);
			// Below the shadow, as in dwl: a blur that sampled the shadow would
			// blur the window's own shadow into its backdrop
			wlr_scene_node_lower_to_bottom(&client->blur->node);
			// The corners are the window's, as they are for a popup's blur: a
			// square sheet of blurred backdrop under a rounded window is a
			// corner the window's own rounding does not cover. The top ones are
			// square when the bar covers that edge — the same rule the body's own
			// radii follow (see client_apply_corner_radii())
			struct fx_corner_radii blur_radii = radii;
			if (title > 0) {
				blur_radii.top_left = blur_radii.top_right = 0;
			}
			wlr_scene_blur_set_corner_radii(client->blur, blur_radii);
			// With the cache on, the window samples the cached backdrop; without
			// it, the scene below it, frame by frame
			wlr_scene_blur_set_should_only_blur_bottom_layer(client->blur,
				wm->blur_cache);
		}
	}

	// Above the blur (a frame that is part of the backdrop makes no sense) and
	// below the window, which is raised last. No frame at all when fullscreen, or
	// for the lone window `smart_border` leaves undecorated
	int border = client_border(client);
	// What the rects are made with; `client_apply_focus()` at the end of this
	// function paints them with the colour the focus and the config ask for
	float resting[4];
	color_rgba(wm->border_unfocused, resting);
	const float *border_color = resting;
	if (border > 0 && !corner_radii_is_empty(radii)) {
		// One rect the size of the window and its border, with the window's own
		// rounded rect cut out of it: the interior is a hole, not a plate, so a
		// translucent window does not show the border through itself. The outer
		// radius is the inner one plus the border width, so the ring keeps the
		// same width all the way round, corners included. dwl draws its rounded
		// border the same way (dwl/patches.c, update_client_decorations()).
		struct wlr_scene_rect *ring = wlr_scene_rect_create(client->group,
			width + 2 * border, height + 2 * border, border_color);
		if (ring != NULL) {
			wlr_scene_node_set_position(&ring->node,
				box.x - border, box.y - border);
			wlr_scene_rect_set_corner_radii(ring,
				corner_radii_grow(radii, border));
			// The hole is the window's box and not the bar's: the bar sits on top
			// of a plate of the ring's own colour, so the row where the two meet
			// has something to fall back on. Two nodes that abut are two sets of
			// antialiased edges, and a wobble puts their shared edge between two
			// pixel centres — the strip under the bar then showed the backdrop
			// (the float's row, TODO.md). Under an opaque bar the plate is
			// invisible: it is the colour the bar is, and the bar covers it.
			//
			// A translucent window keeps the hole it had: the ring's alpha is the
			// same as the bar's, and a plate under a bar at 50% would blend the
			// bar's own colour twice (0.5 becomes 0.75 over the backdrop), which
			// is a bar that is not the window's strength — `test/opacity.py`
			// reads that colour
			struct wlr_box hole = { border, border, width, height };
			if (title > 0 && frame_alpha(client) >= 1.0f) {
				hole.y = border + title;
				hole.height = height - title;
			}
			wlr_scene_rect_set_clipped_region(ring, (struct clipped_region) {
				.area = hole,
				.corners = radii,
			});
			client->border[client->border_count++] = ring;
		}
	} else if (border > 0) {
		const int strips[4][4] = {
			// x, y, width, height, relative to the window box
			{-border, -border, width + 2 * border, border},
			{-border, height, width + 2 * border, border},
			{-border, 0, border, height},
			{width, 0, border, height},
		};
		for (size_t i = 0; i < sizeof(strips) / sizeof(strips[0]); i++) {
			struct wlr_scene_rect *strip = wlr_scene_rect_create(client->group,
				strips[i][2], strips[i][3], border_color);
			if (strip == NULL) {
				continue;
			}
			wlr_scene_node_set_position(&strip->node, box.x + strips[i][0],
				box.y + strips[i][1]);
			client->border[client->border_count++] = strip;
		}
	}

	// The colour the focus and the config ask for, either way: solid, or the
	// gradient the range of each rect is measured against — which is the window's
	// box, so it is set before the frames are painted
	client->effect_box = box;
	client_paint_border(client);

	client_apply_corner_radii(client);
	client_opacity_apply(client);
	client_filter_apply(client);

	// The window is created before the effects, so it has to stay on top
	wlr_scene_node_raise_to_top(&client->scene_tree->node);
	// ...except the ring, when it is drawn *inside* the surface's own area. A
	// frame around the window geometry of a client that insets itself in a
	// surface carrying a CSD shadow sits on the surface's shadow, so with the
	// surface on top the ring would be hidden behind it (an opaque margin) or
	// tinted by it (a translucent one). The ring goes over the client, which is
	// what a frame is: the last thing drawn around the window
	if (wm->frame == FRAME_GEOMETRY) {
		for (int i = 0; i < client->border_count; i++) {
			wlr_scene_node_raise_to_top(&client->border[i]->node);
		}
	}

	// The bar last: it sits above the window and above its own ring, and it is
	// built from the box the frame has, so a resize rebuilds it
	client_titlebar_build(client);

	// What this frame was made for, for the box changes that come next
	client->frame_shape = frame_shape_of(client);
}

/* The decorations this window's box asks for right now, which is a question of
 * the config and the window's state and not of the box: a border width, a
 * radius, whether there is a bar, a shadow or a blur at all. Two calls that
 * answer the same made the same set of nodes, so the second box can be drawn by
 * moving the first set. */
static struct frame_shape frame_shape_of(struct client *client) {
	struct wm *wm = client->wm;
	struct wlr_surface *surface = client_surface(client);
	bool decorated = client_decorated(client);
	struct fx_corner_radii radii = client->state == WINDOW_NORMAL
		&& decorated ? wm->corner_radii : (struct fx_corner_radii){0};
	int border = client_border(client);
	bool shadowed = wm->shadow_tiled || client_float_drawn(client);
	return (struct frame_shape) {
		.valid = true,
		.border = border,
		.title = client_titlebar(client),
		.ring = border > 0 && !corner_radii_is_empty(radii),
		.shadow = client->state == WINDOW_NORMAL && decorated && shadowed
			&& wm->shadow_sigma > 0.0f,
		.glow = client->state == WINDOW_NORMAL && decorated && shadowed
			&& client_glow_active(wm) && client_glow_range(wm) > 0,
		// A surface with an effect object of its own gets its blur from the
		// scene, and this compositor draws nothing for it (F3)
		.blur = client->state != WINDOW_FULLSCREEN && wm->blur_passes > 0
			&& wm->blur_radius > 0
			&& wlr_ext_background_effect_v1_get_surface_state(surface) == NULL,
		.sigma = wm->shadow_sigma,
		.glow_range = wm->glow_range,
		.glow_power = wm->glow_power,
		.radii = radii,
	};
}

static bool frame_shape_is(struct frame_shape a, struct frame_shape b) {
	return a.border == b.border && a.title == b.title && a.ring == b.ring
		&& a.shadow == b.shadow && a.glow == b.glow && a.blur == b.blur
		&& a.sigma == b.sigma && a.glow_range == b.glow_range
		&& a.glow_power == b.glow_power
		&& a.radii.top_left == b.radii.top_left
		&& a.radii.top_right == b.radii.top_right
		&& a.radii.bottom_right == b.radii.bottom_right
		&& a.radii.bottom_left == b.radii.bottom_left;
}

/* The box moved or changed size and nothing about the decorations did: the same
 * nodes, the new box. The slide is the caller that matters — it asks on every
 * frame, and building the frame again is about 120 us per window per frame of
 * scene bookkeeping (a shadow, a blur and a ring destroyed and made anew) for a
 * set of nodes that comes out the same, one box further on. Everything else
 * keeps the rebuild, which is the one path that knows how to make them.
 *
 * The answer is whether it did. A frame whose set would differ — a window that
 * went fullscreen mid-slide, a reload that changed a width or a radius, a node
 * that is already gone — is not one of these, and the caller rebuilds. */
bool client_frame_follow(struct client *client) {
	struct wm *wm = client->wm;
	struct wlr_box box = client_frame_box(client);
	int title = client_titlebar(client);
	int surface_x = box.x;
	int surface_y = box.y;
	int surface_width = box.width;
	int surface_height = box.height;
	// The same box the rebuild works in: the bar is above the window and the
	// frame grows up by it, while the surface keeps the place the layout gave it
	box.y -= title;
	box.height += title;
	int width = box.width;
	int height = box.height;
	if (width <= 0 || height <= 0 || !client->frame_shape.valid) {
		return false;
	}
	struct frame_shape shape = frame_shape_of(client);
	// The nodes have to be the ones this shape makes, and they have to be there:
	// a shape that matches but a node that is gone is a frame already taken apart
	if (!frame_shape_is(client->frame_shape, shape)
			|| (client->shadow != NULL) != shape.shadow
			|| (client->glow != NULL) != shape.glow
			|| (client->blur != NULL) != shape.blur
			|| (client->titlebar != NULL) != (shape.title > 0)
			|| client->border_count != (shape.border > 0
				? (shape.ring ? 1 : 4) : 0)) {
		return false;
	}

	if (client->shadow != NULL) {
		int sigma = (int)(wm->shadow_sigma + 0.5f);
		wlr_scene_shadow_set_size(client->shadow, width + 2 * sigma,
			height + 2 * sigma);
		wlr_scene_shadow_set_clipped_region(client->shadow,
			(struct clipped_region) {
				.area = { sigma, sigma, width, height },
				.corners = shape.radii,
			});
		wlr_scene_node_set_position(&client->shadow->node, box.x - sigma,
			box.y - sigma);
	}
	if (client->glow != NULL) {
		int range = (int)(shape.glow_range + 0.5f);
		wlr_scene_shadow_set_size(client->glow, width + 2 * range,
			height + 2 * range);
		wlr_scene_shadow_set_glow(client->glow, (float)range,
			shape.glow_power);
		wlr_scene_shadow_set_clipped_region(client->glow,
			(struct clipped_region) {
				.area = { range, range, width, height },
				.corners = shape.radii,
			});
		wlr_scene_node_set_position(&client->glow->node, box.x - range,
			box.y - range);
	}
	if (client->blur != NULL) {
		wlr_scene_blur_set_size(client->blur, surface_width, surface_height);
		wlr_scene_node_set_position(&client->blur->node, surface_x, surface_y);
	}
	if (shape.ring) {
		struct wlr_scene_rect *ring = client->border[0];
		wlr_scene_rect_set_size(ring, width + 2 * shape.border,
			height + 2 * shape.border);
		wlr_scene_rect_set_clipped_region(ring, (struct clipped_region) {
			.area = { shape.border, shape.border, width, height },
			.corners = shape.radii,
		});
		wlr_scene_node_set_position(&ring->node, box.x - shape.border,
			box.y - shape.border);
	} else if (shape.border > 0) {
		const int strips[4][4] = {
			{-shape.border, -shape.border, width + 2 * shape.border,
				shape.border},
			{-shape.border, height, width + 2 * shape.border, shape.border},
			{-shape.border, 0, shape.border, height},
			{width, 0, shape.border, height},
		};
		for (int i = 0; i < client->border_count && i < 4; i++) {
			struct wlr_scene_rect *strip = client->border[i];
			wlr_scene_rect_set_size(strip, strips[i][2], strips[i][3]);
			wlr_scene_node_set_position(&strip->node, box.x + strips[i][0],
				box.y + strips[i][1]);
		}
	}

	client->effect_box = box;
	// The gradient's range is the box, and the box is what changed
	client_paint_border(client);
	if (client->titlebar != NULL) {
		client_titlebar_resize(client);
	}
	return true;
}

/* A popup is configured by the compositor, not by its initial commit: without
 * this the client never gets a size and never draws one. The configure waits for
 * the initial commit, because the xdg surface is not initialized before it (and
 * schedule_configure() asserts on that). */
/* The blur follows the popup's geometry: the surface has none before its first
 * configure, and a scenario resizes a menu the same way it resizes a window. */
void popup_update_blur(struct popup_watch *watch) {
	if (watch->blur == NULL) {
		return;
	}
	// The popup's own geometry, relative to the parent's: the menu is what it
	// covers. A client that draws its menu in a subsurface leaves the popup's
	// surface with a small or empty buffer, and before the first configure
	// there is no geometry at all — then there is nothing to size it from
	struct wlr_box geometry = watch->popup->current.geometry;
	if (geometry.width <= 0 || geometry.height <= 0) {
		geometry.width = watch->popup->base->surface->current.width;
		geometry.height = watch->popup->base->surface->current.height;
	}
	if (geometry.width <= 0 || geometry.height <= 0) {
		return;
	}
	wlr_scene_blur_set_size(watch->blur, geometry.width, geometry.height);
}

/* Called whenever the effects change: the popup's blur exists only while the
 * blur does, the same rule the windows follow. */
void popup_apply_effects(struct popup_watch *watch) {
	struct wm *wm = watch->wm;
	bool wanted = wm->blur_passes > 0 && wm->blur_radius > 0;

	if (!wanted) {
		if (watch->blur != NULL) {
			wlr_scene_node_destroy(&watch->blur->node);
			watch->blur = NULL;
		}
		return;
	}

	if (watch->blur == NULL) {
		watch->blur = wlr_scene_blur_create(watch->tree, 0, 0);
		if (watch->blur == NULL) {
			return;
		}
		// Below the popup's content: the menu is what is drawn over the blur
		wlr_scene_node_lower_to_bottom(&watch->blur->node);
	}
	wlr_scene_blur_set_should_only_blur_bottom_layer(watch->blur,
		wm->blur_cache);
	// The corners are the windows': a square sheet of blurred backdrop under a
	// rounded menu is a corner the client's own rounding does not cover
	wlr_scene_blur_set_corner_radii(watch->blur, wm->corner_radii);
	popup_update_blur(watch);
}

/* The blur is sized from the surface, and the surface has no size before its
 * first configure */
void layer_surface_update_blur(struct layer_surface *layer_surface) {
	if (layer_surface->blur == NULL) {
		return;
	}
	struct wlr_surface *surface = layer_surface->layer_surface->surface;
	int width = surface->current.width;
	int height = surface->current.height;
	if (width <= 0 || height <= 0) {
		return;
	}
	// A notification can ask for a background effect too, and then the scene owns
	// the node (layer_surface_apply_effects() keeps this one out of the way); the
	// whole surface is what the rest get
	wlr_scene_blur_set_size(layer_surface->blur, width, height);
	wlr_scene_node_set_position(&layer_surface->blur->node, 0, 0);
}

/* The radii of a layer surface, dwl's `layer_corner_radii()`: the corners of the
 * box that do not sit on the output's edge get the configured radius, and the
 * ones that do get none. Rounding a corner at the edge of the screen cuts a
 * notch of the backdrop into it, and a surface that covers the whole output (a
 * wallpaper) would then keep no rounding at all. An overhanging corner counts as
 * being at the edge, which is what `<` and `>` say. */
static struct fx_corner_radii layer_corner_radii(struct wm *wm,
		struct layer_surface *layer_surface) {
	struct wlr_layer_surface_v1 *ls = layer_surface->layer_surface;
	struct wlr_box output_box;
	wlr_output_layout_get_box(wm->output_layout, ls->output, &output_box);
	struct wlr_box box = {
		.x = (int)layer_surface->scene_layer->tree->node.x,
		.y = (int)layer_surface->scene_layer->tree->node.y,
		.width = ls->surface->current.width,
		.height = ls->surface->current.height,
	};
	if (box.width <= 0 || box.height <= 0) {
		return corner_radii_all(0);
	}
	bool top = box.y > output_box.y;
	bool left = box.x > output_box.x;
	bool right = box.x + box.width < output_box.x + output_box.width;
	bool bottom = box.y + box.height < output_box.y + output_box.height;
	return corner_radii_new(top && left ? wm->corner_radii.top_left : 0,
		top && right ? wm->corner_radii.top_right : 0,
		bottom && right ? wm->corner_radii.bottom_right : 0,
		bottom && left ? wm->corner_radii.bottom_left : 0);
}

/* Called whenever the effects change: a layer surface takes the same corner
 * radius a window does, applied to its own buffer — and to its blur, which sits
 * under the surface, so a square one would show in the rounded corner — and a
 * blur only while the blur is on and only in the layers dwl gives one to (the top
 * and the overlay: the backdrop is the bottom of the scene, so a background layer
 * surface has the compositor behind it and there is nothing to sample). */
void layer_surface_apply_effects(struct layer_surface *layer_surface) {
	struct wm *wm = layer_surface->wm;
	struct fx_corner_radii corners = layer_corner_radii(wm, layer_surface);

	// A layer surface takes the radii as they come: it is one surface the client
	// gives the size of, and the boxes in it are the client's own content.
	// `layer_corner_radii()` already says which of its corners touch the screen
	wlr_scene_node_for_each_buffer(&layer_surface->scene_layer->tree->node,
		set_all_corner_radii, &corners);

	// A shadow only under the surfaces that are above the windows: a background
	// layer surface is the wallpaper, and a shadow around it is a line along the
	// screen's own edge
	bool shadowed = wm->shadow_layers && wm->shadow_sigma > 0.0f
		&& layer_surface->layer_surface->pending.layer
			>= ZWLR_LAYER_SHELL_V1_LAYER_TOP;
	if (!shadowed) {
		if (layer_surface->shadow != NULL) {
			wlr_scene_node_destroy(&layer_surface->shadow->node);
			layer_surface->shadow = NULL;
		}
	} else {
		if (layer_surface->shadow == NULL) {
			float rgba[4];
			color_rgba(wm->shadow_color, rgba);
			layer_surface->shadow = wlr_scene_shadow_create(
				layer_surface->scene_layer->tree, 0, 0, 0,
				wm->shadow_sigma, rgba);
			if (layer_surface->shadow != NULL) {
				// Below the surface's own content, which the scene made first
				wlr_scene_node_lower_to_bottom(&layer_surface->shadow->node);
			}
		}
		layer_surface_update_shadow(layer_surface);
	}

	bool wanted = wm->blur_passes > 0 && wm->blur_radius > 0
		&& layer_surface->layer_surface->pending.layer
			>= ZWLR_LAYER_SHELL_V1_LAYER_TOP;

	if (!wanted) {
		if (layer_surface->blur != NULL) {
			wlr_scene_node_destroy(&layer_surface->blur->node);
			layer_surface->blur = NULL;
		}
		return;
	}

	// A surface with an effect object has asked for a blur of its own: the scene
	// creates and sizes that node (F3), and this one would be a second blur of
	// the same backdrop, so it goes
	struct wlr_surface *surface = layer_surface->layer_surface->surface;
	if (wlr_ext_background_effect_v1_get_surface_state(surface) != NULL) {
		if (layer_surface->blur != NULL) {
			wlr_scene_node_destroy(&layer_surface->blur->node);
			layer_surface->blur = NULL;
		}
		return;
	}

	if (layer_surface->blur == NULL) {
		layer_surface->blur = wlr_scene_blur_create(
			layer_surface->scene_layer->tree, 0, 0);
		if (layer_surface->blur == NULL) {
			return;
		}
		// Below the surface's own content, which the scene created first
		wlr_scene_node_lower_to_bottom(&layer_surface->blur->node);
	}
	wlr_scene_blur_set_should_only_blur_bottom_layer(layer_surface->blur,
		wm->blur_cache);
	wlr_scene_blur_set_corner_radii(layer_surface->blur, corners);
	layer_surface_update_blur(layer_surface);
}

/* A panel's shadow, when the file asks for one (`shadow_layers`): the ring a
 * window gets, at the surface's own box and below its content. The protocol
 * places the tree the surface lives in and this node moves with it, so what it
 * follows is the size — and the corners, which are the ones the surface may keep
 * away from the output's edges. */
void layer_surface_update_shadow(struct layer_surface *layer_surface) {
	struct wm *wm = layer_surface->wm;
	if (layer_surface->shadow == NULL) {
		return;
	}
	struct wlr_surface *surface = layer_surface->layer_surface->surface;
	int width = surface->current.width;
	int height = surface->current.height;
	if (width <= 0 || height <= 0) {
		return;
	}
	int sigma = (int)(wm->shadow_sigma + 0.5f);
	struct fx_corner_radii corners = layer_corner_radii(wm, layer_surface);
	wlr_scene_shadow_set_size(layer_surface->shadow, width + 2 * sigma,
		height + 2 * sigma);
	wlr_scene_shadow_set_blur_sigma(layer_surface->shadow, wm->shadow_sigma);
	wlr_scene_shadow_set_corner_radii(layer_surface->shadow, corners);
	// The surface's box is carved out of the node, the way a window's is: the
	// shadow is a ring around it, and a bar with a translucent background must
	// not turn the plate behind it into a shadow-coloured panel
	wlr_scene_shadow_set_clipped_region(layer_surface->shadow,
		(struct clipped_region) {
			.area = { sigma, sigma, width, height },
			.corners = corners,
		});
	wlr_scene_node_set_position(&layer_surface->shadow->node, -sigma, -sigma);
}

/* The cached backdrop is a picture of what is below it, so anything that changes
 * what is below has to say so: dwl marks its `blur_layer` dirty from the same
 * places (`mark_optimized_blur_dirty()`), and a cache nobody invalidates keeps
 * showing a wallpaper that is gone.
 */
/* A change of blur, shadow, border or radius is a change for what is already on
 * screen, not only for what maps next: the scene's blur parameters (which drive
 * every blur node, including the ones created later) and the nodes of every
 * window, popup and layer surface. The control channel's effect commands and the
 * config file both come through here, so there is one list of what an effect
 * setting touches.
 *
 * The post-processing parameters are the neutral ones (no noise, no gain, no
 * contrast or saturation change) and not zeros: a brightness of 0 switches the
 * post-processing pass on and multiplies the whole blur by it, which drew a
 * black blur under every window for as long as this was passed as 0. */
/* A window's frame is not only its own business: with `smart_border` the only
 * tiled window on an output has none, so a window that closes, maps, is floated
 * or goes fullscreen changes what the *others* look like. Called after anything
 * that changes which windows are tiled, and it redraws only the windows whose
 * answer actually changed — rebuilding nodes that are already right would
 * invalidate the blur cache and the damage bookkeeping for nothing. */
void effects_refresh_frames(struct wm *wm) {
	if (!wm->smart_border) {
		return;
	}
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (client->decorated != client_decorated(client)) {
			client_apply_effects(client);
		}
	}
}

void effects_refresh(struct wm *wm) {
	wlr_scene_set_blur_data(wm->scene, wm->blur_passes, wm->blur_radius, 0.0f,
		1.0f, 1.0f, 1.0f);
	// The scene draws the popups' content, so their corners are its setting and
	// not a walk of ours; the blur behind them is the node above
	wlr_scene_set_popup_corner_radii(wm->scene, wm->corner_radii);

	// The corners' shape is the scene's too: every rounded corner it draws is
	// masked by the same mask, and the popups' radii above are no exception.
	// 0 or 2 is a circle, which is what the compositor drew before the line
	// existed; a rounded gradient keeps a circle anyway (see the renderers).
	wlr_scene_set_corner_squircle(wm->scene, wm->config.squircle);

	// The vignette is one rect per screen, and a reload that changes the numbers
	// resizes and re-arms it here, the same way the radius is re-applied
	vignette_refresh(wm);

	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		client_apply_effects(client);
	}
	// Menus follow the same rule: a popup whose parent has a blur gets one of
	// its own, and turning the blur off takes it away
	struct popup_watch *watch;
	wl_list_for_each(watch, &wm->popup_watches, link) {
		popup_apply_effects(watch);
	}
	// ...and so do the layer surfaces: a notification blurs the wallpaper behind
	// it while the blur is on, and nothing when it is off
	struct layer_surface *layer_surface;
	wl_list_for_each(layer_surface, &wm->layer_surfaces, link) {
		layer_surface_apply_effects(layer_surface);
		layer_surface_update_blur(layer_surface);
		layer_surface_update_shadow(layer_surface);
	}
	// This is where every effects command and every reload of them arrives, and
	// the blur, the shadow, the radius and the gradient are lines in `settings`
	runtime_changed(wm);
}

/* The blur cache: one node per output, a copy of the backdrop that every window's
 * blur samples instead of re-blurring the wallpaper each frame. It is a node and
 * not a flag, so switching it is creating or destroying something, and it lands
 * on top of whatever exists: the windows are raised back over it, in list order,
 * which puts it where it belongs (above the wallpaper, below every window)
 * without disturbing their own order. */
bool blur_cache_set(struct wm *wm, bool enable) {
	if (enable == wm->blur_cache) {
		return true;
	}
	wm->blur_cache = enable;

	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (!enable) {
			if (output->blur_cache != NULL) {
				wlr_scene_node_destroy(&output->blur_cache->node);
				output->blur_cache = NULL;
			}
			continue;
		}

		if (output->blur_cache != NULL) {
			continue;
		}
		struct wlr_box box;
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &box);
		output->blur_cache = wlr_scene_optimized_blur_create(&wm->scene->tree,
			box.width, box.height);
		if (output->blur_cache == NULL) {
			wlr_log(WLR_ERROR, "wet: %s: no cached backdrop",
				output->wlr_output->name);
			return false;
		}
		wlr_scene_node_set_position(&output->blur_cache->node, box.x, box.y);
	}

	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (enable) {
			wlr_scene_node_raise_to_top(&client->group->node);
		}
		if (client->blur != NULL) {
			wlr_scene_blur_set_should_only_blur_bottom_layer(client->blur,
				enable);
		}
		client_apply_protocol_blur_style(client,
			(struct fx_corner_radii){0}, false);
	}
	// The cache node is on top of the scene; the windows are raised over it in
	// creation order above, so the stack they had is given back
	if (enable) {
		restack(wm);
	}
	if (wm->blur_rect != NULL) {
		wlr_scene_blur_set_should_only_blur_bottom_layer(wm->blur_rect,
			enable);
	}
	// A popup's blur samples the cache the same way a window's does
	struct popup_watch *watch;
	wl_list_for_each(watch, &wm->popup_watches, link) {
		if (watch->blur != NULL) {
			wlr_scene_blur_set_should_only_blur_bottom_layer(watch->blur,
				enable);
		}
	}
	return true;
}

void mark_blur_caches_dirty(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->blur_cache != NULL) {
			wlr_scene_optimized_blur_mark_dirty(output->blur_cache);
		}
	}
}

/* The output changed size: the backdrop and the cached blur are pictures of the
 * box it used to have, and neither is resizable, so they are made again. The
 * order matters the way it does in blur_cache_set(): the new cache node goes on
 * top of the scene, so the windows are raised over it again. */
void output_effects_resized(struct wm *wm, struct output *output) {
	struct wlr_box box = output->box;

	// A lock surface is the output's size: it is configured again here, and the
	// black behind a lock that has nothing to draw is placed with it
	lock_output_resized(wm, output);

	if (output->background != NULL) {
		wlr_scene_node_destroy(output->background);
		output->background = NULL;
	}
	if (wm->background_set && output->background_tree != NULL) {
		output->background = background_create(&wm->background,
			output->background_tree, &box);
	}

	if (output->blur_cache != NULL) {
		wlr_scene_node_destroy(&output->blur_cache->node);
		output->blur_cache = NULL;
	}
	// The cache, made again for the box the screen has now
	if (!wm->blur_cache) {
		return;
	}
	output->blur_cache = wlr_scene_optimized_blur_create(&wm->scene->tree,
		box.width, box.height);
	if (output->blur_cache == NULL) {
		wlr_log(WLR_ERROR, "wet: %s: no cached backdrop",
			output->wlr_output->name);
		return;
	}
	wlr_scene_node_set_position(&output->blur_cache->node, box.x, box.y);

	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		wlr_scene_node_raise_to_top(&client->group->node);
	}
	// ...and the order they had among themselves, which the loop above does
	// not know: it is creation order
	restack(wm);
	if (wm->blur_rect != NULL) {
		wlr_scene_node_raise_to_top(&wm->blur_rect->node);
	}
}

/* The wobble: the choreography of the warp model in wlrain
 * (`wlr/types/fx/warp.h`). The model has no window in it — it is a grid of
 * springs over a box — so what lives here is when a drag starts one, how far the
 * grid may trail behind the window, and when the buffer goes back to being drawn
 * as its box.
 *
 * The model works in the buffer's own pixels, and the mesh the scene samples it
 * on is relative to the buffer's box (see `scene_buffer_warp_mesh()`): the window
 * keeps moving to where the pointer says — from the first pixel, since the point
 * under the pointer goes with the pointer — and the rest of the grid is what is
 * held back. The grid is kept on the screen for the distance the window has
 * travelled, up to `warp` px, and the springs pull it after the box: that lag is
 * the whole of the effect, the couple of frames of trail a window has when it is
 * thrown. (The point under the pointer was once the one held back instead: the
 * window then did not move until the drag had gone `warp` px, and after that it
 * trailed the pointer by that much all the way — `resist.mkv`, 64 px.) */

// The longest interval a step is given: a drag that stutters, or a window that
// was drawn while nothing moved, is not a frame of an animation that ran longer
#define WARP_MAX_STEP_MS 50

// How far the window has to have moved for the drag to be one, in px: the model
// is made at the press, the blur (and the picture with it) waits for the motion
#define WARP_MOVE_PX 4

static void warp_drop(struct wm *wm);

/* A log of the drag, for `WET_DEBUG_WARP=1`: where the model has the corners of
 * every node a drag bends. The bar and the content are a seam — the bar's bottom
 * edge and the buffer's top edge come from the same model — so a row that is
 * left unpainted is a frame in which those two lines are not in the same place. */
static bool warp_debug_on(void) {
	static int on = -1;
	if (on < 0) {
		on = getenv("WET_DEBUG_WARP") != NULL;
	}
	return on;
}

/* The four corners of a warped node, in screen pixels: the model read at the
 * node's own grid, which is what the mesh is built from (see
 * `scene_warp_box_mesh()` in wlrain) */
static void warp_debug_corners(struct wlr_fx_warp *warp, int warp_x, int warp_y,
		int width, int height, int node_x, int node_y, double out[4][2]) {
	const double u[2] = {0.0, 1.0};
	const double v[2] = {0.0, 1.0};
	for (int j = 0; j < 2; j++) {
		for (int i = 0; i < 2; i++) {
			int k = j * 2 + i;
			double px = warp_x + u[i] * width;
			double py = warp_y + v[j] * height;
			double x = 0.0, y = 0.0;
			if (warp == NULL) {
				x = px;
				y = py;
			} else {
				wlr_fx_warp_evaluate_at(warp, px, py, &x, &y);
			}
			out[k][0] = node_x + (x - warp_x);
			out[k][1] = node_y + (y - warp_y);
		}
	}
}

static void warp_debug_node(const char *name, struct wlr_fx_warp *warp,
		struct wlr_scene_node *node, int warp_x, int warp_y, int width,
		int height) {
	if (!warp_debug_on() || node == NULL) {
		return;
	}
	int x = 0, y = 0;
	if (!wlr_scene_node_coords(node, &x, &y)) {
		return;
	}
	double c[4][2];
	warp_debug_corners(warp, warp_x, warp_y, width, height, x, y, c);
	fprintf(stderr, "warp %-6s node=%d,%d at=%d,%d %dx%d"
		" tl=%.2f,%.2f tr=%.2f,%.2f bl=%.2f,%.2f br=%.2f,%.2f\n",
		name, x, y, warp_x, warp_y, width, height,
		c[0][0], c[0][1], c[1][0], c[1][1],
		c[2][0], c[2][1], c[3][0], c[3][1]);
}

static void warp_debug_frame(struct warp_drag *drag, double bx, double by) {
	if (!warp_debug_on()) {
		return;
	}
	fprintf(stderr, "warp frame box=%.0f,%.0f model=%dx%d grab=%.1f,%.1f"
		" moved=%d rects=%zu\n", bx, by, drag->model_width,
		drag->model_height, drag->grab_x, drag->grab_y, drag->moved,
		drag->rects_len);
	for (size_t i = 0; i < drag->rects_len; i++) {
		struct wlr_scene_rect *rect = drag->rects[i].rect;
		if (rect == NULL) {
			continue;
		}
		warp_debug_node("rect", drag->model, &rect->node, drag->rects[i].x,
			drag->rects[i].y, rect->width, rect->height);
	}
	for (size_t i = 0; i < drag->buffers_len; i++) {
		struct wlr_scene_buffer *buffer = drag->buffers[i].buffer;
		if (buffer == NULL) {
			continue;
		}
		warp_debug_node("buffer", drag->model, &buffer->node,
			drag->buffers[i].x, drag->buffers[i].y,
			buffer->dst_width, buffer->dst_height);
	}
	if (drag->buffer != NULL) {
		warp_debug_node("body", drag->model, &drag->buffer->node, 0, 0,
			drag->model_width, drag->model_height);
	}
}

/* A decoration drawn through the drag's model. The model is the window's own
 * box, so a node measures where it sits against the body's top-left: the frame
 * a pixel outside the window, the bar above it, the buttons on the bar. The
 * model's patch extends past its box smoothly, which is what makes one model
 * enough for all of them — the window, the frame and the bar bend together
 * instead of the frame standing still while the window moves inside it. */
static void warp_add_rect(struct warp_drag *drag, struct wlr_scene_rect *rect,
		double bx, double by) {
	if (rect == NULL || drag->rects_len >= WARP_RECTS_MAX) {
		return;
	}
	int x = 0, y = 0;
	if (!wlr_scene_node_coords(&rect->node, &x, &y)) {
		return;
	}
	drag->rects[drag->rects_len++] = (struct warp_rect){
		.rect = rect,
		.x = (int)lround(x - bx),
		.y = (int)lround(y - by),
	};
	wlr_scene_rect_set_warp(rect, drag->model, drag->rects[drag->rects_len - 1].x,
		drag->rects[drag->rects_len - 1].y);
}

/* A buffer of the frame drawn through the drag's model. It is a part of the
 * window's box, not the whole of it: the bar's title sits on the bar, above the
 * body, and the model's field has to be read where that part is — the same call
 * the rects make, with the buffer's own place in the model. */
// A buffer the list holds was destroyed: the entry is emptied, so nothing is
// written to the place it was at (a resize makes new buffers under a live drag)
static void warp_buffer_destroyed(struct wl_listener *listener, void *data) {
	struct warp_buffer *entry = wl_container_of(listener, entry, destroy);
	entry->buffer = NULL;
	wl_list_remove(&entry->destroy.link);
	wl_list_init(&entry->destroy.link);
}

static void warp_add_buffer(struct warp_drag *drag,
		struct wlr_scene_buffer *buffer, double bx, double by) {
	if (buffer == NULL) {
		return;
	}
	int x = 0, y = 0;
	if (!wlr_scene_node_coords(&buffer->node, &x, &y)) {
		return;
	}
	// The list is the record of what the last frame read, and a node is on it
	// once: this frame's walk can reach the same buffer twice
	struct warp_buffer *entry = NULL;
	for (size_t i = 0; i < drag->buffers_len; i++) {
		if (drag->buffers[i].buffer == buffer) {
			entry = &drag->buffers[i];
			break;
		}
	}
	if (entry == NULL) {
		// A place a destroyed or a left node had: the entries are never moved,
		// because the listener is a part of one and points at its own address
		for (size_t i = 0; i < drag->buffers_len; i++) {
			if (drag->buffers[i].buffer == NULL) {
				entry = &drag->buffers[i];
				break;
			}
		}
		if (entry == NULL) {
			if (drag->buffers_len >= WARP_BUFFERS_MAX) {
				return;
			}
			entry = &drag->buffers[drag->buffers_len++];
		}
		*entry = (struct warp_buffer){0};
		entry->buffer = buffer;
		entry->destroy.notify = warp_buffer_destroyed;
		wl_signal_add(&buffer->node.events.destroy, &entry->destroy);
	}
	entry->seen = true;
	entry->x = (int)lround(x - bx);
	entry->y = (int)lround(y - by);
	wlr_scene_buffer_set_warp_at(buffer, drag->model, entry->x, entry->y);
}

/* The decorations of the window being dragged, all through one model. The
 * animation's own sweeps are left out: they are a flash, not a part of the
 * window. */
/* The shadow is cast by the shape the window is drawn as, not by the box it
 * left: the shadow node has a mesh of its own now (wlr_scene_shadow_set_warp()),
 * so it bends with the window like the frame and the bar. The node is looked up
 * every frame, not kept: a rebuild mid-drag replaces it (the bar appearing, a
 * radius changing), and a pointer kept across frames would be the one left
 * behind — the same reason the rects are collected again each frame. */
static void warp_add_shadow_node(struct warp_drag *drag,
		struct wlr_scene_shadow *node, double bx, double by) {
	if (node == NULL) {
		return;
	}
	int sx = 0, sy = 0;
	if (!wlr_scene_node_coords(&node->node, &sx, &sy)) {
		return;
	}
	wlr_scene_shadow_set_warp(node, drag->model,
		(int)lround(sx - bx), (int)lround(sy - by));
}

static void warp_add_shadow(struct warp_drag *drag, struct client *client,
		double bx, double by) {
	if (client == NULL) {
		return;
	}
	warp_add_shadow_node(drag, client->shadow, bx, by);
	warp_add_shadow_node(drag, client->glow, bx, by);
}

// The blur is the second decoration the mesh cannot carry: it is a pass over the
// window's box, not triangles, so it stays where that box was while the window
// bends out of it — a square of blurred backdrop left outside the window. Seen on
// the owner's session as a green rim around a dragged window: the blur samples
// the cached backdrop (the wallpaper), and the wallpaper was bright green. Alpha
// 0 rather than the node: a blur at 0 is a node the scene does not draw and does
// not keep in the render list, and a rebuild mid-drag replaces the node, so this
// is set again every frame like the shadow (see `warp_collect_rects()`).
//
// It goes away over `drag_fade` ms instead of on the frame it happens, and comes
// back the same way when the window is its box again: the rim is a cut in the
// picture, and a cut at the edge of a moving window is what the eye lands on.
// The blur a client asked for through ext-background-effect-v1 is not the one
// `client->blur` points at: the scene makes that node itself, under the
// surface's own tree (types/scene/surface.c), over the region the client named.
// It is a pass over a box like ours, so it leaves the same rim when the window
// bends out of that box, and `warp_blur_fade()` is what stings it: foot asks
// for its blur this way, and its backdrop sat still and square under a window
// that was bending.
//
// The node is the scene's to make and to destroy on the client's commits, so it
// is looked up again on every frame rather than kept: this walk is the lookup
// and the write at once. A negative alpha only reads.
struct warp_blur_walk {
	float set;
	float found;
	bool any;
};

static void warp_blur_walk_buffer(struct wlr_scene_buffer *buffer, int sx,
		int sy, void *data) {
	struct warp_blur_walk *walk = data;
	struct wlr_scene_surface *surface =
		wlr_scene_surface_try_from_buffer(buffer);
	if (surface == NULL) {
		return;
	}
	struct wlr_scene_blur *blur =
		wlr_scene_surface_get_background_effect(surface);
	if (blur == NULL) {
		return;
	}
	if (!walk->any) {
		walk->any = true;
		walk->found = blur->alpha;
	}
	if (walk->set >= 0.0f) {
		wlr_scene_blur_set_alpha(blur, walk->set);
	}
}

static bool warp_protocol_blur(struct client *client, float set, float *found) {
	if (client == NULL || client->scene_tree == NULL) {
		return false;
	}
	struct warp_blur_walk walk = { .set = set };
	wlr_scene_node_for_each_buffer(&client->scene_tree->node,
		warp_blur_walk_buffer, &walk);
	if (found != NULL) {
		*found = walk.found;
	}
	return walk.any;
}

// The window's own alpha while its blur is painted away: with `drag_opaque = 1`
// the content of a translucent window is lifted toward opaque as the blur goes,
// so the sharp backdrop does not show through it. Only pixels at least half
// opaque are lifted (renderer's force_opaque), keeping transparent corners and
// faint client-side shadows as they were. The client's scene tree holds the
// content buffers; wet's own title bar and borders are opaque already.
struct warp_opaque_walk {
	float amount;
};

static void warp_opaque_walk_buffer(struct wlr_scene_buffer *buffer, int sx,
		int sy, void *data) {
	struct warp_opaque_walk *walk = data;
	if (wlr_scene_surface_try_from_buffer(buffer) == NULL) {
		return;
	}
	wlr_scene_buffer_set_force_opaque(buffer, walk->amount);
}

static void warp_opaque_set(struct client *client, float amount) {
	if (client == NULL || client->scene_tree == NULL) {
		return;
	}
	struct warp_opaque_walk walk = { .amount = amount };
	wlr_scene_node_for_each_buffer(&client->scene_tree->node,
		warp_opaque_walk_buffer, &walk);
}

// Both backdrops of the window at one alpha: the one we make and the one the
// client's protocol object made
static void warp_blur_set(struct client *client, float alpha) {
	if (client == NULL) {
		return;
	}
	if (client->blur != NULL) {
		wlr_scene_blur_set_alpha(client->blur, alpha);
	}
	warp_protocol_blur(client, alpha, NULL);
}

static void warp_blur_fade(struct wm *wm, struct client *client, float to) {
	struct warp_fade *fade = &wm->warp_fade;
	// Which backdrops the window has, and what the one it is drawn at is at: a
	// window that asks for the effect through the protocol has no `client->blur`
	// at all, and one with both fades them together. With drag_opaque on, the
	// fade also drives the window's own alpha even when it has no blur at all
	bool any = wm->drag_opaque;
	bool blurred = false;
	float from = to;
	if (client != NULL && client->blur != NULL) {
		any = true;
		blurred = true;
		from = client->blur->alpha;
	}
	float protocol = 0.0f;
	if (warp_protocol_blur(client, -1.0f, &protocol)) {
		if (!blurred) {
			from = protocol;
		}
		any = true;
		blurred = true;
	}
	if (!any) {
		fade->running = false;
		fade->client = NULL;
		return;
	}
	if (wm->drag_opaque && !blurred) {
		// No blur node to read the current alpha from: the fade's own value is
		// the window's opacity, starting at 1 (rest) for a new client
		from = fade->client == client ? fade->alpha : 1.0f;
	}
	if (fade->running && fade->client == client && fade->to == to) {
		return;
	}
	if (fade->client != NULL && fade->client != client) {
		// A new drag replaces the previous fade: its window goes back to its
		// own alpha instead of being left half opaque
		warp_opaque_set(fade->client, 0.0f);
	}
	fade->client = client;
	// The node knows what it is drawn at, which is not `alpha` after a rebuild
	// of the window's frame: it comes back opaque
	fade->from = from;
	fade->to = to;
	if (wm->drag_fade <= 0 || fade->from == to) {
		fade->alpha = to;
		fade->running = false;
		warp_blur_set(client, to);
		warp_opaque_set(client, wm->drag_opaque ? 1.0f - to : 0.0f);
		return;
	}
	fade->alpha = fade->from;
	fade->start_ms = animation_now(wm);
	fade->running = true;
}

/* The fade itself, a frame at a time: it is not the model's clock, because the
 * model drops when its springs settle and the blur comes back with the box, not
 * with the drag. Returns whether another frame is wanted. */
bool warp_fade_update(struct wm *wm) {
	struct warp_fade *fade = &wm->warp_fade;
	if (!fade->running) {
		return false;
	}
	if (fade->client == NULL || wm->drag_fade <= 0) {
		fade->running = false;
		return false;
	}
	double t = (double)(animation_now(wm) - fade->start_ms)
		/ (double)wm->drag_fade;
	if (t >= 1.0) {
		fade->alpha = fade->to;
		fade->running = false;
	} else {
		fade->alpha = (float)((double)fade->from
			+ (double)(fade->to - fade->from) * t);
	}
	warp_blur_set(fade->client, fade->alpha);
	warp_opaque_set(fade->client, wm->drag_opaque ? 1.0f - fade->alpha : 0.0f);
	return fade->running;
}

/* One picture of the window's own tree, besides the toplevel. The toplevel is
 * the one node warp_begin() lays the whole model over; every other one is a part
 * of that box and is read at its own place, the same way the bar's title is. */
struct warp_collect {
	struct warp_drag *drag;
	double bx, by;
};

static void warp_collect_buffer(struct wlr_scene_buffer *buffer, int sx, int sy,
		void *data) {
	struct warp_collect *collect = data;
	if (buffer == collect->drag->buffer) {
		return;
	}
	warp_add_buffer(collect->drag, buffer, collect->bx, collect->by);
}

static void warp_collect_rects(struct warp_drag *drag, struct client *client,
		double bx, double by) {
	// The list is rebuilt, not extended: `client_apply_effects()` can take the
	// frame apart and put it back with other nodes while the drag is running, and
	// a node kept from before that is a node to write to that is not there
	drag->rects_len = 0;
	for (int i = 0; i < client->border_count; i++) {
		warp_add_rect(drag, client->border[i], bx, by);
	}
	warp_add_rect(drag, client->titlebar, bx, by);
	warp_add_rect(drag, client->titlebar_icon_slot, bx, by);
	for (int i = 0; i < TITLEBAR_BUTTONS; i++) {
		warp_add_rect(drag, client->titlebar_button[i], bx, by);
	}
	warp_add_rect(drag, client->dim, bx, by);

	// ...and the bar's title, which is a picture and not a rect: without its
	// place in the model it stayed on the bar while the bar bent under it.
	// Nothing is thrown away first: an entry the walk below does not reach is
	// one to hand back, and the entries are marked as they are reached
	for (size_t i = 0; i < drag->buffers_len; i++) {
		drag->buffers[i].seen = false;
	}
	warp_add_buffer(drag, client->titlebar_text_node, bx, by);
	warp_add_buffer(drag, client->titlebar_icon_node, bx, by);

	// ...and the window's own pictures besides the toplevel. A client that draws
	// its own decorations (Firefox) keeps the content in a subsurface, one node
	// under the toplevel, whose box is mostly the empty shadow it paints around
	// it: the model went on the toplevel alone, so the frame and the bar bent
	// and the content stayed in the box it started in, for the length of the
	// drag. Reproduced headless with Firefox on about:blank, seen on the
	// owner's panel with a DevTools window.
	if (client->scene_tree != NULL) {
		struct warp_collect collect = { .drag = drag, .bx = bx, .by = by };
		wlr_scene_node_for_each_buffer(&client->scene_tree->node,
			warp_collect_buffer, &collect);
	}

	// A node that left the list keeps the model it was given: a subsurface that
	// is hidden mid-drag is still a node, and the model is freed when the drag
	// is done. The ones this frame did not reach are handed back here, and an
	// entry whose node was destroyed is only dropped — writing to it would be a
	// write to freed memory, which is what a resize under a drag did
	for (size_t i = 0; i < drag->buffers_len; i++) {
		struct warp_buffer *entry = &drag->buffers[i];
		if (entry->buffer == NULL) {
			continue;
		}
		if (entry->seen) {
			continue;
		}
		wlr_scene_buffer_set_warp(entry->buffer, NULL);
		wl_list_remove(&entry->destroy.link);
		wl_list_init(&entry->destroy.link);
		entry->buffer = NULL;
	}
}

/* The buffer a warp is drawn on: the window's toplevel surface, which is the
 * buffer in the window's tree that a scene surface can be made from for it. A
 * subsurface keeps its own box — it is a part of the window, not the window —
 * and the tree is walked whole because the scene keeps a surface's node under a
 * tree of its own. */
static struct wlr_scene_buffer *warp_buffer_in(struct wlr_scene_tree *tree,
		struct wlr_surface *surface) {
	struct wlr_scene_node *node;
	wl_list_for_each(node, &tree->children, link) {
		if (node->type == WLR_SCENE_NODE_TREE) {
			struct wlr_scene_buffer *found = warp_buffer_in(
				wlr_scene_tree_from_node(node), surface);
			if (found != NULL) {
				return found;
			}
			continue;
		}
		if (node->type != WLR_SCENE_NODE_BUFFER) {
			continue;
		}
		struct wlr_scene_buffer *buffer = wlr_scene_buffer_from_node(node);
		struct wlr_scene_surface *scene_surface =
			wlr_scene_surface_try_from_buffer(buffer);
		if (scene_surface != NULL && scene_surface->surface == surface) {
			return buffer;
		}
	}
	return NULL;
}

static struct wlr_scene_buffer *warp_buffer(struct client *client) {
	if (client->scene_tree == NULL) {
		return NULL;
	}
	return warp_buffer_in(client->scene_tree, client_surface(client));
}

/* The size the buffer is drawn at, which is the box the model is laid over: the
 * destination size when the node has one, the buffer's own otherwise (turned the
 * way the buffer's transform does, as the node's bounding box is). */
static void warp_buffer_size(struct wlr_scene_buffer *buffer, int *width,
		int *height) {
	*width = buffer->dst_width;
	*height = buffer->dst_height;
	if (*width > 0 && *height > 0) {
		return;
	}
	if (buffer->buffer == NULL) {
		*width = 0;
		*height = 0;
		return;
	}
	*width = buffer->buffer->width;
	*height = buffer->buffer->height;
	wlr_output_transform_coords(buffer->transform, width, height);
}

void warp_begin(struct wm *wm, struct client *client, double lx, double ly) {
	if (!(wm->warp_amplitude > 0.0f) || client == NULL) {
		return;
	}
	bool resizing = wm->cursor_mode == CURSOR_RESIZE;
	if (resizing ? !wm->warp_resize_wobble : !wm->warp_move_wobble) {
		return;
	}
	// One window is dragged at a time, and the one before it has either settled
	// or is on its way: a new drag takes the model away from it
	warp_drop(wm);
	struct wlr_scene_buffer *buffer = warp_buffer(client);
	if (buffer == NULL) {
		return;
	}
	int width = 0, height = 0;
	warp_buffer_size(buffer, &width, &height);
	int bx = 0, by = 0;
	if (width <= 0 || height <= 0
			|| !wlr_scene_node_coords(&buffer->node, &bx, &by)) {
		return;
	}
	struct wlr_fx_warp *model = wlr_fx_warp_create(0, 0, width, height);
	if (model == NULL) {
		return;
	}
	wlr_fx_warp_set_springs(model, wm->warp_drag, wm->warp_stiffness);
	wlr_fx_warp_set_move(model, wm->warp_move_factor);
	wlr_fx_warp_set_smoothing(model, wm->warp_smoothing);
	if (resizing) {
		// A resize starts with every edge held at rest: an edge starts to
		// wobble only once the pointer has moved it (see warp_update())
		wlr_fx_warp_set_pinned_edges(model, WLR_FX_WARP_EDGE_ALL);
	}
	double gx = lx - bx, gy = ly - by;
	if (gx < 0) {
		gx = 0;
	} else if (gx > width) {
		gx = width;
	}
	if (gy < 0) {
		gy = 0;
	} else if (gy > height) {
		gy = height;
	}
	wm->warp = (struct warp_drag){
		.model = model,
		.client = client,
		.buffer = buffer,
		.grab_x = gx,
		.grab_y = gy,
		.model_width = width,
		.model_height = height,
		.origin_x = bx,
		.origin_y = by,
		.origin_w = width,
		.origin_h = height,
		.resizing = resizing,
		.last_ms = animation_now(wm),
	};
	wlr_fx_warp_grab(model, gx, gy);
	wlr_scene_buffer_set_warp(buffer, model);
	// The frame and the bar are the same window: they bend with it, or the
	// window's content slides out of its own frame in the middle of a drag
	warp_collect_rects(&wm->warp, client, bx, by);
	warp_debug_frame(&wm->warp, bx, by);
	// ...and the shadow, which has a mesh of its own (warp_add_shadow()). The
	// blur is the third, and it waits for the motion: the model is at rest on
	// this frame and a window that is not bent has no rim to hide (warp_motion)
	warp_add_shadow(&wm->warp, client, bx, by);
}

void warp_motion(struct wm *wm, struct client *client) {
	struct warp_drag *drag = &wm->warp;
	if (drag->model == NULL || drag->client != client) {
		return;
	}
	int bx = 0, by = 0;
	if (!wlr_scene_node_coords(&drag->buffer->node, &bx, &by)) {
		return;
	}
	// How far the grid is held on the screen: the distance the window has gone
	// since the press, and no further than the amplitude, which keeps a window
	// thrown across the screen a window and not a rubber band. The model is
	// told only the change since the last motion. The point under the pointer
	// is not held — it goes with the pointer — so the window moves at once and
	// the springs pull the rest of the grid after it
	double max = wm->warp_amplitude;
	double trail_x = (double)(drag->origin_x - bx);
	double trail_y = (double)(drag->origin_y - by);
	if (trail_x > max) {
		trail_x = max;
	} else if (trail_x < -max) {
		trail_x = -max;
	}
	if (trail_y > max) {
		trail_y = max;
	} else if (trail_y < -max) {
		trail_y = -max;
	}
	wlr_fx_warp_shift(drag->model, drag->trail_x - trail_x,
		drag->trail_y - trail_y);
	drag->trail_x = trail_x;
	drag->trail_y = trail_y;
	wlr_fx_warp_move(drag->model, drag->grab_x, drag->grab_y);

	// The window has really moved, so it is bent: its blurred backdrop goes
	// with it. A press that drags nothing — a click on the title bar that turns
	// into nothing — is not a drag and changes no picture
	if (!drag->moved) {
		double mx = (double)(bx - drag->origin_x);
		double my = (double)(by - drag->origin_y);
		if (mx * mx + my * my >= WARP_MOVE_PX * WARP_MOVE_PX) {
			drag->moved = true;
			warp_blur_fade(wm, client, 0.0f);
		}
	}
}

void warp_release(struct wm *wm) {
	if (wm->warp.model != NULL) {
		wlr_fx_warp_release(wm->warp.model);
		// The hand is off the window: the picture comes back from here, rather
		// than when the springs are done — the window straightens under a blur
		// that is already coming back, which is a shorter rim than a window that
		// snaps back under a blur that waits for it
		warp_blur_fade(wm, wm->warp.client, 1.0f);
	}
}

bool warp_update(struct wm *wm) {
	struct warp_drag *drag = &wm->warp;
	if (drag->model == NULL) {
		return false;
	}
	if (drag->client == NULL || drag->client->group == NULL) {
		warp_drop(wm);
		return false;
	}
	int64_t now = animation_now(wm);
	int dt = (int)(now - drag->last_ms);
	if (dt < 0) {
		dt = 0;
	} else if (dt > WARP_MAX_STEP_MS) {
		dt = WARP_MAX_STEP_MS;
	}
	drag->last_ms = now;
	// Where the window is now: the decorations are placed against its current
	// position, not against where the drag started
	int bx = 0, by = 0;
	if (!wlr_scene_node_coords(&drag->buffer->node, &bx, &by)) {
		warp_drop(wm);
		return false;
	}
	// A window dragged out of the layout is resized on the way, and the field is
	// the window's own pixels: a model left over the tile it came from stretches
	// the content over the part of that box it now covers, right over its own bar
	int width = 0, height = 0;
	warp_buffer_size(drag->buffer, &width, &height);
	// The resize drag: an edge that has moved is free to trail, the others stay
	// on the box's grid. The box moving on the screen (the left or top edge
	// dragged) holds the grid where it was on the screen first, the same way a
	// move does, and the new size is the rest the springs pull the points to
	bool resizing = drag->resizing && wm->cursor_mode == CURSOR_RESIZE;
	if (resizing) {
		double max = wm->warp_amplitude;
		double trail_x = (double)(drag->origin_x - bx);
		double trail_y = (double)(drag->origin_y - by);
		if (trail_x > max) {
			trail_x = max;
		} else if (trail_x < -max) {
			trail_x = -max;
		}
		if (trail_y > max) {
			trail_y = max;
		} else if (trail_y < -max) {
			trail_y = -max;
		}
		wlr_fx_warp_shift(drag->model, drag->trail_x - trail_x,
			drag->trail_y - trail_y);
		drag->trail_x = trail_x;
		drag->trail_y = trail_y;
	}
	if (width > 0 && height > 0 &&
			(width != drag->model_width || height != drag->model_height)) {
		wlr_fx_warp_resize(drag->model, width, height);
		drag->model_width = width;
		drag->model_height = height;
		drag->grab_x = fmin(drag->grab_x, (double)width);
		drag->grab_y = fmin(drag->grab_y, (double)height);
	}
	if (resizing) {
		uint32_t moved_edges = 0;
		if (bx != drag->origin_x) {
			moved_edges |= WLR_FX_WARP_EDGE_LEFT;
		}
		if (by != drag->origin_y) {
			moved_edges |= WLR_FX_WARP_EDGE_TOP;
		}
		if (bx + width != drag->origin_x + drag->origin_w) {
			moved_edges |= WLR_FX_WARP_EDGE_RIGHT;
		}
		if (by + height != drag->origin_y + drag->origin_h) {
			moved_edges |= WLR_FX_WARP_EDGE_BOTTOM;
		}
		wlr_fx_warp_set_pinned_edges(drag->model,
			WLR_FX_WARP_EDGE_ALL & ~moved_edges);
		// The picked point follows the pointer in the box's own pixels, which
		// move when the box origin does and change when the edge does
		double px = wm->pointer_x - bx, py = wm->pointer_y - by;
		if (px < 0) {
			px = 0;
		} else if (px > width) {
			px = width;
		}
		if (py < 0) {
			py = 0;
		} else if (py > height) {
			py = height;
		}
		wlr_fx_warp_move(drag->model, px, py);
		if (!drag->moved && (width != drag->origin_w
				|| height != drag->origin_h || bx != drag->origin_x
				|| by != drag->origin_y)) {
			drag->moved = true;
			warp_blur_fade(wm, drag->client, 0.0f);
		}
	}
	bool moving = wlr_fx_warp_step(drag->model, dt);
	// The pixels the patch left and the ones it moved to, and the next frame
	// while the springs are still pulling
	wlr_scene_buffer_warp_refresh(drag->buffer);
	// The decorations are read again every frame: the window's own frame is
	// rebuilt when its shape changes (the bar comes or goes, a radius moves) and
	// the nodes the model was on are gone with it
	warp_collect_rects(drag, drag->client, bx, by);
	warp_debug_frame(drag, bx, by);
	warp_add_shadow(drag, drag->client, bx, by);
	// The blur is set again every frame: a rebuild of the window's frame
	// replaces the node with an opaque one, a commit of the client's own makes
	// the scene's backdrop node afresh, and the fade may have moved on
	if (drag->moved) {
		warp_blur_set(drag->client, wm->warp_fade.alpha);
		warp_opaque_set(drag->client, wm->drag_opaque
			? 1.0f - wm->warp_fade.alpha : 0.0f);
	}
	for (size_t i = 0; i < drag->rects_len; i++) {
		wlr_scene_rect_warp_refresh(drag->rects[i].rect);
	}
	for (size_t i = 0; i < drag->buffers_len; i++) {
		if (drag->buffers[i].buffer != NULL) {
			wlr_scene_buffer_warp_refresh(drag->buffers[i].buffer);
		}
	}
	if (drag->client->shadow != NULL) {
		wlr_scene_shadow_warp_refresh(drag->client->shadow);
	}
	if (drag->client->glow != NULL) {
		wlr_scene_shadow_warp_refresh(drag->client->glow);
	}
	if (!moving) {
		warp_drop(wm);
		return false;
	}
	return true;
}

void warp_forget(struct wm *wm, struct client *client) {
	if (wm->warp.model != NULL && wm->warp.client == client) {
		warp_drop(wm);
	}
	// A fade on a window that is going away has no node left to write to
	if (wm->warp_fade.client == client) {
		wm->warp_fade.running = false;
		wm->warp_fade.client = NULL;
	}
}

static void warp_drop(struct wm *wm) {
	struct warp_drag *drag = &wm->warp;
	if (drag->model == NULL) {
		return;
	}
	// A window that is gone took its nodes with it (`warp_forget()` runs before
	// they are destroyed), so there is nothing to hand back
	if (drag->client != NULL) {
		// The nodes the model was left on, read again: the frame may have been
		// rebuilt since the last frame this list was filled in
		int bx = 0, by = 0;
		if (wlr_scene_node_coords(&drag->buffer->node, &bx, &by)) {
			warp_collect_rects(drag, drag->client, bx, by);
		}
		// A NULL model draws the buffer as its box again, and damages the box the
		// patch was covering on the way out
		wlr_scene_buffer_set_warp(drag->buffer, NULL);
		for (size_t i = 0; i < drag->rects_len; i++) {
			wlr_scene_rect_set_warp(drag->rects[i].rect, NULL, 0, 0);
		}
		for (size_t i = 0; i < drag->buffers_len; i++) {
			struct warp_buffer *entry = &drag->buffers[i];
			if (entry->buffer == NULL) {
				continue;
			}
			wlr_scene_buffer_set_warp(entry->buffer, NULL);
			wl_list_remove(&entry->destroy.link);
		wl_list_init(&entry->destroy.link);
			entry->buffer = NULL;
		}
		// The drag is over: the list is the next drag's to fill, and the
		// entries are not pointers to keep across it
		drag->buffers_len = 0;
		// The shadow goes back to its own box: the warp bends the shape it is
		// cast by, and a NULL model draws the box again, damaging the hull the
		// grid covered (see warp_add_shadow()). Its colour was never changed
		// while the window wobbled, but it is read from the config here anyway
		// in case the config did
		if (drag->client->shadow != NULL) {
			wlr_scene_shadow_set_warp(drag->client->shadow, NULL, 0, 0);
		}
		if (drag->client->glow != NULL) {
			wlr_scene_shadow_set_warp(drag->client->glow, NULL, 0, 0);
		}
		client_paint_shadow(drag->client);
		// The window is its box again: the blurred backdrop comes back, over
		// `drag_fade` ms if the blur was painted away at all
		warp_blur_fade(wm, drag->client, 1.0f);
		// ...and where the nodes are now that nothing is drawn through the model
		if (warp_debug_on()) {
			struct client *client = drag->client;
			int bx = 0, by = 0, tx = 0, ty = 0;
			wlr_scene_node_coords(&drag->buffer->node, &bx, &by);
			if (client->titlebar != NULL) {
				wlr_scene_node_coords(&client->titlebar->node, &tx, &ty);
			}
			fprintf(stderr, "warp drop body=%d,%d bar=%d,%d %dx%d"
				" borders=%d\n", bx, by, tx, ty,
				client->titlebar != NULL ? client->titlebar->width : 0,
				client->titlebar != NULL ? client->titlebar->height : 0,
				client->border_count);
			for (int i = 0; i < client->border_count; i++) {
				int x = 0, y = 0;
				if (client->border[i] != NULL &&
						wlr_scene_node_coords(&client->border[i]->node, &x, &y)) {
					fprintf(stderr, "warp drop border=%d,%d %dx%d\n", x, y,
						client->border[i]->width, client->border[i]->height);
				}
			}
		}
	}
	wlr_fx_warp_destroy(drag->model);
	wm->warp = (struct warp_drag){0};
}
