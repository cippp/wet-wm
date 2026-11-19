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
