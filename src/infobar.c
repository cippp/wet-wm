/*
 * The infobar: see infobar.h for what it is and why it is a bar of its own.
 */
#include "wm.h"
#include "infobar.h"

#include <string.h>

#include <wlr/types/wlr_scene.h>
#include <wlr/util/log.h>

#include "bar.h"
#include "calendar.h"
#include "history.h"
#include "text.h"

// The line a module's command printed: the config's font, near-white on the
// plate, with two pixels of air around it. A slot is one line
#define INFOBAR_INK 0xffe6e6e6
#define INFOBAR_TEXT_PAD 2
// The title's popup: the gap between it and the plate it hangs from, the air
// kept between it and the screen's edge, and how long the pointer rests on a
// cell before the title comes. The delay is what makes a crossing of the row a
// crossing and not a slideshow
#define INFOBAR_TIP_GAP 6
#define INFOBAR_TIP_MARGIN 8
#define INFOBAR_TIP_MS 400

// The dots: the current workspace at 90% white, the others at 25%, both
// premultiplied the way every scene rect's colour is. A workspace with a
// critical notification waiting is neither — it wears the config's critical
// colour, the red the plate wears, so the mark is the same sentence in two
// places
static const float dot_lit[4] = { 0.90f, 0.90f, 0.90f, 0.90f };
static const float dot_rest[4] = { 0.25f, 0.25f, 0.25f, 0.25f };

static int infobar_thickness(const struct wm *wm) {
	return wm->config.icon_size + 2 * bar_padding(wm);
}

int infobar_reserved(struct wm *wm) {
	if (!wm->config.infobar_space || !wm->config.infobar_shown
			|| wm->config.infobar_hover > 0) {
		return 0;
	}
	return infobar_thickness(wm);
}

static int infobar_dot_size(const struct wm *wm) {
	int size = wm->config.icon_size / 3;
	return size < 4 ? 4 : size;
}

static int infobar_dot_gap(const struct wm *wm) {
	int gap = wm->config.icon_size / 6;
	return gap < 2 ? 2 : gap;
}

static int infobar_dots_length(const struct wm *wm) {
	return wm->workspace_count * infobar_dot_size(wm)
		+ (wm->workspace_count - 1) * infobar_dot_gap(wm);
}

/* The notification badge after the modules: one dot-shaped node and the gap that
 * separates it from them. It is there even with an empty list — dim — because a
 * button nobody can see is a feature nobody finds, and its colour is what says
 * whether a message arrived since the list was opened */
static int infobar_history_length(const struct wm *wm) {
	return wm->config.icon_size / 2 + infobar_dot_size(wm);
}

/* The idle inhibitor's dot, after the badge and the same gap away from it, so
 * the two dots at the plate's right end read as two and not as one wide one */
static int infobar_idle_length(const struct wm *wm) {
	return wm->config.icon_size / 2 + infobar_dot_size(wm);
}

/* The cell of the window that asked for the screen from another workspace: a
 * fixed width, so the dots and the slots do not move when a longer name arrives,
 * cut with an ellipsis when the name does not fit — the same rule as a module
 * slot with a width, and the reason the bar's text is one line */
static int infobar_jump_width(const struct wm *wm) {
	return wm->config.icon_size * 6;
}

/* Its room on the plate, the gap after it included: 0 when no window is waiting,
 * so a plate with nothing to say is the plate of dots it always was */
static int infobar_jump_length(const struct wm *wm) {
	if (wm->infobar.jump_client == 0) {
		return 0;
	}
	return infobar_jump_width(wm) + wm->config.icon_size / 2;
}

/* One cell per minimized window of the workspace on screen: the icon at
 * `icon_size`, the gap between two cells a sixth of it like the dots' — the
 * picture is the whole cell, so a row of them is a row of small squares and no
 * name has to be cut to fit */
static int infobar_taskbar_gap(const struct wm *wm) {
	int gap = wm->config.icon_size / 6;
	return gap < 2 ? 2 : gap;
}

/* How much a cell grows at the top of its pop, as a factor of its size: the
 * icon answers the window that just landed in it, a little past its rest size
 * and back, like the launcher's swell */
#define TASKBAR_POP_GROW 0.25

/* Where a cell's pop stands: 0 at rest and at the end, a quarter of its size at
 * the top. A parabola is enough for one swell and needs no library; the clock is
 * the animation clock, so a scenario that pins it lands on a known size. */
static double infobar_taskbar_pop(const struct client *client, int64_t now) {
	if (client == NULL || client->taskbar_pop_ms == 0) {
		return 0.0;
	}
	int duration = client->wm->animation_ms[ANIMATION_MINIMIZE];
	if (duration <= 0) {
		return 0.0;
	}
	double t = (double)(now - client->taskbar_pop_ms) / duration;
	if (t <= 0.0 || t >= 1.0) {
		return 0.0;
	}
	return 4.0 * t * (1.0 - t);
}

static int infobar_taskbar_length(const struct wm *wm) {
	int count = wm->infobar.taskbar_count;
	if (count == 0) {
		return 0;
	}
	// The gap before the row, the cells and the gaps between them, and the gap
	// the next thing on the plate keeps after it
	int gap = infobar_taskbar_gap(wm);
	return wm->config.icon_size / 2 + count * wm->config.icon_size
		+ (count - 1) * gap + wm->config.icon_size / 2;
}

/* How much room the module slots take, the gap from the dots included: 0 when
 * there is nothing to show, so a plate of dots is a plate of dots */
static int infobar_modules_length(const struct wm *wm) {
	int gap = wm->config.icon_size / 2;
	int length = 0;
	bool any = false;
	for (int i = 0; i < wm->config.infobar_module.count; i++) {
		struct wlr_buffer *image = wm->infobar.image[i];
		if (image == NULL) {
			continue;
		}
		length += image->width + (any ? gap : 0);
		any = true;
	}
	return any ? gap + length : 0;
}

/* The plate, in layout coordinates: centred on the edge, as long as the dots
 * and the slots and the padding around them, and `icon_size` plus the padding
 * thick across it */
static void infobar_plate_box(const struct wm *wm, const struct output *output,
		struct wlr_box *out) {
	int padding = bar_padding(wm);
	int thickness = infobar_thickness(wm);
	int length = infobar_dots_length(wm) + infobar_jump_length(wm)
		+ infobar_taskbar_length(wm) + infobar_modules_length(wm)
		+ infobar_history_length(wm) + infobar_idle_length(wm) + 2 * padding;
	*out = output->box;
	out->height = thickness;
	out->width = length;
	out->x = output->box.x + (output->box.width - length) / 2;
	if (wm->config.infobar_position == BAR_POSITION_BOTTOM) {
		out->y = output->box.y + output->box.height - thickness;
	}
}

static void infobar_dot_box(const struct wm *wm, const struct output *output,
		int index, struct wlr_box *out) {
	struct wlr_box plate;
	infobar_plate_box(wm, output, &plate);
	int size = infobar_dot_size(wm);
	out->x = plate.x + bar_padding(wm)
		+ index * (size + infobar_dot_gap(wm));
	out->y = plate.y + (plate.height - size) / 2;
	out->width = size;
	out->height = size;
}

/* The badge, at the plate's right end: after the dots and the module slots, the
 * gap the modules use and then a dot */
static void infobar_history_box(const struct wm *wm, const struct output *output,
		struct wlr_box *out) {
	struct wlr_box plate;
	infobar_plate_box(wm, output, &plate);
	int size = infobar_dot_size(wm);
	out->x = plate.x + bar_padding(wm) + infobar_dots_length(wm)
		+ infobar_jump_length(wm) + infobar_taskbar_length(wm)
		+ infobar_modules_length(wm) + wm->config.icon_size / 2;
	out->y = plate.y + (plate.height - size) / 2;
	out->width = size;
	out->height = size;
}

/* The idle inhibitor's dot, after the badge: the badge's own gap and size, so
 * the two are told apart by the gap and not by their shape */
static void infobar_idle_box(const struct wm *wm, const struct output *output,
		struct wlr_box *out) {
	struct wlr_box plate;
	infobar_plate_box(wm, output, &plate);
	int size = infobar_dot_size(wm);
	out->x = plate.x + bar_padding(wm) + infobar_dots_length(wm)
		+ infobar_jump_length(wm) + infobar_taskbar_length(wm)
		+ infobar_modules_length(wm) + wm->config.icon_size / 2 + size
		+ wm->config.icon_size / 2;
	out->y = plate.y + (plate.height - size) / 2;
	out->width = size;
	out->height = size;
}

/* The urgent window's cell, between the dots and the modules: as thick as a line
 * of text on the plate and `infobar_jump_width()` long */
static void infobar_jump_box(const struct wm *wm, const struct output *output,
		struct wlr_box *out) {
	struct wlr_box plate;
	infobar_plate_box(wm, output, &plate);
	out->x = plate.x + bar_padding(wm) + infobar_dots_length(wm)
		+ wm->config.icon_size / 2;
	out->y = plate.y + bar_padding(wm);
	out->width = wm->infobar.jump_client != 0 ? infobar_jump_width(wm) : 0;
	out->height = wm->infobar.jump != NULL
			? (int)wm->infobar.jump->height : 0;
}

/* The cell of the `index`-th minimized window, after the urgent cell: a square of
 * `icon_size`, and the gap before the row is the one a module's slot keeps */
static void infobar_taskbar_box(const struct wm *wm, const struct output *output,
		int index, struct wlr_box *out) {
	struct wlr_box plate;
	infobar_plate_box(wm, output, &plate);
	int gap = infobar_taskbar_gap(wm);
	int size = wm->config.icon_size;
	out->x = plate.x + bar_padding(wm) + infobar_dots_length(wm)
		+ infobar_jump_length(wm) + size / 2
		+ index * (size + gap);
	out->y = plate.y + (plate.height - size) / 2;
	out->width = size;
	out->height = size;
}

/* The cell a minimized window has on its screen's bar, which is where the slide
 * into (and out of) the cell goes. False when the window has no cell — it is not
 * minimized, it is minimized on another workspace, the bar is off, or the row is
 * full — which is the same set of answers `infobar_taskbar()` builds the row
 * from. Called on both sides of the state change: a minimize asks after the row
 * has grown its cell, a restore before the row gives it up. */
bool infobar_taskbar_cell(struct wm *wm, struct client *client,
		struct wlr_box *out) {
	if (!wm->config.infobar_shown) {
		return false;
	}
	int index = -1;
	for (int i = 0; i < wm->infobar.taskbar_count; i++) {
		if (wm->infobar.taskbar_client[i] == client->id) {
			index = i;
			break;
		}
	}
	if (index < 0) {
		return false;
	}
	struct output *output = output_of_client(wm, client);
	if (output == NULL || output->infobar_tree == NULL) {
		return false;
	}
	infobar_taskbar_box(wm, output, index, out);
	return true;
}

static void infobar_module_box(const struct wm *wm, const struct output *output,
		int index, struct wlr_box *out) {
	struct wlr_box plate;
	infobar_plate_box(wm, output, &plate);
	int gap = wm->config.icon_size / 2;
	int x = plate.x + bar_padding(wm) + infobar_dots_length(wm)
		+ infobar_jump_length(wm) + infobar_taskbar_length(wm) + gap;
	for (int i = 0; i < index; i++) {
		struct wlr_buffer *before = wm->infobar.image[i];
		if (before != NULL) {
			x += (int)before->width + gap;
		}
	}
	struct wlr_buffer *image = wm->infobar.image[index];
	out->x = x;
	out->width = image != NULL ? (int)image->width : 0;
	out->height = image != NULL ? (int)image->height : 0;
	out->y = plate.y + (plate.height - out->height) / 2;
}

/* Px outside the drawn plate that still counts as on it. Not `infobar_hover`:
 * that number is the strip that summons a bar that is away, and a bar that is
 * out answers over its own pixels plus a hair, because a pointer a pixel off the
 * plate is a plate that jumps away from under it */
#define INFOBAR_GRACE 2

/* The strip that summons a bar that is away: `infobar_hover` px of the screen's
 * edge, as long as the plate. The same rule as the launcher's strip: a plate is
 * `icon_size` plus padding thick, so a margin on top of it is a strip the height
 * of a window's toolbar — and the strip runs along the plate and not along the
 * edge, because the two boxes that carry the bar have to meet: a strip longer
 * than the plate is a place where the pointer summons the bar and then stands
 * outside it, so the bar jumps for as long as the pointer is held there */
static void infobar_summon_box(const struct wm *wm, const struct output *output,
		struct wlr_box *out) {
	struct wlr_box plate;
	infobar_plate_box(wm, output, &plate);
	*out = plate;
	int hover = wm->config.infobar_hover;
	if (hover <= 0) {
		out->width = 0;
		out->height = 0;
		return;
	}
	struct wlr_box screen = output->box;
	if (wm->config.infobar_position == BAR_POSITION_BOTTOM) {
		out->y = screen.y + screen.height - hover;
	} else {
		out->y = screen.y;
	}
	out->height = hover;
}

/* The box a plate that is out answers for: the plate and `INFOBAR_GRACE` of
 * slack */
static void infobar_live_box(const struct wm *wm, const struct output *output,
		struct wlr_box *out) {
	infobar_plate_box(wm, output, out);
	out->x -= INFOBAR_GRACE;
	out->y -= INFOBAR_GRACE;
	out->width += 2 * INFOBAR_GRACE;
	out->height += 2 * INFOBAR_GRACE;
}

/* Whether the pointer is where a bar that is out can be reached, or in the strip
 * of a bar that is away: that is what brings it out, and what keeps it out while
 * a person is reading it. A bar that is away answers only over the strip, so the
 * plate's own height is not a zone that eats the top of every window */
static bool infobar_pointer_reach(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->infobar_tree == NULL || output->off) {
			continue;
		}
		// A fullscreen window is the screen: its edge is not a way in, or a
		// film would bring the plate out over its own last row
		if (output_fullscreen(wm, output)) {
			continue;
		}
		struct wlr_box zone;
		if (wm->infobar.progress >= 1.0) {
			infobar_live_box(wm, output, &zone);
		} else {
			infobar_summon_box(wm, output, &zone);
		}
		if (wlr_box_contains_point(&zone, wm->pointer_x, wm->pointer_y)) {
			return true;
		}
	}
	return false;
}

/* A window that covers the plate: the bar goes away rather than drawing over
 * what a person is reading. It is the launchbar's rule at this edge
 * (`bar_window_on()`), and the same question of the same window: the plate and
 * not the strip, and a window that reaches the edge of the screen is a window
 * under the bar while one that stops a pixel above it is not. A bar with no
 * window over it stays where it is — a bar that hid from an empty screen is a
 * bar a person has to summon to read the clock */
static bool infobar_window_on(struct wm *wm) {
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (!client_visible(wm, client)) {
			continue;
		}
		struct output *output;
		wl_list_for_each(output, &wm->outputs, link) {
			if (output->infobar_tree == NULL || output->off) {
				continue;
			}
			// The same sentence as the launchbar's: a fullscreen window has
			// the screen, and the bar stays away over it
			if (output_fullscreen(wm, output)) {
				return true;
			}
			struct wlr_box plate;
			infobar_plate_box(wm, output, &plate);
			if (bar_client_covers(client, &plate)) {
				return true;
			}
		}
	}
	return false;
}

/* The plate pushed out of the screen by `(1 - progress)` of its thickness: the
 * slide is the tree's position, so the dots, the slots and the calendar's anchor
 * move together and no node's own place is touched */
static void infobar_offset_apply(struct wm *wm, struct output *output) {
	if (output->infobar_tree == NULL) {
		return;
	}
	double hidden = 1.0 - wm->infobar.progress;
	int distance = (int)(hidden * infobar_thickness(wm) + 0.5);
	int dy = wm->config.infobar_position == BAR_POSITION_BOTTOM
			? distance : -distance;
	wlr_scene_node_set_position(&output->infobar_tree->node, 0, dy);
	wlr_scene_node_set_enabled(&output->infobar_tree->node,
		wm->infobar.progress > 0);
}

/* One frame of the slide, on the launcher bar's clock and curve. The target is
 * read from the pointer every frame rather than kept as events, because the
 * answer is cheap and a missed event is a bar stuck out or stuck away. Returns
 * whether the slide still has somewhere to go. */
bool infobar_update(struct wm *wm) {
	if (!wm->config.infobar_shown) {
		return false;
	}
	// No strip is a plate that never moves: `infobar = top` is what it always
	// was, and only a number here makes the bar a thing that comes and goes.
	// It comes and goes the way the launchbar does: out while nothing covers
	// it, away under a window, and back while the pointer is in its strip
	double target = 1.0;
	if (wm->config.infobar_hover > 0) {
		target = infobar_pointer_reach(wm) || !infobar_window_on(wm)
				? 1.0 : 0.0;
	}
	if (target != wm->infobar.target) {
		wm->infobar.target = target;
		wm->infobar.from = wm->infobar.progress;
		wm->infobar.since = animation_now(wm);
		// The calendar hangs from a slot of the plate it was opened on: a bar
		// that goes away takes its popup with it, or the popup is a plate
		// left floating over a window with nothing to belong to
		if (target == 0.0) {
			calendar_close(wm);
			// The title hangs from a cell of a plate that is leaving
			infobar_tip_hide(wm);
		}
	}
	int duration = wm->animation_ms[ANIMATION_BAR];
	double progress = wm->infobar.target;
	if (duration > 0) {
		double t = (double)(animation_now(wm) - wm->infobar.since) / duration;
		if (t < 0) {
			t = 0;
		} else if (t > 1) {
			t = 1;
		}
		// The clock's ease-out cubic, the curve the launcher slides on
		double curve = 1 - (1 - t) * (1 - t) * (1 - t);
		progress = wm->infobar.from
				+ (wm->infobar.target - wm->infobar.from) * curve;
	}
	if (progress != wm->infobar.progress) {
		wm->infobar.progress = progress;
		struct output *output;
		wl_list_for_each(output, &wm->outputs, link) {
			infobar_offset_apply(wm, output);
		}
	}
	return wm->infobar.progress != wm->infobar.target;
}

static void infobar_modules_place(struct wm *wm, struct output *output) {
	for (int i = 0; i < INFOBAR_MODULES; i++) {
		struct wlr_scene_buffer *node = output->infobar_module[i];
		if (node == NULL) {
			continue;
		}
		bool on = wm->infobar.image[i] != NULL;
		wlr_scene_node_set_enabled(&node->node, on);
		if (!on) {
			continue;
		}
		struct wlr_box box;
		infobar_module_box(wm, output, i, &box);
		wlr_scene_node_set_position(&node->node, box.x, box.y);
	}
}

/* The picture a cell draws: the window's thumbnail when the capture gave one,
 * the application's icon when it did not. A window with neither is the slot
 * and nothing else, the same answer the launcher gives a name the theme does
 * not have */
static struct wlr_buffer *infobar_taskbar_picture(struct client *client) {
	if (client == NULL) {
		return NULL;
	}
	return client->taskbar_thumb != NULL
		? client->taskbar_thumb : client->taskbar_icon;
}

static void infobar_taskbar_place(struct wm *wm, struct output *output) {
	for (int i = 0; i < INFOBAR_TASKBAR; i++) {
		struct wlr_scene_rect *slot = output->infobar_taskbar_slot[i];
		struct wlr_scene_buffer *icon = output->infobar_taskbar[i];
		bool on = i < wm->infobar.taskbar_count;
		struct client *client = on
				? find_client(wm, wm->infobar.taskbar_client[i]) : NULL;
		if (on && client == NULL) {
			on = false;
		}
		struct wlr_buffer *picture = on
				? infobar_taskbar_picture(client) : NULL;
		if (slot != NULL) {
			wlr_scene_node_set_enabled(&slot->node, on);
		}
		if (icon != NULL) {
			wlr_scene_buffer_set_buffer(icon, picture);
			wlr_scene_node_set_enabled(&icon->node, picture != NULL);
		}
		if (!on) {
			continue;
		}
		struct wlr_box box;
		infobar_taskbar_box(wm, output, i, &box);
		// The pop is drawn around the cell, not in it: the slot and the icon
		// keep their middle and grow out of it, and the plate does not move
		double amp = infobar_taskbar_pop(client, animation_now(wm));
		int size = (int)(box.width * (1.0 + TASKBAR_POP_GROW * amp) + 0.5);
		if (size > box.width) {
			box.x -= (size - box.width) / 2;
			box.y -= (size - box.height) / 2;
			box.width = size;
			box.height = size;
		}
		if (slot != NULL) {
			wlr_scene_rect_set_size(slot, box.width, box.height);
			wlr_scene_node_set_position(&slot->node, box.x, box.y);
		}
		if (icon != NULL && picture != NULL) {
			// A thumbnail has the window's shape, not the cell's: it fits
			// inside the square and stays centred, and the square's slot is
			// what shows around it
			int width = box.width, height = box.height;
			if (picture->width > 0 && picture->height > 0) {
				if ((long)picture->width * height
						> (long)picture->height * width) {
					height = (int)((long)picture->height * width
						/ picture->width + 0.5);
					if (height < 1) {
						height = 1;
					}
				} else {
					width = (int)((long)picture->width * height
						/ picture->height + 0.5);
					if (width < 1) {
						width = 1;
					}
				}
			}
			wlr_scene_buffer_set_dest_size(icon, width, height);
			wlr_scene_node_set_position(&icon->node,
				box.x + (box.width - width) / 2,
				box.y + (box.height - height) / 2);
		}
	}
}

/* One frame of the cells' pops. The window that lands in a cell starts one
 * (`client_animation_stop()`), and this moves the cells until it is over; the
 * work is a size and a position per cell and the clock is the same one the
 * slide used. Returns whether any pop is still on its way, so the frame loop
 * keeps drawing. */
bool infobar_taskbar_update(struct wm *wm) {
	const int64_t now = animation_now(wm);
	bool active = false, changed = false;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (client->taskbar_pop_ms == 0) {
			continue;
		}
		changed = true;
		const int duration = wm->animation_ms[ANIMATION_MINIMIZE];
		if (!client->minimized || duration <= 0
				|| now - client->taskbar_pop_ms >= duration) {
			// The last frame of the pop is the cell at rest, and a cell that
			// is gone has nothing to leave behind
			client->taskbar_pop_ms = 0;
			continue;
		}
		active = true;
	}
	if (!changed) {
		return false;
	}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->infobar_tree != NULL) {
			infobar_taskbar_place(wm, output);
		}
	}
	return active;
}

static void infobar_dots_place(struct wm *wm, struct output *output) {
	int current = wm->workspace;
	float urgent[4];
	color_rgba(wm->config.notify_critical_color, urgent);
	for (int i = 0; i < WORKSPACES; i++) {
		struct wlr_scene_rect *dot = output->infobar_dot[i];
		if (dot == NULL) {
			continue;
		}
		// The array is the ceiling and not the count: a workspace this
		// session does not have keeps its node, disabled, so a `workspaces`
		// line that raises the number gives the dot back without a rebuild
		if (i >= wm->workspace_count) {
			wlr_scene_node_set_enabled(&dot->node, false);
			continue;
		}
		wlr_scene_node_set_enabled(&dot->node, true);
		struct wlr_box box;
		infobar_dot_box(wm, output, i, &box);
		wlr_scene_rect_set_size(dot, box.width, box.height);
		wlr_scene_node_set_position(&dot->node, box.x, box.y);
		wlr_scene_rect_set_color(dot, i == current - 1 ? dot_lit
			: wm->workspace_urgent[i] ? urgent : dot_rest);
	}
}

static void infobar_history_place(struct wm *wm, struct output *output);
static void infobar_idle_place(struct wm *wm, struct output *output);

/* The cell is placed last and drawn from the one line every screen shares, like
 * a module's slot: the plate's length already counted it */
static void infobar_jump_place(struct wm *wm, struct output *output) {
	struct wlr_scene_buffer *node = output->infobar_jump;
	if (node == NULL) {
		return;
	}
	wlr_scene_node_set_enabled(&node->node, wm->infobar.jump_client != 0);
	if (wm->infobar.jump_client == 0) {
		return;
	}
	struct wlr_box box;
	infobar_jump_box(wm, output, &box);
	wlr_scene_node_set_position(&node->node, box.x, box.y);
}

void infobar_output_place(struct wm *wm, struct output *output) {
	if (output->infobar_tree == NULL) {
		return;
	}
	struct wlr_box plate;
	infobar_plate_box(wm, output, &plate);
	wlr_scene_rect_set_size(output->infobar_plate, plate.width, plate.height);
	wlr_scene_node_set_position(&output->infobar_plate->node, plate.x,
		plate.y);
	infobar_dots_place(wm, output);
	infobar_jump_place(wm, output);
	infobar_taskbar_place(wm, output);
	infobar_modules_place(wm, output);
	infobar_history_place(wm, output);
	infobar_idle_place(wm, output);
}

/* The badge's colour is the list's state: the critical colour when a message
 * that arrived since the list was opened was critical, near-white when one
 * arrived at all, and the dim dot otherwise */
static void infobar_history_place(struct wm *wm, struct output *output) {
	struct wlr_scene_rect *node = output->infobar_history;
	if (node == NULL) {
		return;
	}
	struct wlr_box box;
	infobar_history_box(wm, output, &box);
	wlr_scene_rect_set_size(node, box.width, box.height);
	wlr_scene_node_set_position(&node->node, box.x, box.y);
	if (wm->history.unseen_critical) {
		float urgent[4];
		color_rgba(wm->config.notify_critical_color, urgent);
		wlr_scene_rect_set_color(node, urgent);
	} else {
		wlr_scene_rect_set_color(node,
			wm->history.unseen ? dot_lit : dot_rest);
	}
}

/* The inhibitor's dot is lit or dim and nothing else: it is a switch, not a
 * count, so there is no third colour to read */
static void infobar_idle_place(struct wm *wm, struct output *output) {
	struct wlr_scene_rect *node = output->infobar_idle;
	if (node == NULL) {
		return;
	}
	struct wlr_box box;
	infobar_idle_box(wm, output, &box);
	wlr_scene_rect_set_size(node, box.width, box.height);
	wlr_scene_node_set_position(&node->node, box.x, box.y);
	wlr_scene_rect_set_color(node, wm->idle_inhibited ? dot_lit : dot_rest);
}

bool infobar_output_add(struct wm *wm, struct output *output) {
	if (!wm->config.infobar_shown || output->scene_output == NULL
			|| output->infobar_tree != NULL) {
		return false;
	}
	struct wlr_scene_tree *tree = wlr_scene_tree_create(&wm->scene->tree);
	if (tree == NULL) {
		return false;
	}
	output->infobar_tree = tree;
	float color[4];
	color_rgba(wm->config.infobar_color, color);
	output->infobar_plate = wlr_scene_rect_create(tree, 0, 0, color);
	if (output->infobar_plate == NULL) {
		infobar_output_remove(output);
		return false;
	}
	if (!fx_corner_radii_is_empty(&wm->corner_radii)) {
		wlr_scene_rect_set_corner_radii(output->infobar_plate,
			wm->corner_radii);
	}
	for (int i = 0; i < WORKSPACES; i++) {
		output->infobar_dot[i] = wlr_scene_rect_create(tree, 0, 0,
			i == wm->workspace - 1 ? dot_lit : dot_rest);
		if (output->infobar_dot[i] == NULL) {
			infobar_output_remove(output);
			return false;
		}
	}
	output->infobar_history = wlr_scene_rect_create(tree, 0, 0, dot_rest);
	if (output->infobar_history == NULL) {
		infobar_output_remove(output);
		return false;
	}
	output->infobar_idle = wlr_scene_rect_create(tree, 0, 0,
		wm->idle_inhibited ? dot_lit : dot_rest);
	if (output->infobar_idle == NULL) {
		infobar_output_remove(output);
		return false;
	}
	output->infobar_jump = wlr_scene_buffer_create(tree, wm->infobar.jump);
	if (output->infobar_jump == NULL) {
		infobar_output_remove(output);
		return false;
	}
	wlr_scene_node_set_enabled(&output->infobar_jump->node,
		wm->infobar.jump_client != 0);
	// The cells of the minimized windows: a square each, and the window's
	// picture over it when its application has one
	float slot[4];
	bar_slot_colour(wm, slot);
	for (int i = 0; i < INFOBAR_TASKBAR; i++) {
		output->infobar_taskbar_slot[i] = wlr_scene_rect_create(tree,
			wm->config.icon_size, wm->config.icon_size, slot);
		if (output->infobar_taskbar_slot[i] == NULL) {
			infobar_output_remove(output);
			return false;
		}
		if (!fx_corner_radii_is_empty(&wm->corner_radii)) {
			wlr_scene_rect_set_corner_radii(output->infobar_taskbar_slot[i],
				wm->corner_radii);
		}
		wlr_scene_node_set_enabled(&output->infobar_taskbar_slot[i]->node,
			false);
		output->infobar_taskbar[i] = wlr_scene_buffer_create(tree, NULL);
		if (output->infobar_taskbar[i] == NULL) {
			infobar_output_remove(output);
			return false;
		}
		wlr_scene_node_set_enabled(&output->infobar_taskbar[i]->node, false);
	}
	for (int i = 0; i < INFOBAR_MODULES; i++) {
		output->infobar_module[i] = wlr_scene_buffer_create(tree,
			wm->infobar.image[i]);
		if (output->infobar_module[i] == NULL) {
			infobar_output_remove(output);
			return false;
		}
		wlr_scene_node_set_enabled(&output->infobar_module[i]->node,
			wm->infobar.image[i] != NULL);
	}
	infobar_output_place(wm, output);
	infobar_offset_apply(wm, output);
	infobar_raise(wm);
	return true;
}

void infobar_output_remove(struct output *output) {
	if (output->infobar_tree != NULL) {
		wlr_scene_node_destroy(&output->infobar_tree->node);
		output->infobar_tree = NULL;
	}
	output->infobar_plate = NULL;
	output->infobar_history = NULL;
	output->infobar_idle = NULL;
	output->infobar_jump = NULL;
	for (int i = 0; i < INFOBAR_TASKBAR; i++) {
		output->infobar_taskbar[i] = NULL;
		output->infobar_taskbar_slot[i] = NULL;
	}
	for (int i = 0; i < WORKSPACES; i++) {
		output->infobar_dot[i] = NULL;
	}
	for (int i = 0; i < INFOBAR_MODULES; i++) {
		output->infobar_module[i] = NULL;
	}
}

void infobar_start(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		infobar_output_remove(output);
	}
	for (int i = 0; i < INFOBAR_MODULES; i++) {
		if (wm->infobar.image[i] != NULL) {
			wlr_buffer_drop(wm->infobar.image[i]);
			wm->infobar.image[i] = NULL;
		}
	}
	if (wm->infobar.jump != NULL) {
		wlr_buffer_drop(wm->infobar.jump);
		wm->infobar.jump = NULL;
	}
	if (!wm->config.infobar_shown) {
		return;
	}
	// The popups hang from slots the new bar places somewhere else
	calendar_close(wm);
	history_close(wm);
	infobar_tip_hide(wm);
	// A name that is no module opens nothing, and a file that says so is worth
	// a line in the log: the alternative is a press that does nothing
	const char *calendar = wm->config.infobar_calendar;
	if (calendar[0] != '\0') {
		bool found = false;
		for (int i = 0; i < wm->config.infobar_module.count; i++) {
			if (strcmp(wm->config.infobar_module.entry[i].name,
					calendar) == 0) {
				found = true;
				break;
			}
		}
		if (!found) {
			wlr_log(WLR_ERROR, "wet: infobar_calendar names no module: %s",
				calendar);
		}
	}
	// Where it belongs, now: a reload is not a slide, and the two boxes that
	// say so are answerable here — the pointer is where it is and so is the
	// plate. Left to the next frame, a file edit with the pointer off the edge
	// would look like a bar that stands until it is poked at, and one with the
	// pointer in the strip would be a bar that arrives late
	double target = 1.0;
	if (wm->config.infobar_hover > 0) {
		target = infobar_pointer_reach(wm) || !infobar_window_on(wm)
				? 1.0 : 0.0;
	}
	wm->infobar.progress = target;
	wm->infobar.target = target;
	wm->infobar.from = target;
	wm->infobar.since = animation_now(wm);
	wl_list_for_each(output, &wm->outputs, link) {
		infobar_output_add(wm, output);
		infobar_offset_apply(wm, output);
	}
	// A window that was waiting for the screen when the file was edited is
	// still waiting: its cell is drawn again from the state, not from the bar
	infobar_urgent(wm);
	infobar_taskbar(wm);
}

void infobar_raise(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->infobar_tree != NULL) {
			wlr_scene_node_raise_to_top(&output->infobar_tree->node);
		}
	}
}

void infobar_history(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->infobar_tree != NULL) {
			infobar_history_place(wm, output);
		}
	}
}

void infobar_idle(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->infobar_tree != NULL) {
			infobar_idle_place(wm, output);
		}
	}
}

void infobar_workspaces(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->infobar_tree != NULL) {
			infobar_dots_place(wm, output);
			infobar_jump_place(wm, output);
			infobar_taskbar_place(wm, output);
		}
	}
}

/* The cells are the minimized windows of the workspace on screen and the
 * sticky windows from every workspace, in the order the client list has them;
 * a minimized window of another workspace that is not sticky has no cell until
 * it comes on screen, and `infobar_workspaces()` places that one. */
void infobar_taskbar(struct wm *wm) {
	// The cells move when one goes or comes: a title up for the cell that was
	// third is a title for the wrong window afterwards
	infobar_tip_hide(wm);
	int count = 0;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		bool cell = client->sticky
			|| (client->minimized && client->workspace == wm->workspace);
		if (!cell || count >= INFOBAR_TASKBAR) {
			continue;
		}
		// The picture is resolved once per window, when it first gets a cell:
		// the theme lookup is a walk of the data dirs, not something a frame
		// does. No picture is a cell with no icon, not a cell that is missing
		if (client->taskbar_icon == NULL) {
			client->taskbar_icon = bar_theme_icon(wm, client_app_id(client));
		}
		wm->infobar.taskbar_client[count++] = client->id;
	}
	wm->infobar.taskbar_count = count;

	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->infobar_tree == NULL) {
			continue;
		}
		// The plate is longer with the cells on it, and the slots after them move
		infobar_output_place(wm, output);
	}
}

void infobar_urgent(struct wm *wm) {
	struct client *candidate = NULL;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		// The one the bar speaks for: waiting, and not on the screen that is
		// on show. A window that is on it answers for itself
		if (client->urgent && !client_visible(wm, client)) {
			candidate = client;
			break;
		}
	}

	if (wm->infobar.jump != NULL) {
		wlr_buffer_drop(wm->infobar.jump);
		wm->infobar.jump = NULL;
	}
	wm->infobar.jump_client = candidate != NULL ? candidate->id : 0;
	if (candidate != NULL) {
		// Its name, which is what tells two windows of the same application
		// apart in a bar; the app_id when the client has not said one
		const char *title = client_title(candidate);
		const char *app_id = client_app_id(candidate);
		const char *text = title[0] != '\0' ? title
				: app_id[0] != '\0' ? app_id : "window";
		// The plate's critical colour: the same sentence the dots and the
		// notification plate wear, for the same reason
		wm->infobar.jump = text_draw_slot(text_font(wm->config.font), text,
			wm->config.notify_critical_color, 0x00000000, INFOBAR_TEXT_PAD,
			infobar_jump_width(wm));
	}

	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->infobar_tree == NULL) {
			continue;
		}
		// The plate is longer with the cell on it, and the slots after it move
		wlr_scene_buffer_set_buffer(output->infobar_jump, wm->infobar.jump);
		infobar_output_place(wm, output);
	}
}

/* The cell of the row under a point, and the screen it is on (-1 for none).
 * A bar on its way in or out is not a thing to hover, the same rule the press
 * follows — a plate half off the screen has no cell where it looks like it
 * has one */
static int infobar_tip_cell(struct wm *wm, double x, double y,
		struct output **where) {
	if (!wm->config.infobar_shown || wm->infobar.progress < 1.0) {
		return -1;
	}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->infobar_tree == NULL || output->off) {
			continue;
		}
		for (int i = 0; i < wm->infobar.taskbar_count; i++) {
			struct wlr_box box;
			infobar_taskbar_box(wm, output, i, &box);
			if (!wlr_box_contains_point(&box, x, y)) {
				continue;
			}
			if (where != NULL) {
				*where = output;
			}
			return i;
		}
	}
	return -1;
}

/* One output's frame, asked for without a slide to run it: a node that appears
 * on a still screen is a commit nobody would otherwise make */
static void infobar_frames(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->scene_output != NULL) {
			wlr_output_schedule_frame(output->wlr_output);
		}
	}
}

void infobar_tip_hide(struct wm *wm) {
	if (wm->infobar.tip.timer != NULL) {
		wl_event_source_timer_update(wm->infobar.tip.timer, 0);
	}
	wm->infobar.tip.waiting = false;
	wm->infobar.tip.cell = -1;
	wm->infobar.tip.client = 0;
	if (wm->infobar.tip.tree != NULL) {
		wlr_scene_node_destroy(&wm->infobar.tip.tree->node);
		wm->infobar.tip.tree = NULL;
		infobar_frames(wm);
	}
}

/* The title of one cell, as a plate above the bar: the calendar's shape - the
 * bar's own colour and ink, the popup's corners, centred on the cell it hangs
 * from and inside the screen when the cell is at its end */
static bool infobar_tip_open(struct wm *wm, int index,
		struct output *output) {
	if (index < 0 || index >= wm->infobar.taskbar_count) {
		return false;
	}
	struct client *client =
		find_client(wm, wm->infobar.taskbar_client[index]);
	if (client == NULL) {
		return false;
	}
	// Its name, the same three answers the urgent cell gives: a window that
	// has not said one is its application, and one that has neither is a
	// window
	const char *title = client_title(client);
	const char *app_id = client_app_id(client);
	const char *text = title[0] != '\0' ? title
			: app_id[0] != '\0' ? app_id : "window";
	int max_width = output->box.width - 2 * INFOBAR_TIP_MARGIN;
	if (max_width < 1) {
		return false;
	}
	struct wlr_buffer *buffer = text_draw(text_font(wm->config.font), text,
		wm->config.notify_text_color, wm->config.infobar_color,
		INFOBAR_TEXT_PAD, max_width);
	if (buffer == NULL) {
		return false;
	}
	struct wlr_scene_tree *tree = wlr_scene_tree_create(&wm->scene->tree);
	if (tree == NULL) {
		wlr_buffer_drop(buffer);
		return false;
	}
	int width = (int)buffer->width;
	int height = (int)buffer->height;
	struct wlr_scene_buffer *node = wlr_scene_buffer_create(tree, buffer);
	wlr_buffer_drop(buffer);
	if (node == NULL) {
		wlr_scene_node_destroy(&tree->node);
		return false;
	}
	// The popup's corners are the bar's, which are the windows'
	if (!fx_corner_radii_is_empty(&wm->corner_radii)) {
		wlr_scene_buffer_set_corner_radii(node, wm->corner_radii);
	}
	struct wlr_box cell;
	infobar_taskbar_box(wm, output, index, &cell);
	struct wlr_box box = {
		.width = width,
		.height = height,
		.x = cell.x + (cell.width - width) / 2,
	};
	int left = output->box.x + INFOBAR_TIP_MARGIN;
	int right = output->box.x + output->box.width - INFOBAR_TIP_MARGIN;
	if (box.x < left) {
		box.x = left;
	}
	if (box.x + box.width > right) {
		box.x = right - box.width;
	}
	// Above a bar at the bottom and below one at the top, the way the calendar
	// hangs from its slot
	if (wm->config.infobar_position == BAR_POSITION_BOTTOM) {
		box.y = cell.y - box.height - INFOBAR_TIP_GAP;
	} else {
		box.y = cell.y + cell.height + INFOBAR_TIP_GAP;
	}
	int top = output->box.y;
	int bottom = output->box.y + output->box.height;
	if (box.y < top) {
		box.y = top;
	}
	if (box.y + box.height > bottom) {
		box.y = bottom - box.height;
	}
	wlr_scene_node_set_position(&node->node, box.x, box.y);
	wlr_scene_node_raise_to_top(&tree->node);
	wm->infobar.tip.tree = tree;
	wm->infobar.tip.box = box;
	wm->infobar.tip.cell = index;
	wm->infobar.tip.client = client->id;
	wm->infobar.tip.waiting = false;
	infobar_frames(wm);
	return true;
}

static int infobar_tip_timeout(void *data) {
	struct wm *wm = data;
	wm->infobar.tip.waiting = false;
	// The pointer may have gone elsewhere while the delay ran: the popup is for
	// the cell under the pointer now, not the one it was on when the clock
	// started. That is why the delay is not a promise to show anything
	struct output *output = NULL;
	int index = infobar_tip_cell(wm, wm->pointer_x, wm->pointer_y, &output);
	if (index < 0 || index != wm->infobar.tip.cell) {
		wm->infobar.tip.cell = -1;
		return 0;
	}
	infobar_tip_open(wm, index, output);
	return 0;
}

void infobar_hover(struct wm *wm, double x, double y) {
	struct output *output = NULL;
	int index = infobar_tip_cell(wm, x, y, &output);
	// A title already up for this cell stays: the pointer moving inside the
	// square is not a reason to draw the same line again
	if (index >= 0 && index == wm->infobar.tip.cell) {
		return;
	}
	if (index < 0 && wm->infobar.tip.cell < 0 && !wm->infobar.tip.waiting) {
		return;
	}
	// A new cell, or none: the old title's last. A pointer that rests on a cell
	// starts the delay, which reads the pointer again when it runs out
	infobar_tip_hide(wm);
	if (index < 0) {
		return;
	}
	wm->infobar.tip.cell = index;
	wm->infobar.tip.waiting = true;
	if (wm->infobar.tip.timer == NULL) {
		struct wl_event_loop *loop = wl_display_get_event_loop(wm->display);
		wm->infobar.tip.timer = wl_event_loop_add_timer(loop,
			infobar_tip_timeout, wm);
	}
	if (wm->infobar.tip.timer != NULL) {
		wl_event_source_timer_update(wm->infobar.tip.timer, INFOBAR_TIP_MS);
	}
}

bool infobar_pointer_on(struct wm *wm, double x, double y) {
	// A bar that is out of the screen is under nothing: the plate's box in the
	// layout is where it would be, and a press or a wheel there belongs to the
	// window the bar is away from
	if (!wm->config.infobar_shown || wm->infobar.progress < 1.0) {
		return false;
	}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->infobar_tree == NULL || output->off) {
			continue;
		}
		struct wlr_box plate;
		infobar_plate_box(wm, output, &plate);
		if (wlr_box_contains_point(&plate, x, y)) {
			return true;
		}
	}
	return false;
}

bool infobar_click(struct wm *wm, double x, double y) {
	// A bar on its way in or out is not a thing to press, the same rule the
	// launcher follows: the press is the window's, and the bar's once it is out
	if (!wm->config.infobar_shown || wm->infobar.progress < 1.0) {
		return false;
	}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->infobar_tree == NULL || output->off) {
			continue;
		}
		struct wlr_box plate;
		infobar_plate_box(wm, output, &plate);
		if (!wlr_box_contains_point(&plate, x, y)) {
			continue;
		}
		for (int i = 0; i < wm->workspace_count; i++) {
			struct wlr_box box;
			infobar_dot_box(wm, output, i, &box);
			if (!wlr_box_contains_point(&box, x, y)) {
				continue;
			}
			// The keys' `workspace_switch()` toggles to the previous one
			// when it is given the current one; a press on the lit dot is
			// a press on the screen that is already there
			if (i + 1 != wm->workspace) {
				workspace_switch(wm, i + 1);
			}
			return true;
		}
		// The urgent window's cell: the press is the person saying "show me",
		// so the screen goes to the window — never the window to the screen,
		// which would mean the layout's boxes again for a window that already
		// has a place. The same two lines a foreign-toplevel bar's activate
		// runs, and the keys' `workspace_switch()`
		if (wm->infobar.jump_client != 0) {
			struct wlr_box cell;
			infobar_jump_box(wm, output, &cell);
			if (wlr_box_contains_point(&cell, x, y)) {
				int id = wm->infobar.jump_client;
				struct client *client;
				wl_list_for_each(client, &wm->clients, link) {
					if (client->id != id) {
						continue;
					}
					if (client->workspace != wm->workspace) {
						workspace_switch(wm, client->workspace);
					}
					wm_set_focus(wm, id);
					return true;
				}
			}
		}
		// The cells of the minimized and sticky windows: a press shows the
		// window's workspace, brings it back if it was minimized and focuses
		// it. A sticky cell is on this bar wherever its window lives
		for (int i = 0; i < wm->infobar.taskbar_count; i++) {
			struct wlr_box box;
			infobar_taskbar_box(wm, output, i, &box);
			if (!wlr_box_contains_point(&box, x, y)) {
				continue;
			}
			int id = wm->infobar.taskbar_client[i];
			struct client *client = find_client(wm, id);
			if (client != NULL) {
				if (client->workspace != wm->workspace) {
					workspace_switch(wm, client->workspace);
				}
				if (client->minimized) {
					client_set_minimized(wm, client, false);
				}
				wm_set_focus(wm, id);
			}
			return true;
		}
		// The slot the config names opens the calendar: a clock is a command,
		// so which press does that is a line of the file. A slot with nothing
		// drawn has no box to press
		const char *calendar = wm->config.infobar_calendar;
		if (calendar[0] != '\0') {
			for (int i = 0; i < wm->config.infobar_module.count; i++) {
				if (strcmp(wm->config.infobar_module.entry[i].name,
						calendar) != 0) {
					continue;
				}
				struct wlr_box box;
				infobar_module_box(wm, output, i, &box);
				if (box.width > 0
						&& wlr_box_contains_point(&box, x, y)) {
					calendar_toggle(wm, output, &box);
					return true;
				}
			}
		}
		// The idle inhibitor's dot after the badge: the switch, the same one
		// `inhibit_idle` moves
		struct wlr_box idle;
		infobar_idle_box(wm, output, &idle);
		if (wlr_box_contains_point(&idle, x, y)) {
			calendar_close(wm);
			idle_inhibit_toggle(wm);
			return true;
		}
		// The notification badge at the plate's right end: the list is opened
		// over it, and the calendar (the other popup in the same place) goes
		struct wlr_box badge;
		infobar_history_box(wm, output, &badge);
		if (wlr_box_contains_point(&badge, x, y)) {
			calendar_close(wm);
			history_toggle(wm, output, &badge);
			return true;
		}
		// The plate is above the windows and is not theirs: a press on it
		// that missed a dot is still the bar's and not the window's
		return true;
	}
	return false;
}

bool infobar_scroll(struct wm *wm, double delta) {
	if (!wm->config.infobar_shown || delta == 0.0) {
		return false;
	}
	if (!infobar_pointer_on(wm, wm->pointer_x, wm->pointer_y)) {
		return false;
	}
	int step = delta > 0 ? 1 : -1;
	// The wheel walks the workspaces this session has and wraps at its ends,
	// so a session with four steps 1..4 and never lands on a fifth
	int count = wm->workspace_count;
	int next = (wm->workspace - 1 + step + count) % count + 1;
	workspace_switch(wm, next);
	return true;
}

void infobar_module_text(struct wm *wm, int index, const char *text) {
	if (index < 0 || index >= INFOBAR_MODULES) {
		return;
	}
	if (wm->infobar.image[index] != NULL) {
		wlr_buffer_drop(wm->infobar.image[index]);
		wm->infobar.image[index] = NULL;
	}
	if (text != NULL && text[0] != '\0') {
		const struct infobar_module *module =
			&wm->config.infobar_module.entry[index];
		struct wlr_buffer *buffer;
		// A slot with a width of its own is a box: the line goes at its
		// left edge and the rest is transparent, so a clock that changes
		// from `9:59` to `10:00` does not move the dots
		if (module->width > 0) {
			buffer = text_draw_slot(text_font(wm->config.font), text,
				INFOBAR_INK, 0x00000000, INFOBAR_TEXT_PAD,
				module->width);
		} else {
			buffer = text_draw(text_font(wm->config.font), text,
				INFOBAR_INK, 0x00000000, INFOBAR_TEXT_PAD, -1);
		}
		wm->infobar.image[index] = buffer;
	}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->infobar_tree == NULL) {
			continue;
		}
		if (output->infobar_module[index] != NULL) {
			wlr_scene_buffer_set_buffer(output->infobar_module[index],
				wm->infobar.image[index]);
		}
		infobar_output_place(wm, output);
	}
}
