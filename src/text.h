/*
 * Text, drawn by the CPU: fcft rasterizes the glyphs and pixman composites them
 * into an ARGB buffer the scene can take. One implementation for everything the
 * WM draws itself — the toast and the titlebar — because two would not look the
 * same.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct fcft_font;
struct icon_image;
struct wlr_buffer;

/* The pattern a config that says nothing gets: the first consumer of text in
 * this WM, and the same string `fc-match` reads */
#define TEXT_FONT_DEFAULT "monospace:size=12"

/* fcft, and the default font. False when there is no fcft in the build, or when
 * the default does not resolve: the callers then draw nothing */
bool text_init(void);
void text_fini(void);

/* The font `pattern` names, loaded on demand and kept until another pattern is
 * asked for. A pattern that does not resolve keeps the font that was there and
 * says so — a broken config line is not a reason to have no text at all */
struct fcft_font *text_font(const char *pattern);

/* The line height of the font, which is what a titlebar's own height starts
 * from */
int text_height(struct fcft_font *font);

/* The pixels of one line, as a buffer the caller drops: `fg` and `bg` are
 * 0xAARRGGBB, `pad` is the space around the text on every side, and `max_width`
 * caps the whole buffer (< 0: the line's own width). A line that does not fit is
 * cut and ends in an ellipsis. NULL when there is nothing to draw or nothing
 * could be allocated. */
struct wlr_buffer *text_draw(struct fcft_font *font, const char *text,
		uint32_t fg, uint32_t bg, int pad, int max_width);

/* The same line with an icon at its left edge, `gap` px before the text: the
 * plate is as tall as the taller of the two and the text is centred on it. The
 * image is premultiplied ARGB8888 and is not freed — it is the caller's */
struct wlr_buffer *text_draw_icon(struct fcft_font *font, const char *text,
		uint32_t fg, uint32_t bg, int pad, int max_width,
		const struct icon_image *icon, int gap);

/* A card: the title in bold on its first row, the body wrapped under it on the
 * rows below, and an icon at the left edge, centred on the card. `max_width`
 * caps the whole buffer (< 0: the content's own width, and the body is only
 * broken at its newlines); a line that does not fit ends in an ellipsis. The
 * body may be empty, which is a card with the title alone. NULL when there is
 * nothing to draw, or when nothing could be allocated */
struct wlr_buffer *text_draw_card(struct fcft_font *font, const char *title,
		const char *body, uint32_t fg, uint32_t bg, int pad, int max_width,
		const struct icon_image *icon, int gap);

/* The same line in a box exactly `width` px wide, the text at its left edge and
 * the rest of the box transparent: a slot whose text changes width does not
 * move what is beside it. The line is cut with an ellipsis like any other when
 * it does not fit */
struct wlr_buffer *text_draw_slot(struct fcft_font *font, const char *text,
		uint32_t fg, uint32_t bg, int pad, int width);
