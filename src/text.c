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
// The bold face of the same pattern, for a notification card's title: made on
// the first card and kept under its pattern like the regular font is
static struct fcft_font *bold_font;
static char bold_name[300];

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
	if (bold_font != NULL) {
		fcft_destroy(bold_font);
		bold_font = NULL;
	}
	font_name[0] = '\0';
	bold_name[0] = '\0';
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

/* The bold face of the pattern the regular font was made from. A pattern that
 * has no bold face keeps the regular font — a card with a title in the weight
 * the font can give is better than no card */
static struct fcft_font *text_font_bold(void) {
	if (font == NULL) {
		return NULL;
	}
	const char *base = font_name[0] != '\0' ? font_name : TEXT_FONT_DEFAULT;
	char pattern[sizeof(bold_name)];
	snprintf(pattern, sizeof(pattern), "%s:weight=bold", base);
	if (bold_font != NULL && strcmp(pattern, bold_name) == 0) {
		return bold_font;
	}
	const char *names[] = { pattern };
	struct fcft_font *next = fcft_from_name(1, names, NULL);
	if (next == NULL) {
		return font;
	}
	if (bold_font != NULL) {
		fcft_destroy(bold_font);
	}
	bold_font = next;
	snprintf(bold_name, sizeof(bold_name), "%s", pattern);
	return bold_font;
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

/* The advance of a piece of a line, in pixels: the card's wrapping and its
 * width are decided before a buffer exists */
static int text_advance(struct fcft_font *font, const char *text, size_t length) {
	if (font == NULL || length == 0) {
		return 0;
	}
	char *copy = strndup(text, length);
	if (copy == NULL) {
		return 0;
	}
	size_t capacity = length + 1;
	uint32_t *codepoints = malloc(capacity * sizeof(*codepoints));
	if (codepoints == NULL) {
		free(copy);
		return 0;
	}
	size_t count = utf8_decode(copy, codepoints, capacity);
	free(copy);
	struct fcft_text_run *run = fcft_rasterize_text_run_utf32(font, count,
		codepoints, FCFT_SUBPIXEL_NONE);
	free(codepoints);
	if (run == NULL) {
		return 0;
	}
	int advance = 0;
	for (size_t i = 0; i < run->count; i++) {
		advance += run->glyphs[i]->advance.x;
	}
	fcft_text_run_destroy(run);
	return advance;
}

/* The body's rows: one string and its advance each. Grown as the wrapping
 * needs them, so a body with many rows has no fixed cap */
struct card_line {
	char *text;
	int width;
};

struct card_lines {
	struct card_line *items;
	int count;
	int capacity;
	bool failed;
};

static void card_lines_fini(struct card_lines *lines) {
	for (int i = 0; i < lines->count; i++) {
		free(lines->items[i].text);
	}
	free(lines->items);
	memset(lines, 0, sizeof(*lines));
}

static void card_lines_add(struct card_lines *lines, struct fcft_font *font,
		const char *text, size_t length, int width) {
	if (lines->failed) {
		return;
	}
	if (lines->count == lines->capacity) {
		int grown = lines->capacity == 0 ? 4 : lines->capacity * 2;
		struct card_line *more = realloc(lines->items,
			(size_t)grown * sizeof(*more));
		if (more == NULL) {
			lines->failed = true;
			return;
		}
		lines->items = more;
		lines->capacity = grown;
	}
	char *copy = strndup(text, length);
	if (copy == NULL) {
		lines->failed = true;
		return;
	}
	lines->items[lines->count++] = (struct card_line){
		.text = copy, .width = width,
	};
	(void)font;
}

/* The longest prefix of `text` that fits `budget` px, at a UTF-8 boundary; at
 * least one whole codepoint when even that is too wide */
static size_t card_fit(struct fcft_font *font, const char *text, size_t length,
		int budget) {
	size_t take = length;
	while (take > 0) {
		// Never stop inside a UTF-8 sequence: a byte with the top bits 10 is
		// a continuation and belongs to the codepoint before it
		while (take > 1 && take < length
				&& ((unsigned char)text[take] & 0xc0) == 0x80) {
			take--;
		}
		if (text_advance(font, text, take) <= budget) {
			break;
		}
		take--;
	}
	if (take == 0) {
		take = 1;
		while (take < length
				&& ((unsigned char)text[take] & 0xc0) == 0x80) {
			take++;
		}
	}
	return take;
}

/* `body` cut into rows no wider than `budget` px: a break at a space, a word
 * that is longer than a row cut where it reaches the budget, and an explicit
 * newline a row of its own. `budget` <= 0 only breaks at the newlines */
static bool text_wrap(struct fcft_font *font, const char *body, int budget,
		struct card_lines *lines) {
	size_t length = strlen(body);
	// A line is never longer than the body it is cut from, and the single
	// spaces put back are the spaces the body had
	char *line = malloc(length + 1);
	if (line == NULL) {
		return false;
	}
	line[0] = '\0';
	const char *p = body;
	while (*p != '\0') {
		if (*p == '\n' || *p == '\r') {
			if (*p == '\r' && p[1] == '\n') {
				p++;
			}
			p++;
			size_t line_len = strlen(line);
			if (line_len > 0) {
				card_lines_add(lines, font, line, line_len,
					text_advance(font, line, line_len));
				line[0] = '\0';
			} else if (lines->count > 0 && *p != '\0') {
				// An empty row between two blocks is kept as a gap
				card_lines_add(lines, font, "", 0, 0);
			}
			continue;
		}
		if (*p == ' ' || *p == '\t') {
			p++;
			continue;
		}
		const char *word = p;
		while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\n'
				&& *p != '\r') {
			p++;
		}
		const char *rest = word;
		size_t rest_len = (size_t)(p - word);
		while (rest_len > 0) {
			size_t line_len = strlen(line);
			bool has_space = line_len > 0;
			size_t cand_len = line_len + (has_space ? 1 : 0) + rest_len;
			char *cand = malloc(cand_len + 1);
			int width = 0;
			if (cand != NULL) {
				if (has_space) {
					memcpy(cand, line, line_len);
					cand[line_len] = ' ';
					memcpy(cand + line_len + 1, rest, rest_len);
				} else {
					memcpy(cand, rest, rest_len);
				}
				cand[cand_len] = '\0';
				width = text_advance(font, cand, cand_len);
				free(cand);
			}
			if (budget <= 0 || width <= budget || rest_len == 1) {
				// The whole word fits on the line (a one-codepoint room
				// is taken even if the budget is tiny: a visible cut)
				if (has_space) {
					line[line_len] = ' ';
					line_len++;
				}
				memcpy(line + line_len, rest, rest_len);
				line[line_len + rest_len] = '\0';
				rest_len = 0;
				break;
			}
			if (has_space) {
				// Flush what the line has, and try the word from its start
				card_lines_add(lines, font, line, line_len,
					text_advance(font, line, line_len));
				line[0] = '\0';
				continue;
			}
			// The line is empty and the word alone is too long: cut it
			size_t take = card_fit(font, rest, rest_len, budget);
			card_lines_add(lines, font, rest, take,
				text_advance(font, rest, take));
			rest += take;
			rest_len -= take;
		}
	}
	size_t line_len = strlen(line);
	if (line_len > 0) {
		card_lines_add(lines, font, line, line_len,
			text_advance(font, line, line_len));
	}
	free(line);
	return !lines->failed;
}

/* One drawn line over the card at (x, y): the line is a text_buffer already
 * filled with its glyphs over transparent, and it is dropped here */
static void card_composite(pixman_image_t *image, struct wlr_buffer *line,
		int x, int y) {
	if (line == NULL) {
		return;
	}
	struct text_buffer *source = wl_container_of(line, source, base);
	pixman_image_t *picture = pixman_image_create_bits(PIXMAN_a8r8g8b8,
		source->base.width, source->base.height, source->pixels,
		source->stride);
	if (picture != NULL) {
		pixman_image_composite32(PIXMAN_OP_OVER, picture, NULL, image,
			0, 0, 0, 0, x, y, source->base.width, source->base.height);
		pixman_image_unref(picture);
	}
	wlr_buffer_drop(line);
}

struct wlr_buffer *text_draw_card(struct fcft_font *font, const char *title,
		const char *body, uint32_t fg, uint32_t bg, int pad, int max_width,
		const struct icon_image *icon, int gap) {
	bool has_title = title != NULL && title[0] != '\0';
	bool has_body = body != NULL && body[0] != '\0';
	if (font == NULL || (!has_title && !has_body)) {
		return NULL;
	}
	struct fcft_font *title_font = has_title ? text_font_bold() : NULL;
	if (title_font == NULL) {
		title_font = font;
	}
	const int lead = icon != NULL ? icon->width + gap : 0;
	int budget = max_width >= 0 ? max_width - 2 * pad - lead : -1;
	if (budget == 0) {
		budget = 1;
	}
	struct card_lines lines = {0};
	if (has_body && !text_wrap(font, body, budget, &lines)) {
		card_lines_fini(&lines);
		return NULL;
	}
	int content_width = has_title
		? text_advance(title_font, title, strlen(title)) : 0;
	if (budget > 0 && content_width > budget) {
		content_width = budget;
	}
	for (int i = 0; i < lines.count; i++) {
		if (lines.items[i].width > content_width) {
			content_width = lines.items[i].width;
		}
	}
	if (content_width < 1) {
		content_width = 1;
	}
	int title_height = has_title ? title_font->height : 0;
	int body_gap = has_title && lines.count > 0 ? 2 : 0;
	int text_height = title_height + body_gap + lines.count * font->height;
	int content_height = text_height;
	if (icon != NULL && icon->height > content_height) {
		content_height = icon->height;
	}
	int width = 2 * pad + lead + content_width;
	int height = 2 * pad + content_height;
	if (width <= 0 || height <= 0) {
		card_lines_fini(&lines);
		return NULL;
	}
	struct text_buffer *buffer = calloc(1, sizeof(*buffer));
	if (buffer == NULL) {
		card_lines_fini(&lines);
		return NULL;
	}
	buffer->stride = (size_t)width * 4;
	buffer->pixels = calloc(1, buffer->stride * (size_t)height);
	if (buffer->pixels == NULL) {
		free(buffer);
		card_lines_fini(&lines);
		return NULL;
	}
	wlr_buffer_init(&buffer->base, &text_buffer_impl, width, height);
	pixman_image_t *image = pixman_image_create_bits(PIXMAN_a8r8g8b8, width,
		height, buffer->pixels, buffer->stride);
	if (image == NULL) {
		wlr_buffer_drop(&buffer->base);
		card_lines_fini(&lines);
		return NULL;
	}
	pixman_color_t background = colour(bg);
	pixman_box32_t plate = { .x1 = 0, .y1 = 0, .x2 = width, .y2 = height };
	pixman_image_fill_boxes(PIXMAN_OP_SRC, image, &background, 1, &plate);

	if (icon != NULL) {
		pixman_image_t *picture = pixman_image_create_bits(PIXMAN_a8r8g8b8,
			icon->width, icon->height, icon->pixels,
			(size_t)icon->width * 4);
		if (picture != NULL) {
			pixman_image_composite32(PIXMAN_OP_OVER, picture, NULL, image,
				0, 0, 0, 0, pad, pad + (content_height - icon->height) / 2,
				icon->width, icon->height);
			pixman_image_unref(picture);
		}
	}

	int text_x = pad + lead;
	int cursor = pad;
	if (has_title) {
		card_composite(image, text_draw_line(title_font, title, fg, 0, 0,
			budget, false, NULL, 0), text_x, cursor);
		cursor += title_height + body_gap;
	}
	for (int i = 0; i < lines.count; i++) {
		if (lines.items[i].text[0] != '\0') {
			card_composite(image, text_draw_line(font, lines.items[i].text,
				fg, 0, 0, budget, false, NULL, 0), text_x, cursor);
		}
		cursor += font->height;
	}
	pixman_image_unref(image);
	card_lines_fini(&lines);
	return &buffer->base;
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

struct wlr_buffer *text_draw_card(struct fcft_font *font, const char *title,
		const char *body, uint32_t fg, uint32_t bg, int pad, int max_width,
		const struct icon_image *icon, int gap) {
	return NULL;
}

struct wlr_buffer *text_draw_slot(struct fcft_font *font, const char *text,
		uint32_t fg, uint32_t bg, int pad, int width) {
	return NULL;
}

#endif
