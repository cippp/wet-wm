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

#ifndef WET_BACKGROUND_H
#define WET_BACKGROUND_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct wlr_box;
struct wlr_fbox;
struct wlr_scene_node;
struct wlr_scene_tree;

enum background_kind {
	BACKGROUND_SOLID,
	BACKGROUND_CHECKER,
	BACKGROUND_GRADIENT,
	BACKGROUND_IMAGE,
};

/* How a picture meets the output's box. `cover` is the default because it is what
a wallpaper usually wants — no band of the screen empty — and the others are
named the way a person names them rather than by their geometry. */
enum background_fit {
	// Scaled to cover the box and cropped from its middle: the aspect is kept
	BACKGROUND_COVER,
	// The whole picture, as large as fits, centred: the colour shows in the bands
	BACKGROUND_CONTAIN,
	// The box exactly, eked out in both directions: the aspect is not kept
	BACKGROUND_STRETCH,
	// Native size, repeated from the top left: what a pattern wallpaper wants
	BACKGROUND_TILE,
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
	// image: how it meets the output
	enum background_fit fit;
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
	// image: how it meets an output's box
	enum background_fit fit;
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

/* The encoder half of the same dependency: `width * height * 3` bytes of RGB,
 * top row first, as a PNG at `path`. It is here because libpng already is — a
 * hand-written writer would be a second implementation of the format's
 * checksums and filters, and the one thing the compositor has to write is a
 * screenshot. False in a build without the decoder too, with nothing written. */
bool background_png_write(const char *path, int width, int height,
		const unsigned char *rgb);

/* Frees what the background owns. The scene nodes that referenced the pixels have
 * to be destroyed first. */
void background_fini(struct background *background);

/* One output's backdrop, lowered under everything else in `parent`: a scene rect
 * for a gradient, a scene buffer for anything with pixels. */
struct wlr_scene_node *background_create(const struct background *background,
		struct wlr_scene_tree *parent, const struct wlr_box *box);

/* Where a picture goes for a fit mode, as the scene wants it: `dest` is the
 * rectangle on the screen (relative to the box) and `source` the part of the
 * picture in it, both in the box's own coordinates. `BACKGROUND_TILE` is not here
 * — a tile is generated as a buffer the box's size, so it is the whole picture
 * into the whole box. Exposed for the unit test: the arithmetic of `cover` and
 * `contain` is where a stretched or a cropped-wrong picture comes from, and it
 * needs no renderer to check. */
void background_fit_rects(const struct background *background,
		const struct wlr_box *box, struct wlr_box *dest, struct wlr_fbox *source);

#endif
