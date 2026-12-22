/*
 * The title bar: the strip above a floating window that names it, and the only
 * thing there is to drag the window by. Its background and buttons are scene
 * rects, the title is the text module's line, and every node lives in the
 * window's group, so moving the window moves the bar with it.
 *
 * The colours are the border's: `border_focus`/`border_unfocused` fill the bar,
 * exactly what the ring around the window is painted with, so the focus is said
 * once and the bar and the ring cannot disagree. The text is that same colour's
 * opposite — white ink on a dark bar, black on a light one — because a bar
 * painted with a red border and lettered in the same red says nothing.
 */
#include <math.h>

#include "wm.h"

#include "bar.h"
#include "text.h"

static void titlebar_sweep_build(struct client *client);
static void titlebar_sweep_place(struct client *client);
static void titlebar_paint_buttons(struct client *client);
static int titlebar_buttons_width(struct client *client, int height);
static int button_side(int height);
static int titlebar_icon_side(int height);
static int titlebar_icon_x(struct client *client, int height);
static int titlebar_text_x(struct client *client, int height);

/* The air above and below the line, and the inset of the buttons from the bar's
 * edges. The bar's height is the font's line plus twice this, unless the file
 * names a height of its own */
#define TITLEBAR_PAD 6
/* A font-less build has no line to size the bar from, and the bar is still what
 * a float is dragged by: this is its height then */
#define TITLEBAR_MIN 24
/* Between the bar's left edge and the first letter */
#define TITLEBAR_TEXT_PAD 8
/* Whether the window is drawn as a float, which is the question `titlebar =
 * float` asks: its own flag, or a workspace laid out floating, where no window
 * is the layout's whatever its flag says. `client_can_minimize()` and the
 * drags ask the same pair, and a window on that layout is a float for all of
 * them — the flag alone is a float with no bar on the one layout where every
 * window is a float. */
static bool client_drawn_floating(struct client *client) {
	return client->floating
		|| client->wm->workspaces[client->workspace - 1].layout == LAYOUT_FLOAT;
}

/* The mode the file asks for, and a rule's when it named this window: the answer
 * `client_titlebar()` starts from, and a caller that has to make room for a bar
 * it did not have asks the same question — `titlebar = float` is the mode whose
 * answer moved when the layout did, so a window on it needs the room the tile
 * never left (see arrange()). */
enum titlebar client_titlebar_mode(struct client *client) {
	return client->titlebar_rule >= 0 ? (enum titlebar)client->titlebar_rule
		: client->wm->titlebar;
}

/* Whether this window gets a bar at all, and how tall it is: the answer every
 * piece of geometry in this file and in place_client() starts from. A fullscreen
 * window is the screen and has no bar; a maximized one keeps its bar, so the
 * double click that filled the screen is also what empties it again. What the
 * border does is not asked: the bar is a handle, not a decoration, so
 * `smart_border` and a border of 0 do not take it away. */
int client_titlebar(struct client *client) {
	struct wm *wm = client->wm;
	// The layout's drag lifts a tiled window out for the length of the gesture
	// and draws it like a float, but it is not one: the press that reorders is
	// not the press that takes the window out of the tiling, and the release
	// puts it back in the order. A bar on it would be the frame of a window that
	// never became a float — and it is the bar's height that the frame, the ring
	// and the shadow grow by, so nothing is left standing where it was
	if (client->reordering) {
		return 0;
	}
	enum titlebar titlebar = client_titlebar_mode(client);
	if (titlebar == TITLEBAR_NONE
			|| client->state == WINDOW_FULLSCREEN) {
		return 0;
	}
	if (titlebar == TITLEBAR_FLOAT && !client_drawn_floating(client)) {
		return 0;
	}
	if (wm->titlebar_height > 0) {
		return wm->titlebar_height;
	}
	int line = text_height(text_font(wm->config.font));
	return line > 0 ? line + 2 * TITLEBAR_PAD : TITLEBAR_MIN;
}

/* The bar's box in the window's own coordinates: the group's origin is the
 * corner of the window's box, and the bar is above it and exactly as wide. It is
 * drawn outside the box, like the border, which is why nothing else has to know
 * about it — the layout makes room at the top instead */
static struct wlr_box titlebar_box(struct client *client, int height) {
	struct wlr_box window = client_frame_box(client);
	return (struct wlr_box){
		.x = 0,
		.y = -height,
		.width = window.width,
		.height = height,
	};
}

/* How far a row of squares at an end of the bar moves in to stay inside the
 * rounded corner: the corner radius is the shader's, and a square tucked into
 * it would cover the arc. Zero for a square bar. */
static int row_inset(float radius, int height, int side) {
	float limit = height / 2.0f;
	if (radius > limit) {
		// The radius the shader can draw on a bar this tall, which is what the
		// corner actually is
		radius = limit;
	}
	if (radius <= 0.0f) {
		return 0;
	}
	float top = (height - side) / 2.0f;
	float dy = radius > top ? radius - top : 0.0f;
	float reach = radius > dy ? sqrtf(radius * radius - dy * dy) : 0.0f;
	float inset = radius - reach;
	return inset > 0.0f ? (int)ceilf(inset) : 0;
}

/* The icon at the bar's left end: one button's square, inset from the rounded
 * top-left corner the way the buttons are from the right one */
static int titlebar_icon_side(int height) {
	return button_side(height);
}

static int titlebar_icon_x(struct client *client, int height) {
	int side = titlebar_icon_side(height);
	return TITLEBAR_TEXT_PAD
		+ row_inset((float)client->wm->corner_radii.top_left, height, side);
}

/* Where the title starts: after the icon and the air between them */
static int titlebar_text_x(struct client *client, int height) {
	return titlebar_icon_x(client, height) + titlebar_icon_side(height)
		+ TITLEBAR_TEXT_PAD;
}

/* The bar's background: the focused ring's colour, or the resting one. The ring
 * decides what that is (`wm_border_focus()`), so the two cannot disagree; the
 * gradient on top of it is `client_paint_titlebar()`'s, and it is the ring's */
static uint32_t titlebar_background(struct wm *wm, bool focused) {
	return focused ? wm_border_focus(wm) : wm->border_unfocused;
}

/* Ink that reads on that background: white on a dark bar, black on a light one.
 * A bar that is not in use is lettered more quietly than one that is — the same
 * "this is the window you are in" the ring says, said again in the text */
static uint32_t titlebar_ink(uint32_t background, bool focused) {
	int luminance = (299 * ((background >> 16) & 0xff)
		+ 587 * ((background >> 8) & 0xff)
		+ 114 * (background & 0xff)) / 1000;
	uint32_t alpha = focused ? 0xff : 0x99;
	// No ink is a colour: black with an alpha is what a dark bar's text is
	if (luminance > 140) {
		return alpha << 24;
	}
	return (alpha << 24) | 0xffffff;
}

static struct wlr_scene_rect *titlebar_button_at(struct client *client,
		int index) {
	if (index < 0 || index >= TITLEBAR_BUTTONS) {
		return NULL;
	}
	return client->titlebar_button[index];
}

/* The buttons are one order, and it is one array's: the index is where the
 * button is drawn from the bar's right end, the part is what a press means */
static enum titlebar_part titlebar_button_part(int index) {
	switch (index) {
	case 0:
		return TITLEBAR_PART_CLOSE;
	case 1:
		return TITLEBAR_PART_MAX;
	case 2:
		return TITLEBAR_PART_MINIMIZE;
	default:
		return TITLEBAR_PART_NONE;
	}
}

static int titlebar_button_index(enum titlebar_part part) {
	for (int i = 0; i < TITLEBAR_BUTTONS; i++) {
		if (titlebar_button_part(i) == part) {
			return i;
		}
	}
	return -1;
}

/* The line of text, redrawn when the window renames itself or when the focus
 * changes what colour it is. The buffer is as wide as the room between the bar's
 * left edge and the buttons, so a long title ends in an ellipsis instead of
 * running under a button; the node stays where it was put and only the picture
 * changes */
static void titlebar_draw_text(struct client *client, bool force) {
	struct wm *wm = client->wm;
	if (client->titlebar_text_node == NULL) {
		return;
	}
	const char *title = client_title(client);
	bool focused = wm->focused == client->id;
	if (!force && focused == client->titlebar_title_focused
			&& strcmp(client->titlebar_title, title) == 0) {
		return;
	}
	snprintf(client->titlebar_title, sizeof(client->titlebar_title), "%s",
		title);
	client->titlebar_title_focused = focused;

	int height = client_titlebar(client);
	struct wlr_box box = titlebar_box(client, height);
	int buttons = titlebar_buttons_width(client, height);
	int text_x = titlebar_text_x(client, height);
	int width = box.width - buttons - text_x - TITLEBAR_TEXT_PAD;
	if (width < 1) {
		return;
	}
	uint32_t ink = titlebar_ink(titlebar_background(wm, focused), focused);
	struct wlr_buffer *buffer = text_draw(text_font(wm->config.font), title,
		ink, 0x00000000, 0, width);
	if (buffer == NULL) {
		return;
	}
	wlr_scene_buffer_set_buffer(client->titlebar_text_node, buffer);
	wlr_buffer_drop(buffer);
	// The width the line is laid out for: the ellipsis is where the bar ends, and
	// a bar that gets narrower than this has to say where it ends now
	client->titlebar_title_width = width;
}

/* How wide a button is: the bar's height less the air it keeps at its edges, so
 * the two of them sit inside the bar rather than being the bar */
static int button_side(int height) {
	int side = height - 2 * TITLEBAR_PAD;
	return side < 8 ? height : side;
}

/* How far the row of buttons has to come in from the bar's right edge to stay
 * inside its rounded corner. The bar's top right radius is a quarter circle and
 * the button at the end is a circle of its own, so the tightest place is the
 * top of that button: the arc's half width there is sqrt(r^2 - (r - top)^2), and
 * the rest of the radius is what the row is short of the edge. A bar with no
 * radius is square and the row is flush, which is what it was before. */
static int button_row_inset(struct client *client, int height, int side) {
	return row_inset((float)client->wm->corner_radii.top_right, height,
		side);
}

/* How much of the bar's right end the buttons take, their inset included: where
 * the title has to stop */
static int titlebar_buttons_width(struct client *client, int height) {
	if (height <= 0 || client->titlebar_button[0] == NULL) {
		return 0;
	}
	int side = button_side(height);
	return TITLEBAR_BUTTONS * side + button_row_inset(client, height, side);
}

/* The buttons take the bar's own rounding, up to a pill: a square button in a
 * rounded bar is a shape the bar does not have, and the bar's radius is the one
 * number the rest of the frame is built from */
static void titlebar_button_round(struct client *client, struct wlr_scene_rect *rect,
		int side) {
	int radius = client->wm->corner_radii.top_right;
	if (radius <= 0) {
		return;
	}
	if (radius > side / 2) {
		radius = side / 2;
	}
	wlr_scene_rect_set_corner_radii(rect, corner_radii_all(radius));
}

/* How much of its colour a button shows when the pointer is not on it: the bar
 * underneath is what the rest of it is, so the button is there and in its own
 * colour, just quieter. The pointer is what makes it the colour the file gave */
#define TITLEBAR_BUTTON_REST 0x99

/* Whether a button is drawn at all. Close and max always do something; minimize
 * only moves a window that can leave the screen and come back from the bar, and
 * `client_can_minimize()` is that answer — the same one the press asks, so a
 * button that is offered is a button that works */
static bool titlebar_button_shown(struct client *client, int index) {
	if (titlebar_button_part(index) != TITLEBAR_PART_MINIMIZE) {
		return true;
	}
	return client_can_minimize(client->wm, client);
}

static void titlebar_button_appearance(struct wm *wm, int index, bool lit,
		float out[4]) {
	const uint32_t colours[TITLEBAR_BUTTONS] = { wm->titlebar_close_color,
		wm->titlebar_max_color, wm->titlebar_minimize_color };
	color_rgba(colours[index], out);
	if (!lit) {
		// The scene blends premultiplied colours: an alpha on its own would add
		// the button's full colour on top of the bar and fade the bar under it,
		// which is brighter, not quieter
		float alpha = out[3] * (float)TITLEBAR_BUTTON_REST / 0xff;
		for (int i = 0; i < 3; i++) {
			out[i] *= alpha;
		}
		out[3] = alpha;
	}
}

/* The buttons at the right end: close first, then max, then minimize, which puts
 * close at the corner where every bar a person has used puts it. They are built
 * with the colour the pointer left them in: the bar is rebuilt on every commit
 * of its window, and a window under a held button is a window that keeps
 * drawing */
static void titlebar_build_buttons(struct client *client, struct wlr_box box) {
	struct wm *wm = client->wm;
	int side = button_side(box.height);
	int top = box.y + (box.height - side) / 2;
	int inset = button_row_inset(client, box.height, side);
	for (int i = 0; i < TITLEBAR_BUTTONS; i++) {
		if (!titlebar_button_shown(client, i)) {
			continue;
		}
		int x = box.width - inset - (i + 1) * side;
		if (x < 0) {
			break;
		}
		float colour[4];
		titlebar_button_appearance(wm, i, client->titlebar_hover == i,
			colour);
		client->titlebar_button[i] = wlr_scene_rect_create(client->group,
			side, side, colour);
		if (client->titlebar_button[i] != NULL) {
			wlr_scene_node_set_position(&client->titlebar_button[i]->node,
				x, top);
			titlebar_button_round(client, client->titlebar_button[i], side);
		}
	}
}

/* The buttons at the right end of the bar, wherever the bar's right end is */
static void titlebar_place_buttons(struct client *client, struct wlr_box box) {
	int side = button_side(box.height);
	int top = box.y + (box.height - side) / 2;
	int inset = button_row_inset(client, box.height, side);
	for (int i = 0; i < TITLEBAR_BUTTONS; i++) {
		if (client->titlebar_button[i] == NULL
				|| !titlebar_button_shown(client, i)) {
			continue;
		}
		wlr_scene_node_set_position(&client->titlebar_button[i]->node,
			box.width - inset - (i + 1) * side, top);
	}
}

/* The slot under the window's icon, painted in the lifted plate colour and
 * turned to the pinned colour while the window is sticky. A window whose
 * application has no picture keeps the square, the same answer the bars give */
static void titlebar_paint_icon(struct client *client) {
	if (client->titlebar_icon_slot == NULL) {
		return;
	}
	float colour[4];
	if (client->sticky) {
		color_rgba(client->wm->titlebar_max_color, colour);
	} else {
		bar_slot_colour(client->wm, colour);
	}
	wlr_scene_rect_set_color(client->titlebar_icon_slot, colour);
}

static void titlebar_build_icon(struct client *client, struct wlr_box box) {
	struct wm *wm = client->wm;
	int side = titlebar_icon_side(box.height);
	if (side <= 0) {
		return;
	}
	int x = titlebar_icon_x(client, box.height);
	int top = box.y + (box.height - side) / 2;
	client->titlebar_icon_slot = wlr_scene_rect_create(client->group, side,
		side, (float[4]){0});
	if (client->titlebar_icon_slot != NULL) {
		wlr_scene_node_set_position(&client->titlebar_icon_slot->node,
			x, top);
		int radius = wm->corner_radii.top_left;
		if (radius > side / 2) {
			radius = side / 2;
		}
		if (radius > 0) {
			wlr_scene_rect_set_corner_radii(client->titlebar_icon_slot,
				corner_radii_all(radius));
		}
		titlebar_paint_icon(client);
	}
	if (client->titlebar_icon == NULL) {
		client->titlebar_icon = bar_theme_icon(wm, client_app_id(client));
	}
	client->titlebar_icon_node = wlr_scene_buffer_create(client->group,
		client->titlebar_icon);
	if (client->titlebar_icon_node != NULL) {
		wlr_scene_node_set_position(&client->titlebar_icon_node->node,
			x, top);
		if (client->titlebar_icon != NULL) {
			wlr_scene_buffer_set_dest_size(client->titlebar_icon_node,
				side, side);
			wlr_scene_node_set_enabled(&client->titlebar_icon_node->node,
				true);
		} else {
			wlr_scene_node_set_enabled(&client->titlebar_icon_node->node,
				false);
		}
	}
}

static void titlebar_place_icon(struct client *client, struct wlr_box box) {
	int side = titlebar_icon_side(box.height);
	int x = titlebar_icon_x(client, box.height);
	int top = box.y + (box.height - side) / 2;
	if (client->titlebar_icon_slot != NULL) {
		wlr_scene_rect_set_size(client->titlebar_icon_slot, side, side);
		wlr_scene_node_set_position(&client->titlebar_icon_slot->node,
			x, top);
	}
	if (client->titlebar_icon_node != NULL) {
		wlr_scene_buffer_set_dest_size(client->titlebar_icon_node,
			side, side);
		wlr_scene_node_set_position(&client->titlebar_icon_node->node,
			x, top);
	}
}

void client_titlebar_icon_update(struct client *client) {
	titlebar_paint_icon(client);
	if (client->titlebar_icon_node != NULL
			&& client->titlebar_icon == NULL) {
		client->titlebar_icon = bar_theme_icon(client->wm,
			client_app_id(client));
		if (client->titlebar_icon != NULL) {
			int side = titlebar_icon_side(client_titlebar(client));
			if (side > 0) {
				wlr_scene_buffer_set_dest_size(client->titlebar_icon_node,
					side, side);
			}
			wlr_scene_buffer_set_buffer(client->titlebar_icon_node,
				client->titlebar_icon);
			wlr_scene_node_set_enabled(&client->titlebar_icon_node->node,
				true);
		}
	}
}

/* Called with the rest of the decorations, once the window's box is known: the
 * nodes are the bar's whole self, so a resize is the bar rebuilt */

/* The band of light a bar answers the focus with: one rect in the window's own
 * group, disabled between sweeps, moved along the bar and put away at the end.
 * It is the title bar's version of `bar_focus_sweep` — the bar of a window that
 * arrives or takes the keyboard says so with light rather than with a height,
 * which above a window would be a layout change on every frame. The band is a
 * third of the bar long and travels from one end of it to the other, and no
 * further: a scene rect is not clipped to the bar, so a band that started off it
 * would light the frame beside it for the first frames */
#define TITLEBAR_SWEEP_SHARE 3

static void titlebar_sweep_build(struct client *client) {
	if (client->wm->config.titlebar_sweep <= 0) {
		return;
	}
	// White at 30%, in the colours the scene rects take: premultiplied, as
	// `color_rgba()` hands them over, or the band is a white slab rather than a
	// light over the bar. The same colour the launcher's sweep uses
	const float light[4] = SWEEP_BAND_COLOUR;
	client->titlebar_sweep = wlr_scene_rect_create(client->group, 0, 0, light);
	if (client->titlebar_sweep != NULL) {
		wlr_scene_node_set_enabled(&client->titlebar_sweep->node, false);
	}
}

static void titlebar_sweep_place(struct client *client) {
	struct wlr_scene_rect *band = client->titlebar_sweep;
	if (band == NULL) {
		return;
	}
	int height = client_titlebar(client);
	bool on = client->titlebar_sweep_running && height > 0
		&& client->wm->config.titlebar_sweep > 0;
	wlr_scene_node_set_enabled(&band->node, on);
	if (!on) {
		return;
	}
	struct wlr_box box = titlebar_box(client, height);
	int width = box.width / TITLEBAR_SWEEP_SHARE;
	if (width < 1) {
		width = 1;
	}
	int travel = box.width - width;
	if (travel < 0) {
		travel = 0;
	}
	int offset = (int)(client->titlebar_sweep_progress * travel + 0.5);
	wlr_scene_rect_set_size(band, width, box.height);
	wlr_scene_node_set_position(&band->node, box.x + offset, box.y);
}

/* The window arrived, or it took the focus: the band runs. A clock that does not
 * move is the scenario's, and the frames there are named ones */
void client_titlebar_sweep(struct client *client) {
	struct wm *wm = client->wm;
	if (wm->config.titlebar_sweep <= 0 || client->titlebar_sweep == NULL
			|| client_titlebar(client) <= 0) {
		return;
	}
	client->titlebar_sweep_running = true;
	client->titlebar_sweep_start_ms = animation_now(wm);
	client->titlebar_sweep_progress = 0.0f;
	// Placing the band is also what damages the frame it appears in
	titlebar_sweep_place(client);
}

bool titlebar_sweep_update(struct wm *wm) {
	const int64_t now = animation_now(wm);
	bool running = false;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (!client->titlebar_sweep_running) {
			continue;
		}
		int ms = wm->config.titlebar_sweep;
		float progress = 1.0f;
		if (ms > 0) {
			progress = (float)(now - client->titlebar_sweep_start_ms)
				/ (float)ms;
		}
		if (progress < 0.0f) {
			progress = 0.0f;
		}
		if (progress >= 1.0f) {
			client->titlebar_sweep_running = false;
			client->titlebar_sweep_progress = 1.0f;
			titlebar_sweep_place(client);
			continue;
		}
		client->titlebar_sweep_progress = progress;
		titlebar_sweep_place(client);
		running = true;
	}
	return running;
}

void client_titlebar_build(struct client *client) {
	int height = client_titlebar(client);
	struct wm *wm = client->wm;
	if (height <= 0 || client->group == NULL) {
		return;
	}
	struct wlr_box box = titlebar_box(client, height);
	if (box.width <= 0) {
		return;
	}

	// The bar's top corners are the window's: a rounded window with a square bar
	// above it shows two sharp corners the ring cut round
	struct fx_corner_radii radii = {0};
	if (!fx_corner_radii_is_empty(&wm->corner_radii)) {
		radii = (struct fx_corner_radii){
			.top_left = wm->corner_radii.top_left,
			.top_right = wm->corner_radii.top_right,
		};
	}
	float background[4];
	color_rgba(titlebar_background(wm, wm->focused == client->id), background);
	client->titlebar = wlr_scene_rect_create(client->group, box.width,
		box.height, background);
	if (client->titlebar != NULL) {
		wlr_scene_node_set_position(&client->titlebar->node, box.x, box.y);
		if (radii.top_left > 0 || radii.top_right > 0) {
			wlr_scene_rect_set_corner_radii(client->titlebar, radii);
		}
		// The colour it is created with is the ring's, but a ring with a gradient
		// is a gradient on the bar too, measured against the same range
		client_paint_titlebar(client);
	}

	titlebar_build_icon(client, box);
	titlebar_build_buttons(client, box);

	// The text node exists even before there is a title: the name may arrive
	// after the window is on screen, and a browser renames itself on every page
	client->titlebar_text_node = wlr_scene_buffer_create(client->group, NULL);
	if (client->titlebar_text_node != NULL) {
		wlr_scene_node_set_position(&client->titlebar_text_node->node,
			titlebar_text_x(client, height), box.y + TITLEBAR_PAD);
		client->titlebar_title[0] = '\0';
		titlebar_draw_text(client, true);
	}

	// Above the window: the bar is not part of the surface, and the surface was
	// raised by the caller before this. The icon, the buttons and the text go
	// above the bar, in the order they were made in — restated here because
	// the bar is raised last otherwise and would hide its own buttons
	if (client->titlebar != NULL) {
		wlr_scene_node_raise_to_top(&client->titlebar->node);
	}
	if (client->titlebar_icon_slot != NULL) {
		wlr_scene_node_raise_to_top(&client->titlebar_icon_slot->node);
	}
	if (client->titlebar_icon_node != NULL) {
		wlr_scene_node_raise_to_top(&client->titlebar_icon_node->node);
	}
	for (int i = 0; i < TITLEBAR_BUTTONS; i++) {
		if (client->titlebar_button[i] != NULL) {
			wlr_scene_node_raise_to_top(&client->titlebar_button[i]->node);
		}
	}
	if (client->titlebar_text_node != NULL) {
		wlr_scene_node_raise_to_top(&client->titlebar_text_node->node);
	}
	// ...and the sweep above all of it: the light falls on the bar, it does not
	// come from under the letters
	titlebar_sweep_build(client);
	titlebar_sweep_place(client);
}

/* The bar's box changed and nothing else about it did, which during a slide is
 * every frame: the same nodes, moved and resized — the two buttons to the bar's
 * new right end and the text where it was. The line is laid out for a width (the
 * ellipsis is where the bar ends), so a bar that got narrower draws it again and
 * one that got wider does not: the line it has still fits.
 *
 * `client_apply_effects()` is the other path, and it is the one that makes the
 * nodes; this one only moves them. */
void client_titlebar_resize(struct client *client) {
	if (client->titlebar == NULL) {
		return;
	}
	int height = client_titlebar(client);
	struct wlr_box box = titlebar_box(client, height);
	if (box.width <= 0) {
		return;
	}
		wlr_scene_rect_set_size(client->titlebar, box.width, box.height);
	wlr_scene_node_set_position(&client->titlebar->node, box.x, box.y);
	titlebar_place_icon(client, box);
	titlebar_place_buttons(client, box);
	if (client->titlebar_text_node == NULL) {
		return;
	}
	wlr_scene_node_set_position(&client->titlebar_text_node->node,
		titlebar_text_x(client, height), box.y + TITLEBAR_PAD);
	int buttons = titlebar_buttons_width(client, height);
	if (box.width - buttons - titlebar_text_x(client, height)
				- TITLEBAR_TEXT_PAD < client->titlebar_title_width) {
		titlebar_draw_text(client, true);
	}
}

/* The focus changed: the bar is the ring's colour, and the text dims with the
 * rest of the state */
void client_titlebar_focus(struct client *client) {
	// The focus this paint is for, and whether it is the one the previous paint
	// already answered. `client_apply_focus()` runs for every window on every
	// focus change — a click on the window that already has the focus included —
	// so asking "is this the focused id" is not the same question as "did this
	// window just take the focus"
	bool focused = client->wm->focused == client->id;
	bool gained = focused && !client->titlebar_sweep_was_focused;
	client->titlebar_sweep_was_focused = focused;

	if (client->titlebar == NULL && client->titlebar_text_node == NULL) {
		return;
	}
	// The same paint the borders got, so a gradient (or an alpha, with
	// `opacity_effects`) changes on the bar in the same pass
	client_paint_titlebar(client);
	titlebar_draw_text(client, false);
	// A bar that took the focus says it with the light as well: the window
	// arriving and the window coming to the front are the same answer, and
	// `client_apply_focus()` is the one path both go through. The window that
	// keeps the focus says nothing: its band is not restarted by a click on it
	if (gained) {
		client_titlebar_sweep(client);
	}
}

/* The window renamed itself */
void client_titlebar_update(struct client *client) {
	titlebar_draw_text(client, false);
}

/* The client whose group this node belongs to, or NULL for a node that is not a
 * window's (a layer surface, a popup of the scene's own) */
struct client *client_group_at(struct wm *wm, struct wlr_scene_node *node) {
	while (node->parent != NULL && node->parent != &wm->scene->tree) {
		node = &node->parent->node;
	}
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (&client->group->node == node) {
			return client;
		}
	}
	return NULL;
}

/* What the pointer is over, in the bar: the body (a drag) or one of the three
 * buttons. The group under the pointer says which window; the point in that
 * window's own coordinates says which part of the bar */
enum titlebar_part titlebar_at(struct wm *wm, double lx, double ly,
		struct client **out) {
	struct wlr_scene_node *node = wlr_scene_node_at(&wm->scene->tree.node, lx,
		ly, NULL, NULL);
	if (node == NULL) {
		return TITLEBAR_PART_NONE;
	}
	struct client *client = client_group_at(wm, node);
	if (client == NULL) {
		return TITLEBAR_PART_NONE;
	}
	int height = client_titlebar(client);
	if (height <= 0) {
		return TITLEBAR_PART_NONE;
	}
	int gx, gy;
	if (!wlr_scene_node_coords(&client->group->node, &gx, &gy)) {
		return TITLEBAR_PART_NONE;
	}
	struct wlr_box box = titlebar_box(client, height);
	int x = (int)lx - gx - box.x;
	int y = (int)ly - gy - box.y;
	if (x < 0 || y < 0 || x >= box.width || y >= box.height) {
		return TITLEBAR_PART_NONE;
	}
	*out = client;
	for (int i = 0; i < TITLEBAR_BUTTONS; i++) {
		struct wlr_scene_rect *rect = titlebar_button_at(client, i);
		if (rect == NULL) {
			continue;
		}
		int rx = rect->node.x;
		int ry = rect->node.y - box.y;
		if (x >= rx && x < rx + rect->width
				&& y >= ry && y < ry + rect->height) {
			return titlebar_button_part(i);
		}
	}
	int icon_side = titlebar_icon_side(height);
	int icon_x = titlebar_icon_x(client, height);
	int icon_y = (height - icon_side) / 2;
	if (icon_side > 0 && x >= icon_x && x < icon_x + icon_side
			&& y >= icon_y && y < icon_y + icon_side) {
		return TITLEBAR_PART_STICKY;
	}
	return TITLEBAR_PART_BODY;
}

/* The pointer moved: the button it is on shows its colour and every other one
 * goes back to resting. Only the windows whose answer changed are touched, so a
 * motion across a desktop with no bar in the way draws nothing */
void titlebar_hover_update(struct wm *wm, double lx, double ly) {
	struct client *bar = NULL;
	enum titlebar_part part = titlebar_at(wm, lx, ly, &bar);
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		int hover = client == bar ? titlebar_button_index(part) : -1;
		if (hover == client->titlebar_hover) {
			continue;
		}
		client->titlebar_hover = hover;
		titlebar_paint_buttons(client);
	}
}

/* Every button in the colour the pointer leaves it in */
static void titlebar_paint_buttons(struct client *client) {
	struct wm *wm = client->wm;
	for (int i = 0; i < TITLEBAR_BUTTONS; i++) {
		if (client->titlebar_button[i] == NULL) {
			continue;
		}
		float colour[4];
		titlebar_button_appearance(wm, i, client->titlebar_hover == i,
			colour);
		wlr_scene_rect_set_color(client->titlebar_button[i], colour);
	}
}

