/*
 * The backdrop: what is behind every window.
 *
 * One scene buffer per output, filled from main memory, because the renderer's
 * allocator (a GBM one) cannot be mapped by the CPU and a picture has to be
 * written before it is uploaded. Two kinds share the code:
 *
 * - a pattern, generated here: a solid colour, or a checker of cells. A scenario
 *   needs cells it knows to the pixel (`checker 16 00ff00 ffffff` is dwl's test
 *   wallpaper), and a compositor started with nothing configured should still
 *   have something under the windows.
 * - an image, decoded from a PNG when the build found libpng. It is drawn
 *   cover-style: scaled to the output and cropped from its middle rather than
 *   stretched, so the picture keeps its aspect and no band is left empty.
 *
 * The pixels of an image are owned by `struct wallpaper`, not by the buffers that
 * reference them: one decoding feeds every output, and replacing the wallpaper
 * frees them once.
 */

#ifndef NEW_WM_WALLPAPER_H
#define NEW_WM_WALLPAPER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct wlr_box;
struct wlr_scene_buffer;
struct wlr_scene_tree;

struct wallpaper {
	// 0 is a solid colour, otherwise the cell size of the checker
	int cell;
	// The colour, and the checker's second colour
	uint32_t a, b;
	// A decoded image in XRGB8888 and the size it was decoded at; NULL for a
	// pattern. Owned here, freed by wallpaper_fini()
	uint32_t *pixels;
	int width, height;
};

/* A solid colour, or a checker of `cell` pixels in two colours. */
void wallpaper_solid(struct wallpaper *wallpaper, uint32_t color);
void wallpaper_checker(struct wallpaper *wallpaper, int cell, uint32_t a,
		uint32_t b);

/* Decodes a PNG into `wallpaper`, and composites its alpha over the colour the
 * struct already holds. `~` and `~/...` name the user's home. A failure leaves
 * the struct as it was, with the reason in `err` — including a build without the
 * decoder (`-Dwallpaper=disabled`, or no libpng found), which says so instead of
 * drawing nothing. */
bool wallpaper_image(struct wallpaper *wallpaper, const char *path, char *err,
		size_t errlen);

/* The same decode from bytes: what `wallpaper_image()` hands it once it has read
 * the file, and what a test can call with a picture it built itself. No file, no
 * output, no renderer. */
bool wallpaper_png(const void *data, size_t len, struct wallpaper *wallpaper,
		char *err, size_t errlen);

/* Frees what the wallpaper owns. The scene buffers that referenced the pixels
 * have to be destroyed first. */
void wallpaper_fini(struct wallpaper *wallpaper);

/* One output's wallpaper: a scene buffer at the output's place, lowered under
 * everything else in `parent`. */
struct wlr_scene_buffer *wallpaper_create(const struct wallpaper *wallpaper,
		struct wlr_scene_tree *parent, const struct wlr_box *box);

#endif
