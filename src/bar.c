/*
 * The launcher bar: see bar.h for what it is and why it is not a client.
 */
#include "wm.h"
#include "bar.h"

#include <drm_fourcc.h>
#include <stdlib.h>
#include <string.h>

#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_output_layout.h>

#include "desktop/desktop.h"
#include "icon/icon.h"
#include "text.h"

// The sweep is drawn with the icons (`bar_icons_place()`) and started from the
// focus (`bar_focus_sweep()`), and both are below the two it needs
static void bar_sweep_apply(struct wm *wm, struct output *output);
static void bar_frame_request(struct wm *wm);

/* The icon's pixels as a buffer the scene can sample, in the layout `lib/icon`
 * writes: premultiplied ARGB8888 with the rows packed. One per name, locked by
 * every output's node, so one decoding feeds the whole session. */
struct bar_image {
	struct wlr_buffer base;
	uint32_t *pixels;
	size_t stride;
};

static void bar_image_destroy(struct wlr_buffer *buffer) {
	struct bar_image *image = wl_container_of(buffer, image, base);
	free(image->pixels);
	free(image);
}

static bool bar_image_begin_access(struct wlr_buffer *buffer, uint32_t flags,
		void **data, uint32_t *format, size_t *stride) {
	struct bar_image *image = wl_container_of(buffer, image, base);
	*data = image->pixels;
	*format = DRM_FORMAT_ARGB8888;
	*stride = image->stride;
	return true;
}

static void bar_image_end_access(struct wlr_buffer *buffer) {
}

static const struct wlr_buffer_impl bar_image_impl = {
	.destroy = bar_image_destroy,
	.begin_data_ptr_access = bar_image_begin_access,
	.end_data_ptr_access = bar_image_end_access,
};

/* The pixels move into the buffer: the caller's copy is empty afterwards. */
static struct wlr_buffer *bar_image_create(struct icon_image *icon) {
	struct bar_image *image = calloc(1, sizeof(*image));
	if (image == NULL) {
		return NULL;
	}
	image->pixels = icon->pixels;
	image->stride = (size_t)icon->width * 4;
	icon->pixels = NULL;
	wlr_buffer_init(&image->base, &bar_image_impl, icon->width, icon->height);
	return &image->base;
}

/* The widest of the plate's four radii: `radius` sets all four, and
 * `corner_radii` can set them apart, and the padding is one number */
static int bar_radius(const struct wm *wm) {
	int radius = wm->corner_radii.top_left;
	if (wm->corner_radii.top_right > radius) {
		radius = wm->corner_radii.top_right;
	}
	if (wm->corner_radii.bottom_right > radius) {
		radius = wm->corner_radii.bottom_right;
	}
	if (wm->corner_radii.bottom_left > radius) {
		radius = wm->corner_radii.bottom_left;
	}
	return radius;
}

/* The space between an icon and the plate's edge: a share of the icon, so the
 * plate grows with what it holds — and never less than a rounded corner eats.
 * The plate's corner is an arc of radius r centred r in from both edges, so the
 * nearest point of the arc to the corner is `r * (1 - 1/sqrt(2))` away from it:
 * a corner inset by less than that falls outside the plate, and the icon under a
 * plate with a corner radius looks like it slipped off the plate */
int bar_padding(const struct wm *wm) {
	int padding = wm->config.icon_size / 8;
	int needed = (bar_radius(wm) * 2929 + 9999) / 10000;
	return needed > padding ? needed : padding;
}

static bool bar_vertical(const struct wm *wm) {
	return wm->config.bar_position == BAR_POSITION_LEFT
		|| wm->config.bar_position == BAR_POSITION_RIGHT;
}

// The line a module's command printed: the config's font, near-white on the
// plate, with two pixels of air around it. A module is one line, and a line
// wider than the bar is cut where the slot ends
#define BAR_MODULE_INK 0xffe6e6e6
#define BAR_MODULE_TEXT_MAX_PX 320

/* How much room the module slots take along a horizontal plate, the gap before
 * the first one included: 0 for a bar with no modules or one at a left or right
 * edge, where a line of text has nowhere to go. A module with nothing to show
 * takes no room, so the plate is as long as what is actually drawn on it */
static int bar_module_length(const struct wm *wm) {
	if (bar_vertical(wm)) {
		return 0;
	}
	int gap = wm->config.icon_size / 2;
	int length = 0;
	bool any = false;
	for (int i = 0; i < wm->config.module.count; i++) {
		struct wlr_buffer *image = wm->bar.module_image[i];
		if (image == NULL) {
			continue;
		}
		length += image->width + (any ? gap : 0);
		any = true;
	}
	return any ? gap + length : 0;
}

/* Where the icons run: the first one's offset along the edge, the distance
 * between two, and how much of the edge the run takes. A list too long for the
 * edge closes the gap rather than leaving icons outside the screen — the
 * spacing is what gives, and the icon size does not, because a smaller icon is a
 * bar that says the wrong thing */
static void bar_run(const struct wm *wm, int along, int *first, int *step,
		int *used_out) {
	int icon = wm->config.icon_size;
	int gap = icon / 2;
	int count = wm->bar.count;
	int total = count * icon + (count - 1) * gap;
	int used = icon;
	// The modules are part of the run, after the icons: the plate is the
	// whole of it, centred on the screen, so both move when a line appears.
	// A bar at a left or right edge has no room for text and says 0 here
	int extra = bar_module_length(wm);
	if (count > 1) {
		if (total > along) {
			*step = (along - icon) / (count - 1);
		} else {
			*step = icon + gap;
		}
		if (*step < 1) {
			*step = 1;
		}
		used = icon + (count - 1) * *step;
	} else {
		*step = icon;
	}
	*first = (along - used - extra) / 2;
	if (used_out != NULL) {
		*used_out = used;
	}
}

/* The plate, in layout coordinates: as long as the icons and the padding on
 * either side of them, and `icon_size` plus the padding thick across it. Not the
 * whole edge — a bar that changes length with the list is what a launcher is,
 * and a plate across the screen is wallpaper with icons on it */
static void bar_plate_box(const struct wm *wm, const struct output *output,
		struct wlr_box *out) {
	int thickness = wm->config.icon_size + 2 * bar_padding(wm);
	int padding = bar_padding(wm);
	bool vertical = bar_vertical(wm);
	int along = vertical ? output->box.height : output->box.width;
	int first = 0, step = 0, used = wm->config.icon_size;
	bar_run(wm, along, &first, &step, &used);
	int length = used + bar_module_length(wm) + 2 * padding;
	*out = output->box;
	if (vertical) {
		out->width = thickness;
		out->height = length;
		out->y = output->box.y + first - padding;
		if (wm->config.bar_position == BAR_POSITION_RIGHT) {
			out->x = output->box.x + output->box.width - thickness;
		}
	} else {
		out->height = thickness;
		out->width = length;
		out->x = output->box.x + first - padding;
		if (wm->config.bar_position == BAR_POSITION_BOTTOM) {
			out->y = output->box.y + output->box.height - thickness;
		}
	}
}

/* One icon's place, in layout coordinates: inside the plate, one padding from
 * its start along the edge */
static void bar_icon_box(const struct wm *wm, const struct output *output,
		int index, struct wlr_box *out) {
	struct wlr_box plate;
	bar_plate_box(wm, output, &plate);
	int along = bar_vertical(wm) ? plate.height : plate.width;
	int first = 0, step = 0;
	bar_run(wm, along, &first, &step, NULL);
	int across = bar_padding(wm);
	int size = wm->config.icon_size;
	if (bar_vertical(wm)) {
		out->x = plate.x + across;
		out->y = plate.y + bar_padding(wm) + index * step;
	} else {
		out->x = plate.x + bar_padding(wm) + index * step;
		out->y = plate.y + across;
	}
	out->width = size;
	out->height = size;
}

/* One module's slot: after the icons, one gap from the last of them, and the
 * line's own width. The slot is centred across the plate, because its picture is
 * a line of text and not an icon that fills the plate's thickness */
static void bar_module_box(const struct wm *wm, const struct output *output,
		int index, struct wlr_box *out) {
	struct wlr_box plate;
	bar_plate_box(wm, output, &plate);
	int first = 0, step = 0, used = wm->config.icon_size;
	bar_run(wm, plate.width, &first, &step, &used);
	int gap = wm->config.icon_size / 2;
	int x = plate.x + bar_padding(wm) + used + gap;
	for (int i = 0; i < index; i++) {
		struct wlr_buffer *before = wm->bar.module_image[i];
		if (before != NULL) {
			x += (int)before->width + gap;
		}
	}
	struct wlr_buffer *image = wm->bar.module_image[index];
	out->x = x;
	out->width = image != NULL ? (int)image->width : 0;
	out->height = image != NULL ? (int)image->height : 0;
	out->y = plate.y + (plate.height - out->height) / 2;
}

static void bar_modules_place(struct wm *wm, struct output *output) {
	for (int i = 0; i < BAR_MODULES; i++) {
		struct wlr_scene_buffer *node = output->bar_module[i];
		if (node == NULL) {
			continue;
		}
		bool on = wm->bar.module_image[i] != NULL && !bar_vertical(wm);
		wlr_scene_node_set_enabled(&node->node, on);
		if (!on) {
			continue;
		}
		struct wlr_box box;
		bar_module_box(wm, output, i, &box);
		wlr_scene_node_set_position(&node->node, box.x, box.y);
	}
}

/* The place of a name whose picture the theme does not have: the plate's colour
 * lifted a shade — premultiplied, like every colour the scene draws — so a slot
 * with no icon still reads as a place to press */
static void bar_slot_colour(const struct wm *wm, float out[4]) {
	color_rgba(wm->config.bar_color, out);
	const float lift = 0.18f;
	for (int i = 0; i < 3; i++) {
		out[i] += (out[3] - out[i]) * lift;
	}
}

/* How far from an icon's middle the swell reaches, as a factor of `icon_size`:
 * one and a half icons is the one under the pointer and its two neighbours,
 * which is a wave rather than a bar that changed height */
#define BAR_WAVE_REACH 1.5

/* How far one icon's swell has to go: 1 under the pointer, 0 at `BAR_WAVE_REACH`
 * away, and squared so the swell leaves the icon's edge without a step. It is
 * read from where the pointer is along the plate, not from which icon it is on —
 * a pointer in the gap between two icons is a pointer between them, and both
 * grow — and it is the box of the icon on the pointer's own output, because that
 * is the bar the pointer is on. 0 is off the plate and off every bar */
static double bar_wave_target(struct wm *wm, int index) {
	struct wlr_output *wlr_output = wlr_output_layout_output_at(
		wm->output_layout, wm->pointer_x, wm->pointer_y);
	if (wlr_output == NULL) {
		return 0.0;
	}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->wlr_output != wlr_output || output->bar_tree == NULL) {
			continue;
		}
		struct wlr_box box;
		bar_icon_box(wm, output, index, &box);
		bool vertical = bar_vertical(wm);
		double pointer = vertical ? wm->pointer_y : wm->pointer_x;
		double middle = vertical ? box.y + box.height / 2.0
				: box.x + box.width / 2.0;
		double reach = BAR_WAVE_REACH * wm->config.icon_size;
		double distance = pointer > middle ? pointer - middle : middle - pointer;
		if (distance >= reach) {
			return 0.0;
		}
		double fall = 1.0 - distance / reach;
		return fall * fall;
	}
	return 0.0;
}

/* How big one icon is drawn, as a factor of `icon_size`, when its swell is `amp`
 * out. `amp` is the icon's own ramp (`bar_update()`), and `box` is the icon's
 * resting place, because a grown icon's middle is not its middle any more.
 * Nothing is cached: a frame that does not move the pointer does not change a
 * picture */
static double bar_wave_scale(const struct wm *wm, int index,
		const struct wlr_box *box) {
	double amp = wm->bar.pop[index];
	double grow = wm->config.bar_grow / 100.0;
	if (amp <= 0.0 || grow <= 0.0) {
		return 1.0;
	}
	double pointer = bar_vertical(wm) ? wm->pointer_y : wm->pointer_x;
	double middle = bar_vertical(wm) ? box->y + box->height / 2.0
			: box->x + box->width / 2.0;
	double reach = BAR_WAVE_REACH * wm->config.icon_size;
	double distance = pointer > middle ? pointer - middle : middle - pointer;
	if (distance >= reach) {
		return 1.0;
	}
	double fall = 1.0 - distance / reach;
	return 1.0 + grow * amp * fall * fall;
}

/* The glow a press starts: how big the picture is drawn at its brightest, as a
 * factor of the icon, and how much of it shows. A halo of the icon's own shape
 * around the icon, not a second icon on top of it — the colour is the
 * program's, which is what makes it read as that icon lighting up */
#define BAR_GLOW_GROW 0.9
#define BAR_GLOW_ALPHA 0.55

/* How far the glow of the press on this icon has come, 0 when there is none: 1
 * on the press and down from there, squared so the bar is bright for the first
 * frames and a rim at the end — a light going out is not a rectangle that
 * shrinks evenly. Read from the clock every frame and kept in `bar.glow` by
 * `bar_update()`, so the frame that ends a glow is a frame that puts the node
 * away. A press on a bar with no `bar_glow` line is the program alone */
static double bar_glow_amp(const struct wm *wm, int index) {
	int ms = wm->config.bar_glow;
	if (ms <= 0 || !wm->bar.glow_on[index]) {
		return 0.0;
	}
	double t = (double)(animation_now((struct wm *)wm)
			- wm->bar.glow_since[index]) / ms;
	if (t >= 1.0) {
		return 0.0;
	}
	if (t < 0.0) {
		t = 0.0;
	}
	double remaining = 1.0 - t;
	return remaining * remaining;
}

/* The box an icon is drawn in: its resting box grown by the swell, and anchored
 * at the plate's outer edge instead of grown around its own middle. The bar is a
 * shelf, and an icon that grows both ways leaves it on both sides — the half
 * outside the screen is not drawn at all, so the swell reads as an icon that
 * hangs off the plate rather than one that rises out of it. Anchored at the edge
 * it grows out of the bar and into the screen (up for a bar at the bottom, down
 * for one at the top, inwards for one at a side) and a little to either side,
 * which is the sideways part of the wave. */
static void bar_icon_drawn(const struct wm *wm, int index,
		const struct wlr_box *box, struct wlr_box *drawn) {
	double scale = bar_wave_scale(wm, index, box);
	int size = (int)(box->width * scale + 0.5);
	int across = (size - box->width) / 2;
	*drawn = (struct wlr_box){
		.x = box->x,
		.y = box->y,
		.width = size,
		.height = size,
	};
	switch (wm->config.bar_position) {
	case BAR_POSITION_BOTTOM:
		drawn->x = box->x - across;
		drawn->y = box->y + box->height - size;
		break;
	case BAR_POSITION_TOP:
		drawn->x = box->x - across;
		break;
	case BAR_POSITION_LEFT:
		drawn->y = box->y - across;
		break;
	case BAR_POSITION_RIGHT:
		drawn->x = box->x + box->width - size;
		drawn->y = box->y - across;
		break;
	}
}

static void bar_icons_place(struct wm *wm, struct output *output) {
	for (int i = 0; i < wm->bar.count; i++) {
		struct wlr_scene_buffer *node = output->bar_icon[i];
		if (node == NULL) {
			continue;
		}
		struct wlr_box box;
		bar_icon_box(wm, output, i, &box);
		// The swell grows the icon out of the plate's edge, and the plate does
		// not move: the icon is allowed out of it, which is what makes the wave
		// read as a wave and not as a bar that changed height
		struct wlr_box drawn;
		bar_icon_drawn(wm, i, &box, &drawn);
		wlr_scene_buffer_set_dest_size(node, drawn.width, drawn.height);
		wlr_scene_node_set_position(&node->node, drawn.x, drawn.y);
		// The halo goes around the icon as it is drawn, not around its resting
		// box: a swelled icon with a glow at its rest size is a ring the icon
		// has already grown out of
		struct wlr_scene_buffer *glow = output->bar_glow[i];
		if (glow == NULL) {
			continue;
		}
		double amp = wm->bar.glow[i];
		bool on = amp > 0.0;
		wlr_scene_node_set_enabled(&glow->node, on);
		if (!on) {
			continue;
		}
		int size = (int)(box.width * (1.0 + BAR_GLOW_GROW * amp) + 0.5);
		int around = (size - box.width) / 2;
		wlr_scene_buffer_set_dest_size(glow, size, size);
		wlr_scene_buffer_set_opacity(glow, (float)(BAR_GLOW_ALPHA * amp));
		wlr_scene_node_set_position(&glow->node, drawn.x - around,
				drawn.y - around);
	}
	// The sweep is above the icons: it is a light falling on the bar, not a
	// thing behind it
	bar_sweep_apply(wm, output);
	for (int i = 0; i < wm->bar.count; i++) {
		struct wlr_scene_rect *slot = output->bar_slot[i];
		if (slot == NULL) {
			continue;
		}
		struct wlr_box box;
		bar_icon_box(wm, output, i, &box);
		wlr_scene_rect_set_size(slot, box.width, box.height);
		wlr_scene_node_set_position(&slot->node, box.x, box.y);
	}
}

void bar_output_place(struct wm *wm, struct output *output) {
	if (output->bar_tree == NULL) {
		return;
	}
	struct wlr_box plate;
	bar_plate_box(wm, output, &plate);
	wlr_scene_rect_set_size(output->bar_plate, plate.width, plate.height);
	wlr_scene_node_set_position(&output->bar_plate->node, plate.x, plate.y);
	bar_icons_place(wm, output);
	bar_modules_place(wm, output);
}

/* A module printed a line, or printed nothing: the slot's picture is drawn
 * again, and the plate and the other slots move if its width changed. The buffer
 * is the module's own reference — the outputs' nodes take their own — because
 * the slot's place is its width */
void bar_module_text(struct wm *wm, int index, const char *text) {
	if (index < 0 || index >= BAR_MODULES) {
		return;
	}
	if (wm->bar.module_image[index] != NULL) {
		wlr_buffer_drop(wm->bar.module_image[index]);
		wm->bar.module_image[index] = NULL;
	}
	if (text != NULL && text[0] != '\0') {
		struct wlr_buffer *buffer = text_draw(text_font(wm->config.font),
			text, BAR_MODULE_INK, 0x00000000, 2, BAR_MODULE_TEXT_MAX_PX);
		wm->bar.module_image[index] = buffer;
	}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->bar_tree == NULL) {
			continue;
		}
		if (output->bar_module[index] != NULL) {
			wlr_scene_buffer_set_buffer(output->bar_module[index],
				wm->bar.module_image[index]);
		}
		bar_output_place(wm, output);
	}
}

void bar_output_remove(struct output *output) {
	if (output->bar_tree != NULL) {
		wlr_scene_node_destroy(&output->bar_tree->node);
		output->bar_tree = NULL;
	}
	output->bar_plate = NULL;
	output->bar_sweep = NULL;
	for (int i = 0; i < BAR_ENTRIES; i++) {
		output->bar_icon[i] = NULL;
		output->bar_glow[i] = NULL;
		output->bar_slot[i] = NULL;
	}
	for (int i = 0; i < BAR_MODULES; i++) {
		output->bar_module[i] = NULL;
	}
}

/* Px outside the drawn plate the pointer still counts as on it. Not
 * `bar_hover`: that number is the strip that summons a bar that is away, and a
 * bar that is out answers over its own pixels plus a hair, because a pointer a
 * pixel off the plate is a plate that jumps away from under it */
#define BAR_GRACE 2

/* The strip that summons a bar that is away: `bar_hover` px of the screen's
 * edge, as long as the plate. This is the whole of what the pointer can do to a
 * hidden bar, and the reason the number is not added to the plate: a plate is
 * `icon_size` plus padding thick, so a margin on top of it is a strip the height
 * of a window's toolbar — 5 px of `bar_hover` would be 65 px of screen that a
 * click cannot reach.
 * The strip runs along the plate and not along the edge, because the two boxes
 * that carry the bar have to meet: a bar that is out answers over its plate, so
 * a strip longer than the plate is a place where the pointer summons the bar and
 * then stands outside it — the bar goes, the strip brings it back, and a pointer
 * held beside the plate is a bar that jumps for as long as it is held there */
static void bar_summon_box(const struct wm *wm, const struct output *output,
		struct wlr_box *out) {
	struct wlr_box plate;
	bar_plate_box(wm, output, &plate);
	*out = plate;
	int hover = wm->config.bar_hover;
	if (hover <= 0) {
		// Nothing: a bar with no strip is summoned by nothing but its own
		// `bar_place` line and a window going away
		out->width = 0;
		out->height = 0;
		return;
	}
	struct wlr_box screen = output->box;
	switch (wm->config.bar_position) {
	case BAR_POSITION_BOTTOM:
		out->y = screen.y + screen.height - hover;
		out->height = hover;
		break;
	case BAR_POSITION_TOP:
		out->y = screen.y;
		out->height = hover;
		break;
	case BAR_POSITION_LEFT:
		out->x = screen.x;
		out->width = hover;
		break;
	case BAR_POSITION_RIGHT:
		out->x = screen.x + screen.width - hover;
		out->width = hover;
		break;
	}
}

/* The box a bar that is out answers for: the plate and `BAR_GRACE` of slack. */
static void bar_live_box(const struct wm *wm, const struct output *output,
		struct wlr_box *out) {
	bar_plate_box(wm, output, out);
	out->x -= BAR_GRACE;
	out->y -= BAR_GRACE;
	out->width += 2 * BAR_GRACE;
	out->height += 2 * BAR_GRACE;
}

/* Whether the pointer is where a bar's own box is, given a bar that is out */
static bool bar_plate_under(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->bar_tree == NULL) {
			continue;
		}
		struct wlr_box box;
		bar_live_box(wm, output, &box);
		if (wlr_box_contains_point(&box, wm->pointer_x, wm->pointer_y)) {
			return true;
		}
	}
	return false;
}

/* The pointer is where a bar that is out can be reached, or in the strip of a
 * bar that is away: that is what brings it out, and what keeps a window from
 * pushing it away while a person is reaching for an icon. A bar that is away
 * answers only over the strip, so the plate's own height is not a zone that
 * eats the bottom of every window */
static bool bar_pointer_on(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->bar_tree == NULL) {
			continue;
		}
		struct wlr_box zone;
		if (wm->bar.progress >= 1.0) {
			bar_live_box(wm, output, &zone);
		} else {
			bar_summon_box(wm, output, &zone);
		}
		if (wlr_box_contains_point(&zone, wm->pointer_x, wm->pointer_y)) {
			return true;
		}
	}
	return false;
}

/* Where the window is drawn, and how big: `client_frame_box()` answers the size
 * in the group's own coordinates — it starts at the box and the frame may reach
 * outside it — so the position is the group's, and the bar above the window is
 * part of what is drawn over the bar. A window's own box is not enough: a float
 * parked over the bar has one, and the frame around it is what a person sees */
static bool client_covers(const struct client *client,
		const struct wlr_box *zone) {
	int x, y;
	if (!wlr_scene_node_coords(&client->group->node, &x, &y)) {
		return false;
	}
	struct wlr_box frame = client_frame_box((struct client *)client);
	int title = client_titlebar((struct client *)client);
	frame.x = x;
	frame.y = y - title;
	frame.height += title;
	struct wlr_box overlap;
	return wlr_box_intersection(&overlap, &frame, zone);
}

/* A window that covers the plate: the bar goes away rather than drawing over
 * what a person is reading. The plate and not the strip — a window that reaches
 * the screen's edge is a window under the bar, and one that stops a pixel above
 * it is not — and not the plate's grace either: the slack is for the pointer,
 * which is one pixel wide, not for a window that has an edge to itself. Only
 * when the pointer is not on the bar — the two rules in that order are the whole
 * of what "auto-hide" is here */
static bool bar_window_on(struct wm *wm) {
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (!client_visible(wm, client)) {
			continue;
		}
		struct output *output;
		wl_list_for_each(output, &wm->outputs, link) {
			if (output->bar_tree == NULL) {
				continue;
			}
			struct wlr_box plate;
			bar_plate_box(wm, output, &plate);
			if (client_covers(client, &plate)) {
				return true;
			}
		}
	}
	return false;
}

/* The bar pushed out of the screen by `(1 - progress)` of its thickness: the
 * slide is the tree's position, so the icons and the plate move together and no
 * node's own place is touched */
static void bar_offset_apply(struct wm *wm, struct output *output) {
	if (output->bar_tree == NULL) {
		return;
	}
	double hidden = 1.0 - wm->bar.progress;
	int distance = (int)(hidden * (wm->config.icon_size + 2 * bar_padding(wm))
		+ 0.5);
	int dx = 0, dy = 0;
	switch (wm->config.bar_position) {
	case BAR_POSITION_BOTTOM:
		dy = distance;
		break;
	case BAR_POSITION_TOP:
		dy = -distance;
		break;
	case BAR_POSITION_LEFT:
		dx = -distance;
		break;
	case BAR_POSITION_RIGHT:
		dx = distance;
		break;
	}
	wlr_scene_node_set_position(&output->bar_tree->node, dx, dy);
	wlr_scene_node_set_enabled(&output->bar_tree->node, wm->bar.progress > 0);
}

/* The icon the pointer is on, in the boxes the icons have at rest: the swell is
 * drawn around them and is not what the pointer has to hit, or the wave would
 * move out from under it. -1 when the pointer is not on one */
static int bar_icon_under(struct wm *wm) {
	if (wm->bar.count == 0 || wm->bar.progress < 1.0) {
		return -1;
	}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->bar_tree == NULL) {
			continue;
		}
		for (int i = 0; i < wm->bar.count; i++) {
			struct wlr_box box;
			bar_icon_box(wm, output, i, &box);
			if (wlr_box_contains_point(&box, wm->pointer_x, wm->pointer_y)) {
				return i;
			}
		}
	}
	return -1;
}

/* One frame of the bar's slide. The target is read from the pointer and from the
 * windows every frame rather than kept as events, because the two answers are
 * cheap and a missed event is a bar stuck out or stuck away. Returns whether the
 * slide still has somewhere to go. */
bool bar_update(struct wm *wm) {
	if (wm->bar.count == 0) {
		return false;
	}
	double target = bar_pointer_on(wm) || !bar_window_on(wm) ? 1.0 : 0.0;
	if (target != wm->bar.target) {
		wm->bar.target = target;
		wm->bar.from = wm->bar.progress;
		wm->bar.since = animation_now(wm);
	}
	int duration = wm->animation_ms[ANIMATION_BAR];
	double progress = wm->bar.target;
	if (duration > 0) {
		double t = (double)(animation_now(wm) - wm->bar.since) / duration;
		if (t < 0) {
			t = 0;
		} else if (t > 1) {
			t = 1;
		}
		// The clock's ease-out cubic, the curve the other animations use
		double curve = 1 - (1 - t) * (1 - t) * (1 - t);
		progress = wm->bar.from + (wm->bar.target - wm->bar.from) * curve;
	}
	if (progress != wm->bar.progress) {
		wm->bar.progress = progress;
		struct output *output;
		wl_list_for_each(output, &wm->outputs, link) {
			bar_offset_apply(wm, output);
		}
	}

	// The wave, on the same frames and the same clock, one icon at a time: how
	// far each icon's swell has come. The pointer landing on another icon — or
	// coming onto the plate at all, in a gap as well — is the pop: every icon's
	// ramp starts again from where it was, so the icon the pointer arrived on
	// springs up a little past its size and settles back
	bool on_plate = bar_plate_under(wm);
	int under = bar_icon_under(wm);
	if (under != wm->bar.under || on_plate != wm->bar.on_plate) {
		wm->bar.under = under;
		wm->bar.on_plate = on_plate;
		for (int i = 0; i < wm->bar.count; i++) {
			wm->bar.pop_from[i] = wm->bar.pop[i];
		}
		wm->bar.pop_since = animation_now(wm);
	}
	bool popping = false, changed = false;
	// The glow a press started: one ramp per icon on the same clock, and the
	// value is kept so the frame that ends it is a frame that draws — a halo
	// left at its last brightness is a press that never stopped
	bool glowing = false;
	for (int i = 0; i < wm->bar.count; i++) {
		double amp = bar_glow_amp(wm, i);
		if (amp != wm->bar.glow[i]) {
			wm->bar.glow[i] = amp;
			changed = true;
		}
		if (amp > 0.0) {
			glowing = true;
		} else {
			wm->bar.glow_on[i] = false;
		}
	}
	for (int i = 0; i < wm->bar.count; i++) {
		// The swell is the pointer on the plate, not the pointer on an icon:
		// it is the position along the plate that says how big each icon is,
		// and the pointer is on the plate everywhere between two icons too
		double want = on_plate ? bar_wave_target(wm, i) : 0.0;
		double amp = want;
		if (duration > 0 && wm->bar.pop[i] != want) {
			double t = (double)(animation_now(wm) - wm->bar.pop_since)
					/ duration;
			if (t < 0) {
				t = 0;
			} else if (t > 1) {
				t = 1;
			}
			// Ease-out back: a little past the size and back. The clock's
			// plain ease-out only slows down, and an icon that only slows
			// down is an icon that moves, not one that springs out of the
			// bar — the overshoot is the pop. The way out is the same
			// curve, so an icon leaving shrinks away instead of falling
			double back = t - 1.0;
			double curve = 1.0 + 2.70158 * back * back * back
					+ 1.70158 * back * back;
			amp = wm->bar.pop_from[i]
					+ (want - wm->bar.pop_from[i]) * curve;
			if (amp < 0.0) {
				amp = 0.0;
			}
		}
		if (amp != wm->bar.pop[i]) {
			wm->bar.pop[i] = amp;
			changed = true;
		}
		if (amp != want) {
			popping = true;
		}
	}
	// The scale follows the pointer, so a pointer that moved is icons to place
	// even when the ramp has nowhere to go: no node is built for it, and the
	// frame is already being drawn because the cursor moved
	bool moved = !wm->bar.placed || wm->pointer_x != wm->bar.placed_x
			|| wm->pointer_y != wm->bar.placed_y;
	if (changed || moved) {
		wm->bar.placed = true;
		wm->bar.placed_x = wm->pointer_x;
		wm->bar.placed_y = wm->pointer_y;
		struct output *output;
		wl_list_for_each(output, &wm->outputs, link) {
			bar_icons_place(wm, output);
		}
	}
	// The sweep a focus change started: the band crosses the plate once, on the
	// same clock as everything else, and its rect is put away at the end. A
	// sweep that is over asks for no frame, so a bar nobody is touching draws
	// nothing for it
	bool sweeping = wm->bar.sweeping;
	if (sweeping) {
		int ms = wm->config.bar_focus_sweep;
		double t = (double)(animation_now(wm) - wm->bar.sweep_since) / ms;
		if (t >= 1.0) {
			wm->bar.sweeping = false;
			sweeping = false;
		} else {
			wm->bar.sweep = t < 0.0 ? 0.0 : t;
		}
		struct output *output;
		wl_list_for_each(output, &wm->outputs, link) {
			bar_sweep_apply(wm, output);
		}
	}
	return wm->bar.progress != wm->bar.target || popping || sweeping || glowing;
}

void bar_raise(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->bar_tree != NULL) {
			wlr_scene_node_raise_to_top(&output->bar_tree->node);
		}
	}
}

void bar_finish(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		bar_output_remove(output);
	}
	for (int i = 0; i < BAR_ENTRIES; i++) {
		if (wm->bar.image[i] != NULL) {
			wlr_buffer_drop(wm->bar.image[i]);
			wm->bar.image[i] = NULL;
		}
	}
	for (int i = 0; i < BAR_MODULES; i++) {
		if (wm->bar.module_image[i] != NULL) {
			wlr_buffer_drop(wm->bar.module_image[i]);
			wm->bar.module_image[i] = NULL;
		}
	}
	wm->bar.count = 0;
}

/* The band of light a focus change sends across the plate. One rect per output,
 * disabled between sweeps, moved along the plate's own axis and put away at the
 * end: no node is built for it, and a bar at rest has one disabled node more
 * than it had before the sweep existed. The band is a third of the plate long
 * and travels from one end of the plate to the other, and no further: a scene
 * rect is not clipped to the plate, so a band that started off it would light
 * the window above the bar for the first frames */
#define BAR_SWEEP_SHARE 3
static void bar_sweep_apply(struct wm *wm, struct output *output) {
	if (output->bar_sweep == NULL) {
		return;
	}
	bool on = wm->bar.sweeping && wm->config.bar_focus_sweep > 0;
	wlr_scene_node_set_enabled(&output->bar_sweep->node, on);
	if (!on) {
		return;
	}
	struct wlr_box plate;
	bar_plate_box(wm, output, &plate);
	bool vertical = bar_vertical(wm);
	int along = vertical ? plate.height : plate.width;
	int across = vertical ? plate.width : plate.height;
	int band = along / BAR_SWEEP_SHARE;
	if (band < 1) {
		band = 1;
	}
	int travel = along - band;
	if (travel < 0) {
		travel = 0;
	}
	int offset = (int)(wm->bar.sweep * travel + 0.5);
	if (vertical) {
		wlr_scene_rect_set_size(output->bar_sweep, across, band);
		wlr_scene_node_set_position(&output->bar_sweep->node, plate.x,
				plate.y + offset);
	} else {
		wlr_scene_rect_set_size(output->bar_sweep, band, across);
		wlr_scene_node_set_position(&output->bar_sweep->node,
				plate.x + offset, plate.y);
	}
}

void bar_focus_sweep(struct wm *wm) {
	if (wm->bar.count == 0 || wm->config.bar_focus_sweep <= 0) {
		return;
	}
	wm->bar.sweeping = true;
	wm->bar.sweep = 0.0;
	wm->bar.sweep_since = animation_now(wm);
	bar_frame_request(wm);
}

bool bar_output_add(struct wm *wm, struct output *output) {
	// A bar belongs to a screen that draws. `monitor <name> off` keeps the
	// output in the list — the cable is still there and `monitor on` has to
	// find it — but takes it out of the layout and out of the scene, and a bar
	// built for it is a tree nothing places: its box stays 0x0, so its plate is
	// nothing at the origin of the layout, while its icons and its hit zone sit
	// in the corner of the screen that *is* on. The zone answers the pointer
	// from there, so the corner summons the real bar. `output_attach()` is the
	// caller that adds one as a screen comes on, and it does it after the scene
	// output exists, so a screen with no scene output is a screen not drawing
	if (output->scene_output == NULL) {
		return false;
	}
	if (wm->bar.count == 0 || output->bar_tree != NULL) {
		return false;
	}
	struct wlr_scene_tree *tree = wlr_scene_tree_create(&wm->scene->tree);
	if (tree == NULL) {
		return false;
	}
	output->bar_tree = tree;
	float color[4];
	color_rgba(wm->config.bar_color, color);
	output->bar_plate = wlr_scene_rect_create(tree, 0, 0, color);
	if (output->bar_plate == NULL) {
		bar_output_remove(output);
		return false;
	}
	// The plate's corners are the windows': one `radius` for everything the
	// compositor draws, or a rounded window next to a square plate
	if (!corner_radii_is_empty(wm->corner_radii)) {
		wlr_scene_rect_set_corner_radii(output->bar_plate,
				wm->corner_radii);
	}
	for (int i = 0; i < wm->bar.count; i++) {
		// A name whose picture the theme does not have keeps its slot: the
		// click is the program, and the others do not move. The slot is a
		// square a shade lighter than the plate — an empty gap reads as a
		// name the bar skipped, which is the one thing it did not do
		if (wm->bar.image[i] == NULL) {
			float slot[4];
			bar_slot_colour(wm, slot);
			output->bar_slot[i] = wlr_scene_rect_create(tree,
				wm->config.icon_size, wm->config.icon_size, slot);
			if (output->bar_slot[i] == NULL) {
				bar_output_remove(output);
				return false;
			}
			if (!corner_radii_is_empty(wm->corner_radii)) {
				wlr_scene_rect_set_corner_radii(output->bar_slot[i],
						wm->corner_radii);
			}
			continue;
		}
		// Before the icon, so the halo is under it: the picture shows around
		// the icon, which is what a glow is, and the icon stays whole
		output->bar_glow[i] = wlr_scene_buffer_create(tree, wm->bar.image[i]);
		if (output->bar_glow[i] == NULL) {
			bar_output_remove(output);
			return false;
		}
		wlr_scene_buffer_set_opacity(output->bar_glow[i], 0.0f);
		wlr_scene_node_set_enabled(&output->bar_glow[i]->node, false);
		output->bar_icon[i] = wlr_scene_buffer_create(tree, wm->bar.image[i]);
		if (output->bar_icon[i] == NULL) {
			bar_output_remove(output);
			return false;
		}
	}
	for (int i = 0; i < BAR_MODULES; i++) {
		// A module's line, after the icons and below the sweep. Its picture
		// is shared by every output: one drawing, N screens
		output->bar_module[i] = wlr_scene_buffer_create(tree,
			wm->bar.module_image[i]);
		if (output->bar_module[i] == NULL) {
			bar_output_remove(output);
			return false;
		}
		wlr_scene_node_set_enabled(&output->bar_module[i]->node,
			wm->bar.module_image[i] != NULL && !bar_vertical(wm));
	}
	// Last, so it is above the plate and the icons, and disabled: the light is
	// a sweep the focus starts, and a bar nobody has moved the focus on is dark
	const float light[4] = SWEEP_BAND_COLOUR;
	output->bar_sweep = wlr_scene_rect_create(tree, 0, 0, light);
	if (output->bar_sweep == NULL) {
		bar_output_remove(output);
		return false;
	}
	wlr_scene_node_set_enabled(&output->bar_sweep->node, false);
	bar_output_place(wm, output);
	bar_offset_apply(wm, output);
	bar_raise(wm);
	return true;
}

/* The theme the entries' pictures come from: the config's `icon_theme`, or the
 * one the desktop is set to (`gtk-icon-theme-name`), or `hicolor`, which every
 * theme inherits. The same rule the message plate's icons follow. */
static void bar_theme_name(struct wm *wm, char *out, size_t len) {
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

/* The picture for one entry: its `Icon=` in the theme, or the name it was listed
 * under, which is how a bar usually names a program. False when neither is
 * there, which is a bar with an empty slot and not an error: `firefox` is a
 * `.desktop` file, its icon is a theme's business. */
static bool bar_icon_lookup(struct wm *wm, const struct icon_theme *theme,
		int index, struct wlr_buffer **out) {
	const struct desktop_entry *entry = &wm->bar.entry[index];
	char err[ICON_MESSAGE_MAX] = "";
	char name[ICON_NAME_MAX];
	snprintf(name, sizeof(name), "%s",
			entry->icon[0] != '\0' ? entry->icon : entry->id);
	struct icon_image image;
	if (!icon_lookup(theme, name, wm->config.icon_size, &image, err,
			sizeof(err))) {
		wlr_log(WLR_INFO, "wet: the bar has no icon for %s (%s)", entry->id,
			err);
		return false;
	}
	struct wlr_buffer *buffer = bar_image_create(&image);
	if (buffer == NULL) {
		icon_image_fini(&image);
		return false;
	}
	*out = buffer;
	return true;
}

/* The next frame is what puts the bar where it belongs: `bar_update()` reads the
 * pointer and the windows every frame and slides it. A reload can leave nothing
 * else to draw — the file changed, the scene did not — and a bar that waits for
 * the pointer to move is a bar that is away until it is poked at, which is not
 * what a file with no window on the bar asks for */
static void bar_frame_request(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->scene_output == NULL) {
			continue;
		}
		pixman_region32_t whole;
		pixman_region32_init_rect(&whole, 0, 0, output->wlr_output->width,
			output->wlr_output->height);
		wlr_scene_output_damage(output->scene_output, &whole);
		pixman_region32_fini(&whole);
	}
}

void bar_start(struct wm *wm) {
	// The old bar goes first: a reload can change the list, the size or the
	// edge, and every one of those is the nodes
	bar_finish(wm);
	// No names and no place are the same answer: nothing to draw. A file with
	// no `bar_place` line has no bar — not a bar that is away, with a strip
	// that answers the pointer and nothing on the screen it belongs to
	if (wm->config.bar.count == 0 || !wm->config.bar_shown) {
		return;
	}
	int line = config_key_line(&wm->config, "bar");
	char err[DESKTOP_MESSAGE_MAX] = "";
	// A name with no entry is dropped and the rest of the bar is drawn: one
	// word typed wrong used to take every other icon with it, and the only
	// sign was a log line nobody sees when the compositor is started by a
	// session manager. The entries are kept packed, so the icon, the place and
	// the click all read the same index
	int kept = 0;
	for (int i = 0; i < wm->config.bar.count; i++) {
		if (!desktop_find(wm->config.bar.name[i], &wm->bar.entry[kept], err,
				sizeof(err))) {
			// The line, because the list is one line and a name is one
			// word of it: without the line a person reads the message and
			// still has to find the line
			char message[DESKTOP_MESSAGE_MAX + DESKTOP_ID_MAX + 32];
			if (line > 0) {
				snprintf(message, sizeof(message),
					"line %d: bar = %s: %s", line,
					wm->config.bar.name[i], err);
			} else {
				snprintf(message, sizeof(message), "bar = %s: %s",
					wm->config.bar.name[i], err);
			}
			wlr_log(WLR_ERROR, "wet: %s", message);
			// On screen as well: the bar is drawn without this name,
			// and nothing else would say which one went
			notify_show(wm, message, NOTIFY_NORMAL, NULL);
			continue;
		}
		kept++;
	}
	if (kept == 0) {
		wlr_log(WLR_ERROR, "wet: no launcher bar");
		return;
	}
	char theme_name[ICON_THEME_MAX];
	bar_theme_name(wm, theme_name, sizeof(theme_name));
	struct icon_theme theme;
	if (!icon_theme_load(&theme, theme_name, err, sizeof(err))) {
		wlr_log(WLR_INFO, "wet: no icon theme %s (%s): the bar is boxes",
			theme_name, err);
	} else {
		for (int i = 0; i < kept; i++) {
			bar_icon_lookup(wm, &theme, i, &wm->bar.image[i]);
		}
		icon_theme_fini(&theme);
	}
	// Counted last: the outputs that are already on draw the bar they see, and
	// the ones that come later find it here. A bar starts out: the pointer is
	// at its edge or it is not, and the next frame says so
	wm->bar.count = kept;
	// Where it belongs, now: a reload is not a slide, and the two questions are
	// answerable here — the pointer is where it is and the windows are where they
	// are. Left to the next frame, the bar would be a `progress` of 0 until
	// something else drew: a file edit with no window over the bar would look
	// like a bar that is gone until it is poked at
	double target = bar_pointer_on(wm) || !bar_window_on(wm) ? 1.0 : 0.0;
	wm->bar.progress = target;
	wm->bar.target = target;
	wm->bar.from = target;
	wm->bar.since = animation_now(wm);
	// No wave until the pointer says it is on the plate, and the ramps start
	// from rest: a reload is not a swell. The icons are placed again on the next
	// frame, for the pointer the swell is read from
	wm->bar.under = -1;
	wm->bar.on_plate = false;
	for (int i = 0; i < BAR_ENTRIES; i++) {
		wm->bar.pop[i] = 0.0;
		wm->bar.pop_from[i] = 0.0;
		// A reload is not a press either: no halo, and the nodes the old bar
		// had are gone
		wm->bar.glow[i] = 0.0;
		wm->bar.glow_since[i] = 0;
		wm->bar.glow_on[i] = false;
	}
	wm->bar.pop_since = animation_now(wm);
	// A reload is not a focus change either: no band, and a sweep that was
	// under way is gone with the nodes it was drawn on
	wm->bar.sweeping = false;
	wm->bar.sweep = 0.0;
	wm->bar.sweep_since = animation_now(wm);
	wm->bar.placed = false;
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		bar_output_add(wm, output);
		bar_offset_apply(wm, output);
	}
	bar_frame_request(wm);
}

bool bar_click(struct wm *wm, double x, double y) {
	// A bar on its way in or out is not a thing to press: the press waits for
	// the next one, rather than starting whatever the icon is sliding away from
	if (wm->bar.count == 0 || wm->bar.progress < 1.0) {
		return false;
	}
	struct wlr_output *wlr_output = wlr_output_layout_output_at(
		wm->output_layout, x, y);
	if (wlr_output == NULL) {
		return false;
	}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->wlr_output != wlr_output || output->bar_tree == NULL) {
			continue;
		}
		for (int i = 0; i < wm->bar.count; i++) {
			struct wlr_box icon;
			bar_icon_box(wm, output, i, &icon);
			// The swelling icon is drawn outside the plate, so the box a
			// press has to hit is the icon as it is drawn, not the icon at
			// rest: the picture and the target are the same picture
			struct wlr_box drawn;
			bar_icon_drawn(wm, i, &icon, &drawn);
			if (!wlr_box_contains_point(&drawn, x, y)) {
				continue;
			}
			// The press is answered here, before the program is asked for:
			// what a person clicked on is what lights up, and a press on an
			// entry whose command cannot be read is still a press
			if (wm->config.bar_glow > 0) {
				wm->bar.glow_on[i] = true;
				wm->bar.glow_since[i] = animation_now(wm);
				bar_frame_request(wm);
			}
			char command[DESKTOP_EXEC_MAX];
			if (!desktop_command(&wm->bar.entry[i], command,
					sizeof(command))) {
				return true;
			}
			wlr_log(WLR_INFO, "wet: the bar starts %s", command);
			spawn_command(command);
			return true;
		}
		// The plate between two icons is the bar's too: the press stops here
		// rather than falling through to a window under it. Outside it the
		// press is the window's — this is the height of strip a bar used to
		// take from every window's bottom edge
		struct wlr_box plate;
		bar_plate_box(wm, output, &plate);
		return wlr_box_contains_point(&plate, x, y);
	}
	return false;
}
