/*
 * The backdrop: what is behind every window.
 *
 * Four kinds, and the difference between them is how they reach the screen:
 *
 * - a solid colour, and a checker of cells: buffers filled from main memory,
 *   because the renderer's allocator (a GBM one) cannot be mapped by the CPU and
 *   a pattern has to be written before it is uploaded. A scenario needs cells it
 *   knows to the pixel (`checker 16 00ff00 ffffff` is dwl's test backdrop), and a
 *   compositor started with nothing configured should still have something under
 *   the windows.
 * - a gradient: a scene rect with the fork's gradient fill, so the GPU draws it
 *   and no buffer exists at all — the same API the focused window's border uses.
 * - an image, decoded from a PNG when the build has the decoder. A buffer, drawn
 *   cover-style: scaled to the output and cropped from its middle rather than
 *   stretched, so the picture keeps its aspect and no band is left empty. The
 *   pixels are owned by `struct background`, not by the buffers that reference
 *   them: one decoding feeds every output, and replacing the backdrop frees them
 *   once.
 */

#ifndef NEW_WM_BACKGROUND_H
#define NEW_WM_BACKGROUND_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct wlr_box;
struct wlr_scene_node;
struct wlr_scene_tree;

enum background_kind {
	BACKGROUND_SOLID,
	BACKGROUND_CHECKER,
	BACKGROUND_GRADIENT,
	BACKGROUND_IMAGE,
};

/* What a config file or the channel asked for, before anything is drawn: the
 * kind and the numbers that kind uses. An image is a path here because a picture
 * is decoded when the setting is applied, not when it is parsed — a file that
 * names a picture the build cannot read still has to be a file that applies, with
 * the colour under it. */
struct background_setting {
	enum background_kind kind;
	// solid: `a`; checker: the two cell colours; gradient: the two stops
	uint32_t a, b;
	// checker: the cell size in pixels
	int cell;
	// gradient: the angle in degrees, CSS convention (clockwise, 0 pointing up),
	// running from `a` at the start to `b` at the end
	float angle;
	// image: the path, as the file wrote it (`~` is the home directory)
	char path[PATH_MAX];
};

/* The backdrop itself, ready to draw: the setting plus the pixels of an image. */
struct background {
	enum background_kind kind;
	uint32_t a, b;
	int cell;
	float angle;
	// A decoded image in XRGB8888 and the size it was decoded at; NULL for the
	// other kinds. Owned here, freed by background_fini()
	uint32_t *pixels;
	int width, height;
};

void background_solid(struct background *background, uint32_t color);
void background_checker(struct background *background, int cell, uint32_t a,
		uint32_t b);
void background_gradient(struct background *background, float angle,
		uint32_t from, uint32_t to);

/* Decodes a picture into `background`: a PNG (its alpha composited over the colour
 * the struct already holds) or a JPEG (opaque, since the format has no alpha). The
 * format is the file's extension: `.png`, `.jpg` or `.jpeg`, in any case. `~` and
 * `~/...` name the user's home. A failure leaves the struct as it was, with the
 * reason in `err` — including a build without that decoder (`-Dwallpaper=disabled`,
 * or the library not found), which says so instead of drawing nothing. */
bool background_image(struct background *background, const char *path,
		char *err, size_t errlen);

/* The same decodes from bytes: what `background_image()` hands them once it has
 * read the file, and what a test can call with a picture it built itself. No file,
 * no output, no renderer. */
bool background_png(const void *data, size_t len, struct background *background,
		char *err, size_t errlen);
bool background_jpeg(const void *data, size_t len, struct background *background,
		char *err, size_t errlen);

/* Frees what the background owns. The scene nodes that referenced the pixels have
 * to be destroyed first. */
void background_fini(struct background *background);

/* One output's backdrop, lowered under everything else in `parent`: a scene rect
 * for a gradient, a scene buffer for anything with pixels. */
struct wlr_scene_node *background_create(const struct background *background,
		struct wlr_scene_tree *parent, const struct wlr_box *box);

#endif
