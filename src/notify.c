#define _POSIX_C_SOURCE 200809L

#include "wm.h"

#include <stdio.h>
#include <string.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>

#include "text.h"

/* The one line the WM has to say something of its own: a config that does not
 * parse, and `notify` on the channel. It is not a client and it is not a layer
 * surface — it is a node of ours, above everything, for as long as the config
 * says. Text is the whole reason this file exists: a box with no message in it
 * would be a rectangle, and the message is what a person needs to read. */

/* Space between the letters and the plate's edge, and between the plate and the
 * top of the screen */
#define NOTIFY_PAD 10
#define NOTIFY_MARGIN 24

/* No message is wider than this share of the output: a config error is a
 * sentence, and a plate across the whole screen is not a notification */
#define NOTIFY_MAX_WIDTH 0.8

static void notify_dismiss(struct wm *wm) {
	if (wm->notify.tree != NULL) {
		wlr_scene_node_destroy(&wm->notify.tree->node);
		wm->notify.tree = NULL;
	}
	wm->notify.has_box = false;
}

#ifdef HAVE_FCFT

/* The message, drawn into pixels by the text module: the plate's colour under the
 * whole box and the line over it. The colours are the config's, read here rather
 * than at start-up, because the config is loaded after this module is
 * initialized — and a critical message is the critical pair */
static struct wlr_buffer *notify_draw(struct wm *wm, const char *text,
		enum notify_urgency urgency) {
	bool critical = urgency >= NOTIFY_CRITICAL;
	uint32_t foreground = critical ? wm->config.notify_critical_text_color
		: wm->config.notify_text_color;
	uint32_t background = critical ? wm->config.notify_critical_color
		: wm->config.notify_color;
	struct fcft_font *font = text_font(wm->config.font);
	return text_draw(font, text, foreground, background, NOTIFY_PAD, -1);
}

#endif

void notify_hide(struct wm *wm) {
	notify_dismiss(wm);
	if (wm->notify.timer != NULL) {
		wl_event_source_timer_update(wm->notify.timer, 0);
	}
}

bool notify_click(struct wm *wm, double x, double y) {
	const struct wlr_box *box = &wm->notify.box;
	if (wm->notify.tree == NULL || !wm->notify.has_box
			|| x < box->x || y < box->y
			|| x >= box->x + box->width || y >= box->y + box->height) {
		return false;
	}
	// A click is the notification's default action when it has one, and the
	// message goes either way: reason 2 is the person closing it, which is what
	// a click on a toast is
	notify_bus_activate(wm);
	notify_hide(wm);
	notify_bus_closed(wm, 2);
	return true;
}

static int notify_timeout(void *data) {
	struct wm *wm = data;

	notify_dismiss(wm);
	// A message from the bus is closed there too: the client that put it up
	// asked to be told, and a bar counts the notifications it still has to show
	notify_bus_closed(wm, 1);
	return 0;
}

#ifdef HAVE_FCFT

/* The screen the plate goes on: the one the pointer is on, which is the screen
 * `place_client()` gives a new window, because it is the one the person is
 * looking at. NULL when there is nothing to draw on */
static bool notify_box(struct wm *wm, struct wlr_box *box) {
	struct wlr_output *wlr_output = wlr_output_layout_output_at(
		wm->output_layout, wm->pointer_x, wm->pointer_y);
	wlr_output_layout_get_box(wm->output_layout, wlr_output, box);
	if (box->width <= 0 || box->height <= 0) {
		wlr_output_layout_get_box(wm->output_layout, NULL, box);
	}
	return box->width > 0 && box->height > 0;
}

/* The middle of the top edge, as wide as its message. A message wider than most
 * of the screen is drawn smaller rather than off the edge: a config error is a
 * line, and a line nobody can finish reading is not a message */
static void notify_place(struct wm *wm, struct wlr_scene_buffer *scene_buffer,
		const struct wlr_box *box) {
	int width = scene_buffer->dst_width > 0 ? scene_buffer->dst_width
		: scene_buffer->buffer != NULL ? scene_buffer->buffer->width : 0;
	int height = scene_buffer->dst_height > 0 ? scene_buffer->dst_height
		: scene_buffer->buffer != NULL ? scene_buffer->buffer->height : 0;
	int max = (int)(box->width * NOTIFY_MAX_WIDTH);
	if (width > max && max > 0) {
		height = height * max / width;
		wlr_scene_buffer_set_dest_size(scene_buffer, max, height);
		width = max;
	}
	int x = box->x + (box->width - width) / 2;
	if (x < box->x) {
		x = box->x;
	}
	wlr_scene_node_set_position(&wm->notify.tree->node, x,
		box->y + NOTIFY_MARGIN);
	// Where the plate ended up, as drawn: the pointer's click test, and the
	// same box a screenshot of the plate would have
	wm->notify.box = (struct wlr_box){ .x = x, .y = box->y + NOTIFY_MARGIN,
		.width = width, .height = height };
	wm->notify.has_box = true;
}

#endif

void notify_show(struct wm *wm, const char *text,
		enum notify_urgency urgency) {
	// Nothing is drawn with the effect off, and the log line the caller wrote is
	// all the message there is — the same as a build without a font
	if (wm->config.notify_timeout == 0) {
		return;
	}
	notify_dismiss(wm);

	if (!wm->notify.text) {
		// Reported once, at start-up: a machine without fcft is a build that
		// says what is wrong in the log and nowhere else
		return;
	}

#ifdef HAVE_FCFT
	struct wlr_buffer *buffer = notify_draw(wm, text, urgency);
	if (buffer == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot draw the message: %s", text);
		return;
	}
	struct wlr_scene_tree *tree = wlr_scene_tree_create(&wm->scene->tree);
	struct wlr_scene_buffer *scene_buffer = tree != NULL
		? wlr_scene_buffer_create(tree, buffer) : NULL;
	if (tree == NULL || scene_buffer == NULL) {
		wlr_scene_node_destroy(&tree->node);
		wlr_buffer_drop(buffer);
		wlr_log(WLR_ERROR, "wet: cannot draw the message: %s", text);
		return;
	}
	wlr_buffer_drop(buffer);
	wm->notify.tree = tree;
	struct wlr_box box;
	if (notify_box(wm, &box)) {
		notify_place(wm, scene_buffer, &box);
	}

	if (wm->notify.timer == NULL) {
		wm->notify.timer = wl_event_loop_add_timer(
			wl_display_get_event_loop(wm->display), notify_timeout, wm);
	}
	if (wm->notify.timer != NULL) {
		wl_event_source_timer_update(wm->notify.timer,
			wm->config.notify_timeout);
	}
#endif
}

bool notify_init(struct wm *wm) {
#ifdef HAVE_FCFT
	wm->notify.text = text_init();
	return true;
#else
	return false;
#endif
}

void notify_fini(struct wm *wm) {
	notify_dismiss(wm);
	if (wm->notify.timer != NULL) {
		wl_event_source_remove(wm->notify.timer);
		wm->notify.timer = NULL;
	}
	wm->notify.text = false;
}
