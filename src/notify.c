#define _POSIX_C_SOURCE 200809L

#include "wm.h"

#include <drm_fourcc.h>
#include <pixman.h>
#include <stdio.h>
#include <string.h>
#include <wayland-server-core.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>

#ifdef HAVE_FCFT
#include <fcft/fcft.h>
#endif

/* The one line the WM has to say something of its own: a config that does not
 * parse, and `notify` on the channel. It is not a client and it is not a layer
 * surface — it is a node of ours, above everything, for as long as the config
 * says. Text is the whole reason this file exists: a box with no message in it
 * would be a rectangle, and the message is what a person needs to read. */

/* The font a file that says nothing gets, the way a bar has one: the first
 * consumer of text in this WM, and the pattern is the one the rest of the
 * desktop takes (`fc-match` reads the same string). `font` in the config is the
 * same thing, read when a message is drawn rather than at start-up, because the
 * config is loaded after this module is initialized */
#define NOTIFY_FONT "monospace:size=12"

/* The message's own look: a dark plate and light letters, the way every toast
 * looks. Theme keys are not this: they arrive with the bar, which is where a
 * person tunes them */
#define NOTIFY_BACKGROUND 0xff1d2021
#define NOTIFY_TEXT 0xffebdbb2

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
}

#ifdef HAVE_FCFT

/* The pixels of the plate, written by the CPU: a `wlr_buffer` of our own, as the
 * background has for its picture. The scene's buffers are the renderer's. */
struct notify_buffer {
	struct wlr_buffer base;
	uint32_t *pixels;
	size_t stride;
};

static void notify_buffer_destroy(struct wlr_buffer *wlr_buffer) {
	struct notify_buffer *buffer = wl_container_of(wlr_buffer, buffer, base);
	free(buffer->pixels);
	free(buffer);
}

static bool notify_buffer_begin_data_ptr_access(struct wlr_buffer *wlr_buffer,
		uint32_t flags, void **data, uint32_t *format, size_t *stride) {
	struct notify_buffer *buffer = wl_container_of(wlr_buffer, buffer, base);
	*data = buffer->pixels;
	*format = DRM_FORMAT_ARGB8888;
	*stride = buffer->stride;
	return true;
}

static void notify_buffer_end_data_ptr_access(struct wlr_buffer *wlr_buffer) {
}

static const struct wlr_buffer_impl notify_buffer_impl = {
	.destroy = notify_buffer_destroy,
	.begin_data_ptr_access = notify_buffer_begin_data_ptr_access,
	.end_data_ptr_access = notify_buffer_end_data_ptr_access,
};

static struct fcft_font *font;
// What `font` was made from: a message that comes after a `font` line, or after
// a reload that changed it, is drawn with the new pattern and the old one goes
static char font_name[FONT_NAME];

/* The message's font, loaded on demand: the compile-time default when the file
 * says nothing, and whatever it says otherwise. A pattern that does not
 * resolve keeps the font that was there — a broken line is not a reason to have
 * no message at all — and says so */
static bool notify_use_font(const char *name) {
	if (font != NULL && strcmp(name, font_name) == 0) {
		return true;
	}
	const char *names[] = { name };
	struct fcft_font *next = fcft_from_name(1, names, NULL);
	if (next == NULL) {
		wlr_log(WLR_ERROR, "wet: no font matches `%s`, keeping `%s`", name,
			font_name[0] == '\0' ? NOTIFY_FONT : font_name);
		return font != NULL;
	}
	if (font != NULL) {
		fcft_destroy(font);
	}
	font = next;
	snprintf(font_name, sizeof(font_name), "%s", name);
	return true;
}

/* UTF-8 to the codepoints fcft takes. Written here and not with `mbrtoc32()`
 * because that one reads the locale, and a compositor's messages are UTF-8
 * whether or not the session says so. A byte that is not a sequence becomes
 * U+FFFD: a broken message is better than no message. */
static size_t utf8_decode(const char *text, uint32_t *out, size_t capacity) {
	const unsigned char *p = (const unsigned char *)text;
	size_t count = 0;

	while (*p != '\0' && count < capacity) {
		uint32_t cp;
		int extra;
		if (*p < 0x80) {
			cp = *p;
			extra = 0;
		} else if ((*p & 0xe0) == 0xc0) {
			cp = *p & 0x1f;
			extra = 1;
		} else if ((*p & 0xf0) == 0xe0) {
			cp = *p & 0x0f;
			extra = 2;
		} else if ((*p & 0xf8) == 0xf0) {
			cp = *p & 0x07;
			extra = 3;
		} else {
			out[count++] = 0xfffd;
			p++;
			continue;
		}
		p++;
		bool valid = true;
		for (int i = 0; i < extra; i++) {
			if ((*p & 0xc0) != 0x80) {
				valid = false;
				break;
			}
			cp = (cp << 6) | (*p & 0x3f);
			p++;
		}
		if (!valid) {
			out[count++] = 0xfffd;
			continue;
		}
		out[count++] = cp;
	}
	return count;
}

/* The message, drawn into pixels: the plate's colour under the whole box and one
 * composite per glyph, a solid fill masked by the glyph's own alpha — which is
 * also what makes a colour emoji come out as itself (`is_color_glyph`: the
 * picture is the source, not the mask). */
static struct wlr_buffer *notify_draw(const char *text) {
	size_t length = strlen(text);
	if (length == 0) {
		return NULL;
	}
	uint32_t *codepoints = malloc((length + 1) * sizeof(*codepoints));
	if (codepoints == NULL) {
		return NULL;
	}
	size_t count = utf8_decode(text, codepoints, length);
	struct fcft_text_run *run = fcft_rasterize_text_run_utf32(font, count,
		codepoints, FCFT_SUBPIXEL_NONE);
	free(codepoints);
	if (run == NULL) {
		return NULL;
	}

	// The box: the line's advance, the font's line height, and the padding
	// around both. `advance` is what the next glyph starts at, so the sum is
	// where the text ends
	int width = NOTIFY_PAD * 2;
	int height = font->height + NOTIFY_PAD * 2;
	for (size_t i = 0; i < run->count; i++) {
		width += run->glyphs[i]->advance.x;
	}

	struct notify_buffer *buffer = calloc(1, sizeof(*buffer));
	if (buffer == NULL) {
		fcft_text_run_destroy(run);
		return NULL;
	}
	buffer->stride = (size_t)width * 4;
	buffer->pixels = calloc(1, buffer->stride * height);
	if (buffer->pixels == NULL) {
		free(buffer);
		fcft_text_run_destroy(run);
		return NULL;
	}
	wlr_buffer_init(&buffer->base, &notify_buffer_impl, width, height);

	pixman_image_t *image = pixman_image_create_bits(PIXMAN_a8r8g8b8, width,
		height, buffer->pixels, buffer->stride);
	if (image == NULL) {
		wlr_buffer_drop(&buffer->base);
		fcft_text_run_destroy(run);
		return NULL;
	}
	pixman_color_t background = {
		.red = (NOTIFY_BACKGROUND >> 16 & 0xff) << 8,
		.green = (NOTIFY_BACKGROUND >> 8 & 0xff) << 8,
		.blue = (NOTIFY_BACKGROUND & 0xff) << 8,
		.alpha = (NOTIFY_BACKGROUND >> 24 & 0xff) << 8,
	};
	pixman_box32_t plate = { .x1 = 0, .y1 = 0, .x2 = width, .y2 = height };
	pixman_image_fill_boxes(PIXMAN_OP_SRC, image, &background, 1, &plate);

	pixman_color_t foreground = {
		.red = (NOTIFY_TEXT >> 16 & 0xff) << 8,
		.green = (NOTIFY_TEXT >> 8 & 0xff) << 8,
		.blue = (NOTIFY_TEXT & 0xff) << 8,
		.alpha = (NOTIFY_TEXT >> 24 & 0xff) << 8,
	};
	pixman_image_t *fill = pixman_image_create_solid_fill(&foreground);
	if (fill == NULL) {
		pixman_image_unref(image);
		wlr_buffer_drop(&buffer->base);
		fcft_text_run_destroy(run);
		return NULL;
	}

	int pen = NOTIFY_PAD;
	for (size_t i = 0; i < run->count; i++) {
		const struct fcft_glyph *glyph = run->glyphs[i];
		if (glyph->pix == NULL) {
			pen += glyph->advance.x;
			continue;
		}
		int x = pen + glyph->x;
		int y = NOTIFY_PAD + font->ascent - glyph->y;
		if (glyph->is_color_glyph) {
			pixman_image_composite32(PIXMAN_OP_OVER, glyph->pix, NULL, image,
				0, 0, 0, 0, x, y, glyph->width, glyph->height);
		} else {
			pixman_image_composite32(PIXMAN_OP_OVER, fill, glyph->pix, image,
				0, 0, 0, 0, x, y, glyph->width, glyph->height);
		}
		pen += glyph->advance.x;
	}

	pixman_image_unref(fill);
	pixman_image_unref(image);
	fcft_text_run_destroy(run);
	return &buffer->base;
}


void notify_hide(struct wm *wm) {
	notify_dismiss(wm);
	if (wm->notify.timer != NULL) {
		wl_event_source_timer_update(wm->notify.timer, 0);
	}
}

static int notify_timeout(void *data) {
	struct wm *wm = data;

	notify_dismiss(wm);
	// A message from the bus is closed there too: the client that put it up
	// asked to be told, and a bar counts the notifications it still has to show
	notify_bus_closed(wm, 1);
	return 0;
}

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
	int max = (int)(box->width * NOTIFY_MAX_WIDTH);
	if (width > max && max > 0) {
		int height = scene_buffer->buffer != NULL
			? scene_buffer->buffer->height : 0;
		wlr_scene_buffer_set_dest_size(scene_buffer, max,
			height * max / width);
		width = max;
	}
	int x = box->x + (box->width - width) / 2;
	if (x < box->x) {
		x = box->x;
	}
	wlr_scene_node_set_position(&wm->notify.tree->node, x,
		box->y + NOTIFY_MARGIN);
}

#endif

void notify_show(struct wm *wm, const char *text) {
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
	const char *name = wm->config.font[0] != '\0' ? wm->config.font
		: NOTIFY_FONT;
	if (!notify_use_font(name)) {
		return;
	}
	struct wlr_buffer *buffer = notify_draw(text);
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
	if (!fcft_init(FCFT_LOG_COLORIZE_NEVER, NULL, FCFT_LOG_CLASS_ERROR)) {
		return false;
	}
	// The compiled default, so a build with a font can say it has one before the
	// config is read; a `font` line replaces it when the first message comes
	if (!notify_use_font(NOTIFY_FONT)) {
		fcft_fini();
		return false;
	}
	wm->notify.text = true;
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
#ifdef HAVE_FCFT
	if (font != NULL) {
		fcft_destroy(font);
		font = NULL;
		fcft_fini();
	}
#endif
	wm->notify.text = false;
}
