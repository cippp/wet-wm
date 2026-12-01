#define _POSIX_C_SOURCE 200809L

#include "text.h"

#include <drm_fourcc.h>
#include <pixman.h>

#include "icon.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/util/log.h>

#ifdef HAVE_FCFT
#include <fcft/fcft.h>
#endif

#ifdef HAVE_FCFT

/* The pixels of a line, written by the CPU: a `wlr_buffer` of our own, as the
 * background has for its picture. The scene's buffers are the renderer's. */
struct text_buffer {
	struct wlr_buffer base;
	uint32_t *pixels;
	size_t stride;
};

static void text_buffer_destroy(struct wlr_buffer *wlr_buffer) {
	struct text_buffer *buffer = wl_container_of(wlr_buffer, buffer, base);
	free(buffer->pixels);
	free(buffer);
}

static bool text_buffer_begin_data_ptr_access(struct wlr_buffer *wlr_buffer,
		uint32_t flags, void **data, uint32_t *format, size_t *stride) {
	struct text_buffer *buffer = wl_container_of(wlr_buffer, buffer, base);
	*data = buffer->pixels;
	*format = DRM_FORMAT_ARGB8888;
	*stride = buffer->stride;
	return true;
}

static void text_buffer_end_data_ptr_access(struct wlr_buffer *wlr_buffer) {
}

static const struct wlr_buffer_impl text_buffer_impl = {
	.destroy = text_buffer_destroy,
	.begin_data_ptr_access = text_buffer_begin_data_ptr_access,
	.end_data_ptr_access = text_buffer_end_data_ptr_access,
};

static struct fcft_font *font;
// What `font` was made from: a message that comes after a `font` line, or after
// a reload that changed it, is drawn with the new pattern and the old one goes
static char font_name[256];

bool text_init(void) {
	if (!fcft_init(FCFT_LOG_COLORIZE_NEVER, NULL, FCFT_LOG_CLASS_ERROR)) {
		return false;
	}
	// The compiled default, so a build with a font can say it has one before the
	// config is read; a `font` line replaces it when the first line is drawn
	if (text_font(TEXT_FONT_DEFAULT) == NULL) {
		fcft_fini();
		return false;
	}
	return true;
}

void text_fini(void) {
	if (font != NULL) {
		fcft_destroy(font);
		font = NULL;
		fcft_fini();
	}
	font_name[0] = '\0';
}

/* The font the pattern names, loaded on demand. A pattern that does not
 * resolve keeps the font that was there — a broken line is not a reason to have
 * no text at all — and says so */
struct fcft_font *text_font(const char *pattern) {
	if (pattern == NULL || pattern[0] == '\0') {
		pattern = TEXT_FONT_DEFAULT;
	}
	if (font != NULL && strcmp(pattern, font_name) == 0) {
		return font;
	}
	const char *names[] = { pattern };
	struct fcft_font *next = fcft_from_name(1, names, NULL);
	if (next == NULL) {
		wlr_log(WLR_ERROR, "wet: no font matches `%s`, keeping `%s`", pattern,
			font_name[0] == '\0' ? TEXT_FONT_DEFAULT : font_name);
		return font;
	}
	if (font != NULL) {
		fcft_destroy(font);
	}
	font = next;
	snprintf(font_name, sizeof(font_name), "%s", pattern);
	return font;
}

int text_height(struct fcft_font *font) {
	return font != NULL ? font->height : 0;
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

static pixman_color_t colour(uint32_t argb) {
	return (pixman_color_t){
		.red = (argb >> 16 & 0xff) << 8,
		.green = (argb >> 8 & 0xff) << 8,
		.blue = (argb & 0xff) << 8,
		.alpha = (argb >> 24 & 0xff) << 8,
	};
}

/* One glyph over the buffer, at the pen: a solid fill masked by the glyph's own
 * alpha, which is also what makes a colour emoji come out as itself (the
 * picture is the source, not the mask). The format says which it is: fcft
 * rasterizes a mask as A8 and a colour glyph as ARGB32; asking the picture
 * keeps this working with fcft releases before `is_color_glyph` existed. */
static void text_draw_glyph(struct fcft_font *font, pixman_image_t *image,
		pixman_image_t *fill, const struct fcft_glyph *glyph, int pen,
		int top) {
	if (glyph->pix == NULL) {
		return;
	}
	int x = pen + glyph->x;
	int y = top + font->ascent - glyph->y;
	if (pixman_image_get_format(glyph->pix) != PIXMAN_a8) {
		pixman_image_composite32(PIXMAN_OP_OVER, glyph->pix, NULL, image,
			0, 0, 0, 0, x, y, glyph->width, glyph->height);
	} else {
		pixman_image_composite32(PIXMAN_OP_OVER, fill, glyph->pix, image,
			0, 0, 0, 0, x, y, glyph->width, glyph->height);
	}
}

static struct wlr_buffer *text_draw_line(struct fcft_font *font,
		const char *text, uint32_t fg, uint32_t bg, int pad, int max_width,
		bool fill_width, const struct icon_image *icon, int gap) {
	if (font == NULL || text == NULL || text[0] == '\0') {
		return NULL;
	}
	size_t length = strlen(text);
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

	// The line's advance: where the next glyph starts, so the sum is where the
	// text ends
	int advance = 0;
	for (size_t i = 0; i < run->count; i++) {
		advance += run->glyphs[i]->advance.x;
	}

	// An icon is part of the line: it sits at the left edge, the text starts
	// after it, and the plate is as tall as the taller of the two
	int lead = icon != NULL ? icon->width + gap : 0;
	int content = font->height;
	if (icon != NULL && icon->height > content) {
		content = icon->height;
	}

	// A line that does not fit ends in an ellipsis: the biggest prefix whose
	// advance leaves room for the three dots, and the buffer is the width it was
	// given, so two titles in a row are two boxes of the same size
	size_t shown = run->count;
	int width = advance + lead + 2 * pad;
	struct fcft_text_run *ellipsis = NULL;
	if (max_width >= 0 && width > max_width) {
		uint32_t dots[] = { 0x2026 };
		ellipsis = fcft_rasterize_text_run_utf32(font, 1, dots,
			FCFT_SUBPIXEL_NONE);
		int dots_advance = 0;
		if (ellipsis != NULL) {
			for (size_t i = 0; i < ellipsis->count; i++) {
				dots_advance += ellipsis->glyphs[i]->advance.x;
			}
		}
		int budget = max_width - 2 * pad - lead - dots_advance;
		shown = 0;
		int used = 0;
		while (shown < run->count) {
			int step = run->glyphs[shown]->advance.x;
			if (used + step > budget) {
				break;
			}
			used += step;
			shown++;
		}
		width = max_width;
	} else if (fill_width && max_width > 0) {
		// A box wider than the line is not a cut line: the room after the
		// text is the slot's, and nothing is drawn there
		width = max_width;
	}

	int height = content + 2 * pad;
	if (width <= 0 || height <= 0) {
		if (ellipsis != NULL) {
			fcft_text_run_destroy(ellipsis);
		}
		fcft_text_run_destroy(run);
		return NULL;
	}

	struct text_buffer *buffer = calloc(1, sizeof(*buffer));
	if (buffer == NULL) {
		if (ellipsis != NULL) {
			fcft_text_run_destroy(ellipsis);
		}
		fcft_text_run_destroy(run);
		return NULL;
	}
	buffer->stride = (size_t)width * 4;
	buffer->pixels = calloc(1, buffer->stride * height);
	if (buffer->pixels == NULL) {
		free(buffer);
		if (ellipsis != NULL) {
			fcft_text_run_destroy(ellipsis);
		}
		fcft_text_run_destroy(run);
		return NULL;
	}
	wlr_buffer_init(&buffer->base, &text_buffer_impl, width, height);

	pixman_image_t *image = pixman_image_create_bits(PIXMAN_a8r8g8b8, width,
		height, buffer->pixels, buffer->stride);
	if (image == NULL) {
		wlr_buffer_drop(&buffer->base);
		if (ellipsis != NULL) {
			fcft_text_run_destroy(ellipsis);
		}
		fcft_text_run_destroy(run);
		return NULL;
	}
	pixman_color_t background = colour(bg);
	pixman_box32_t plate = { .x1 = 0, .y1 = 0, .x2 = width, .y2 = height };
	pixman_image_fill_boxes(PIXMAN_OP_SRC, image, &background, 1, &plate);

	pixman_color_t foreground = colour(fg);
	pixman_image_t *fill = pixman_image_create_solid_fill(&foreground);
	if (fill == NULL) {
		pixman_image_unref(image);
		wlr_buffer_drop(&buffer->base);
		if (ellipsis != NULL) {
			fcft_text_run_destroy(ellipsis);
		}
		fcft_text_run_destroy(run);
		return NULL;
	}

	// The picture, at the left edge and centred on the line. `lib/icon` hands
	// over premultiplied ARGB8888, which is what pixman's a8r8g8b8 is
	if (icon != NULL) {
		pixman_image_t *picture = pixman_image_create_bits(PIXMAN_a8r8g8b8,
			icon->width, icon->height, icon->pixels,
			(size_t)icon->width * 4);
		if (picture != NULL) {
			pixman_image_composite32(PIXMAN_OP_OVER, picture, NULL, image,
				0, 0, 0, 0, pad, pad + (content - icon->height) / 2,
				icon->width, icon->height);
			pixman_image_unref(picture);
		}
	}

	const int top = pad + (content - font->height) / 2;
	int pen = pad + lead;
	for (size_t i = 0; i < shown; i++) {
		const struct fcft_glyph *glyph = run->glyphs[i];
		text_draw_glyph(font, image, fill, glyph, pen, top);
		pen += glyph->advance.x;
	}
	if (ellipsis != NULL) {
		for (size_t i = 0; i < ellipsis->count; i++) {
			const struct fcft_glyph *glyph = ellipsis->glyphs[i];
			text_draw_glyph(font, image, fill, glyph, pen, top);
			pen += glyph->advance.x;
		}
		fcft_text_run_destroy(ellipsis);
	}

	pixman_image_unref(fill);
	pixman_image_unref(image);
	fcft_text_run_destroy(run);
	return &buffer->base;
}

struct wlr_buffer *text_draw(struct fcft_font *font, const char *text,
		uint32_t fg, uint32_t bg, int pad, int max_width) {
	return text_draw_line(font, text, fg, bg, pad, max_width, false, NULL, 0);
}

struct wlr_buffer *text_draw_icon(struct fcft_font *font, const char *text,
		uint32_t fg, uint32_t bg, int pad, int max_width,
		const struct icon_image *icon, int gap) {
	return text_draw_line(font, text, fg, bg, pad, max_width, false, icon, gap);
}

struct wlr_buffer *text_draw_slot(struct fcft_font *font, const char *text,
		uint32_t fg, uint32_t bg, int pad, int width) {
	return text_draw_line(font, text, fg, bg, pad, width, true, NULL, 0);
}

#else /* !HAVE_FCFT */

bool text_init(void) {
	return false;
}

void text_fini(void) {
}

struct fcft_font *text_font(const char *pattern) {
	return NULL;
}

int text_height(struct fcft_font *font) {
	return 0;
}

struct wlr_buffer *text_draw(struct fcft_font *font, const char *text,
		uint32_t fg, uint32_t bg, int pad, int max_width) {
	return NULL;
}

struct wlr_buffer *text_draw_icon(struct fcft_font *font, const char *text,
		uint32_t fg, uint32_t bg, int pad, int max_width,
		const struct icon_image *icon, int gap) {
	return NULL;
}

struct wlr_buffer *text_draw_slot(struct fcft_font *font, const char *text,
		uint32_t fg, uint32_t bg, int pad, int width) {
	return NULL;
}

#endif
