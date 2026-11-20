/*
 * Icons: from a name and a theme to pixels.
 *
 * The other side of `background`: a decoder that returns what a `wlr_buffer`
 * wants, so the caller never knows whether the picture was a PNG or an SVG. What
 * is here is the theme's own arithmetic — the base directories, the inheritance
 * chain, and which directory holds a size (the Icon Theme specification's rule,
 * not an approximation of it) — and the two decoders: libpng, already in the build
 * for the backdrop, and nanosvg, vendored because it is a header and nothing else.
 *
 * Two things it deliberately does not do: it draws no scene node (that is `src/`,
 * and the caller knows where the picture goes), and it does not resolve an
 * `app_id` to a `.desktop` file — that is the next step, and it is about a desktop
 * entry rather than about an icon.
 */

#ifndef WET_ICON_H
#define WET_ICON_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The largest picture a theme can ask for. A file on disk is not trusted with an
 * allocation inside the compositor: a 4096 px icon is a mistake or worse, and no
 * bar wants it */
#define ICON_MAX_SIZE 512

#define ICON_NAME_MAX 128
#define ICON_THEME_MAX 128
#define ICON_MESSAGE_MAX 256

/* One directory of a theme, with what its `index.theme` group says about sizes.
 * `path` is absolute and ends at the context directory (`.../48x48/apps`), which
 * is where the file is looked for. */
struct icon_theme_dir {
	char path[PATH_MAX];
	int size, min, max, threshold;
	bool scalable;
	/* Which theme in the chain it came from and where in `Directories` it was
	 * written: two directories that are equally good a size are decided by the
	 * order the theme lists them in, and then by the chain */
	int order;
	int chain;
};

/* A resolved theme: the theme itself plus everything it inherits, in the
 * specification's order (the theme first, `hicolor` last). */
struct icon_theme {
	char name[ICON_THEME_MAX];
	struct icon_theme_dir *dirs;
	size_t count;
};

/* Read the theme `name` and its inheritance chain out of the XDG data
 * directories (`$XDG_DATA_HOME`, then `$XDG_DATA_DIRS`, `hicolor` last). False
 * when no `index.theme` for it is installed; `err` says which name was looked
 * for. */
bool icon_theme_load(struct icon_theme *theme, const char *name, char *err,
		size_t errlen);
void icon_theme_fini(struct icon_theme *theme);

/* A picture, premultiplied ARGB8888 with the row stride of `width`: the layout a
 * `wlr_scene_buffer`'s buffer wants, and the same one a screenshot has. */
struct icon_image {
	uint32_t *pixels;
	int width, height;
};

/* The best picture in the theme for `name` at `size` (device pixels, the caller
 * multiplies by the output's scale): a PNG in the directory that holds the size
 * when there is one, the SVG otherwise. `size` is clamped to ICON_MAX_SIZE. False
 * with `err` set when the theme has no such icon, when neither decoder can read
 * what it found, or when this build has no rasterizer and the only file is an SVG
 * — which is `-Dsvg=disabled`, not an error in the theme. */
bool icon_lookup(const struct icon_theme *theme, const char *name, int size,
		struct icon_image *out, char *err, size_t errlen);

/* One file, for a caller that already has the path (a test, or the next step's
 * `.desktop` lookup). The format is the extension, in any case. */
bool icon_rasterize_file(const char *path, int size, struct icon_image *out,
		char *err, size_t errlen);

/* Frees the pixels. The scene buffer that referenced them has to be destroyed
 * first. */
void icon_image_fini(struct icon_image *image);

#endif
