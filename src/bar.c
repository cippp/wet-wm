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
	*first = (along - used) / 2;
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
	int length = used + 2 * padding;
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

/* How big one icon is drawn, as a factor of `icon_size`, when the wave is `amp`
 * out: the one under the pointer is the biggest, and the neighbours fall away by
 * a cosine-ish ramp over `BAR_WAVE_REACH` of them. Nothing is cached: the
 * factor is a function of the index and of one number, so a frame that does not
 * change the number does not change the picture */
#define BAR_WAVE_REACH 2
#define BAR_WAVE_LIFT 0.35
static double bar_wave_scale(const struct wm *wm, int index) {
	int under = wm->bar.under;
	double amp = wm->bar.wave;
	if (under < 0 || amp <= 0.0) {
		return 1.0;
	}
	int distance = index > under ? index - under : under - index;
	if (distance > BAR_WAVE_REACH) {
		return 1.0;
	}
	double fall = 1.0 - (double)distance / (BAR_WAVE_REACH + 1);
	return 1.0 + BAR_WAVE_LIFT * amp * fall;
}

static void bar_icons_place(struct wm *wm, struct output *output) {
	for (int i = 0; i < wm->bar.count; i++) {
		struct wlr_scene_buffer *node = output->bar_icon[i];
		if (node == NULL) {
			continue;
		}
		struct wlr_box box;
		bar_icon_box(wm, output, i, &box);
		// The swell grows the icon around its own middle, and the plate does not
		// move: the icon is allowed out of it, which is what makes the wave
		// read as a wave and not as a bar that changed height
		double scale = bar_wave_scale(wm, i);
		int size = (int)(box.width * scale + 0.5);
		wlr_scene_buffer_set_dest_size(node, size, size);
		wlr_scene_node_set_position(&node->node, box.x - (size - box.width) / 2,
			box.y - (size - box.height) / 2);
	}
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
}

void bar_output_remove(struct output *output) {
	if (output->bar_tree != NULL) {
		wlr_scene_node_destroy(&output->bar_tree->node);
		output->bar_tree = NULL;
	}
	output->bar_plate = NULL;
	for (int i = 0; i < BAR_ENTRIES; i++) {
		output->bar_icon[i] = NULL;
		output->bar_slot[i] = NULL;
	}
}

/* The plate grown by `bar_hover`: the box the bar answers for. Both questions
 * the bar asks — is the pointer on it, does a window cover it — are about this
 * one box, so a margin is a bar that is easier to summon and to push away, and
 * never a bar that appears from one place and hides at another. The plate stays
 * the drawn part */
static void bar_zone_box(const struct wm *wm, const struct output *output,
		struct wlr_box *out) {
	bar_plate_box(wm, output, out);
	int hover = wm->config.bar_hover;
	if (hover <= 0) {
		return;
	}
	out->x -= hover;
	out->y -= hover;
	out->width += 2 * hover;
	out->height += 2 * hover;
}

/* The pointer is in the strip the bar stands in, on any screen: that is what
 * brings it out, and what keeps a window from pushing it away while a person is
 * reaching for an icon. The zone is the plate's resting box, so a bar that is
 * slid out is summoned from where it will be, not from where it is */
static bool bar_pointer_on(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->bar_tree == NULL) {
			continue;
		}
		struct wlr_box zone;
		bar_zone_box(wm, output, &zone);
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

/* A window that covers the bar's strip: the bar goes away rather than drawing
 * over what a person is reading. Only when the pointer is not on the bar — the
 * two rules in that order are the whole of what "auto-hide" is here */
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
			struct wlr_box zone;
			bar_zone_box(wm, output, &zone);
			if (client_covers(client, &zone)) {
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

	// The wave, on the same frames and the same clock: which icon the pointer is
	// on, and how far the swell has come. The icons are placed again only when
	// the number moves, and placing them is two setters per buffer — no node is
	// built or destroyed for a wave
	int under = bar_icon_under(wm);
	if (under != wm->bar.under) {
		wm->bar.under = under;
		wm->bar.wave_from = wm->bar.wave;
		wm->bar.wave_since = animation_now(wm);
	}
	double wave_target = under >= 0 ? 1.0 : 0.0;
	double wave = wave_target;
	if (duration > 0 && wm->bar.wave != wave_target) {
		double t = (double)(animation_now(wm) - wm->bar.wave_since) / duration;
		if (t < 0) {
			t = 0;
		} else if (t > 1) {
			t = 1;
		}
		double curve = 1 - (1 - t) * (1 - t) * (1 - t);
		wave = wm->bar.wave_from + (wave_target - wm->bar.wave_from) * curve;
	}
	if (wave != wm->bar.wave) {
		wm->bar.wave = wave;
		struct output *output;
		wl_list_for_each(output, &wm->outputs, link) {
			bar_icons_place(wm, output);
		}
	}
	return wm->bar.progress != wm->bar.target || wm->bar.wave != wave_target;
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
	wm->bar.count = 0;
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
		output->bar_icon[i] = wlr_scene_buffer_create(tree, wm->bar.image[i]);
		if (output->bar_icon[i] == NULL) {
			bar_output_remove(output);
			return false;
		}
	}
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
	if (wm->config.bar.count == 0) {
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
	// No wave until the pointer says which icon it is on, and the ramp starts
	// from where it is: a reload is not a swell
	wm->bar.under = -1;
	wm->bar.wave = 0.0;
	wm->bar.wave_from = 0.0;
	wm->bar.wave_since = animation_now(wm);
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
		struct wlr_box zone;
		bar_zone_box(wm, output, &zone);
		if (!wlr_box_contains_point(&zone, x, y)) {
			return false;
		}
		for (int i = 0; i < wm->bar.count; i++) {
			struct wlr_box icon;
			bar_icon_box(wm, output, i, &icon);
			if (!wlr_box_contains_point(&icon, x, y)) {
				continue;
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
		// rather than falling through to a window under it
		return true;
	}
	return false;
}
