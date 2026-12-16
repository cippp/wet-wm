/*
 * Icons from a theme: the directories, the sizes, and the two decoders.
 *
 * The theme side is the Icon Theme specification and nothing cleverer: `index.theme`
 * lists the directories and gives each one a `Size` and a `Type`, `Inherits` names
 * the theme to look in when this one has no such icon, and `hicolor` is the one
 * every theme ends at. A size is chosen the way the specification says — a
 * directory whose range contains the wanted size, then the nearest larger, then the
 * nearest smaller, then a scalable one — because getting that wrong is how an icon
 * comes out at 16 px in a 24 px slot.
 *
 * The decoders: libpng when the build has it (the backdrop already needs it), and
 * nanosvg, which is compiled into the binary and so cannot be made to disappear by
 * a package update. What nanosvg cannot read is written in
 * `docs/design-decisions/icons.md`: no CSS, no text, no filters.
 */

#include "icon.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef HAVE_NANOSVG
#include "nanosvg/nanosvg.h"
#include "nanosvg/nanosvgrast.h"
#endif

#ifdef HAVE_LIBPNG
#include <png.h>
#endif

#define ICON_DIRS_MAX 128
#define ICON_CHAIN_MAX 8

/*
 * index.theme, read as what it is: groups of `key=value` lines. Nothing is
 * inherited between groups by this parser — the specification's own rule (the
 * directory group takes what the Icon Theme group does not say) is applied by the
 * reader below, where the default it falls back to is known.
 */
struct ini_line {
	char group[ICON_THEME_MAX];
	char key[64];
	char *value;
};

struct ini {
	struct ini_line *lines;
	size_t count;
};

static void ini_fini(struct ini *ini) {
	for (size_t i = 0; i < ini->count; i++) {
		free(ini->lines[i].value);
	}
	free(ini->lines);
	ini->lines = NULL;
	ini->count = 0;
}

static void trim(char *text) {
	char *start = text;
	while (*start == ' ' || *start == '\t') {
		start++;
	}
	if (start != text) {
		memmove(text, start, strlen(start) + 1);
	}
	char *end = text + strlen(text);
	while (end > text && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r'
			|| end[-1] == '\n')) {
		*--end = '\0';
	}
}

static bool ini_read(const char *path, struct ini *ini) {
	FILE *file = fopen(path, "r");
	if (file == NULL) {
		return false;
	}
	size_t line_size = 0;
	char *line = NULL;
	char group[ICON_THEME_MAX] = "";
	size_t capacity = 0;
	while (getline(&line, &line_size, file) != -1) {
		trim(line);
		if (line[0] == '#' || line[0] == '\0') {
			continue;
		}
		if (line[0] == '[') {
			char *close = strchr(line, ']');
			if (close == NULL) {
				continue;
			}
			*close = '\0';
			snprintf(group, sizeof(group), "%s", line + 1);
			trim(group);
			continue;
		}
		char *equals = strchr(line, '=');
		if (equals == NULL || group[0] == '\0') {
			continue;
		}
		*equals = '\0';
		char *key = line;
		char *value = equals + 1;
		trim(key);
		trim(value);
		if (ini->count == capacity) {
			size_t grown = capacity == 0 ? 32 : capacity * 2;
			struct ini_line *more = realloc(ini->lines,
				grown * sizeof(*more));
			if (more == NULL) {
				free(line);
				fclose(file);
				ini_fini(ini);
				return false;
			}
			ini->lines = more;
			capacity = grown;
		}
		char *copy = strdup(value);
		if (copy == NULL) {
			free(line);
			fclose(file);
			ini_fini(ini);
			return false;
		}
		struct ini_line *entry = &ini->lines[ini->count++];
		snprintf(entry->group, sizeof(entry->group), "%s", group);
		// The key has a fixed field; the value is the theme's own text and can
		// be longer than any buffer we would guess (hicolor's `Directories` is
		// thousands of characters), so it is kept whole on the heap.
		snprintf(entry->key, sizeof(entry->key), "%.*s",
			(int)sizeof(entry->key) - 1, key);
		entry->value = copy;
	}
	free(line);
	fclose(file);
	return true;
}

static const char *ini_value(const struct ini *ini, const char *group,
		const char *key) {
	for (size_t i = 0; i < ini->count; i++) {
		if (strcmp(ini->lines[i].group, group) == 0
				&& strcmp(ini->lines[i].key, key) == 0) {
			return ini->lines[i].value;
		}
	}
	return NULL;
}

static int ini_int(const struct ini *ini, const char *group, const char *key,
		int fallback) {
	const char *value = ini_value(ini, group, key);
	if (value == NULL || *value == '\0') {
		return fallback;
	}
	char *end = NULL;
	long parsed = strtol(value, &end, 10);
	if (end == value) {
		return fallback;
	}
	return (int)parsed;
}

/* The XDG data directories, in the order the specification gives them: the user's
 * own first, then the system's, so a theme installed in the home directory wins
 * over the one in `/usr/share`. */
static size_t data_roots(char roots[][PATH_MAX], size_t max) {
	size_t count = 0;
	const char *home = getenv("XDG_DATA_HOME");
	if (home != NULL && *home != '\0') {
		snprintf(roots[count++], PATH_MAX, "%s", home);
	} else {
		const char *user = getenv("HOME");
		if (user != NULL && *user != '\0' && count < max) {
			snprintf(roots[count++], PATH_MAX, "%s/.local/share", user);
		}
	}
	const char *dirs = getenv("XDG_DATA_DIRS");
	if (dirs == NULL || *dirs == '\0') {
		dirs = "/usr/local/share:/usr/share";
	}
	const char *at = dirs;
	while (*at != '\0' && count < max) {
		const char *colon = strchr(at, ':');
		size_t len = colon != NULL ? (size_t)(colon - at) : strlen(at);
		if (len > 0) {
			snprintf(roots[count++], PATH_MAX, "%.*s", (int)len, at);
		}
		if (colon == NULL) {
			break;
		}
		at = colon + 1;
	}
	return count;
}

static bool theme_append(struct icon_theme *theme, const char *icons_root,
		const char *theme_name, const char *directory, const struct ini *ini,
		int chain) {
	const char *type = ini_value(ini, directory, "Type");
	int size = ini_int(ini, directory, "Size", 0);
	if (size <= 0 || size > ICON_MAX_SIZE * 4) {
		return true;
	}
	struct icon_theme_dir dir = {
		.size = size,
		.scalable = type != NULL && strcmp(type, "Scalable") == 0,
		.chain = chain,
		.order = (int)theme->count,
	};
	int threshold = ini_int(ini, directory, "Threshold", 2);
	if (dir.scalable) {
		dir.min = ini_int(ini, directory, "MinSize", size);
		dir.max = ini_int(ini, directory, "MaxSize", size);
	} else if (type != NULL && strcmp(type, "Threshold") == 0) {
		dir.min = size - threshold;
		dir.max = size + threshold;
	} else {
		dir.min = size;
		dir.max = size;
	}
	// `<data root>/icons/<theme>/<directory>`, and `directory` is the relative
	// one the theme wrote (`48x48/apps`, `scalable/apps`)
	int written = snprintf(dir.path, sizeof(dir.path), "%s/%s/%s", icons_root,
		theme_name, directory);
	if (written <= 0 || (size_t)written >= sizeof(dir.path)) {
		return true;
	}
	struct icon_theme_dir *more = realloc(theme->dirs,
		(theme->count + 1) * sizeof(*more));
	if (more == NULL) {
		return false;
	}
	theme->dirs = more;
	theme->dirs[theme->count++] = dir;
	return true;
}

/* One theme in the chain: its own directories, then what it inherits. `loaded`
 * is what the chain has already named, so a theme that inherits itself (or a pair
 * that inherit each other) ends rather than recursing. */
static bool theme_load(struct icon_theme *theme, const char *name, int chain,
		char loaded[][ICON_THEME_MAX], size_t *loaded_count, char roots[][PATH_MAX],
		size_t root_count, char *err, size_t errlen) {
	for (size_t i = 0; i < *loaded_count; i++) {
		if (strcmp(loaded[i], name) == 0) {
			return true;
		}
	}
	if (*loaded_count == ICON_CHAIN_MAX) {
		return true;
	}
	snprintf(loaded[(*loaded_count)++], ICON_THEME_MAX, "%s", name);

	char path[PATH_MAX] = "";
	for (size_t i = 0; i < root_count; i++) {
		snprintf(path, sizeof(path), "%s/icons/%s/index.theme", roots[i],
			name);
		FILE *probe = fopen(path, "r");
		if (probe != NULL) {
			fclose(probe);
			break;
		}
		path[0] = '\0';
	}
	if (path[0] == '\0') {
		if (chain == 0) {
			snprintf(err, errlen, "no theme `%s` in the data directories",
				name);
			return false;
		}
		return true;
	}

	struct ini ini = {0};
	if (!ini_read(path, &ini)) {
		if (chain == 0) {
			snprintf(err, errlen, "%s: cannot be read", path);
			return false;
		}
		return true;
	}
	// `.../icons/<name>/index.theme` → `.../icons/<name>`, then `.../icons`:
	// the first is the theme's own name on disk, the second is where every
	// theme's directories live
	char icons_root[PATH_MAX];
	snprintf(icons_root, sizeof(icons_root), "%s", path);
	for (int cut = 0; cut < 2; cut++) {
		char *slash = strrchr(icons_root, '/');
		if (slash == NULL) {
			ini_fini(&ini);
			return true;
		}
		*slash = '\0';
	}

	bool ok = true;
	// Both lists are the same thing to a lookup: a scaled directory is one whose
	// picture is rasterized at another size, which is what the SVG path does
	const char *lists[] = { ini_value(&ini, "Icon Theme", "Directories"),
		ini_value(&ini, "Icon Theme", "ScaledDirectories") };
	for (size_t l = 0; l < 2 && ok; l++) {
		if (lists[l] == NULL) {
			continue;
		}
		// The list can be longer than any stack buffer (hicolor's is over ten
		// thousand characters), so the walk is over a copy on the heap.
		char *copy = strdup(lists[l]);
		if (copy == NULL) {
			ok = false;
			break;
		}
		char *save = NULL;
		for (char *token = strtok_r(copy, " ,", &save); token != NULL;
				token = strtok_r(NULL, " ,", &save)) {
			if (!theme_append(theme, icons_root, name, token, &ini, chain)) {
				ok = false;
				break;
			}
		}
		free(copy);
	}

	// `Inherits` is a comma and space separated list; a theme that names none
	// inherits `hicolor` and stops there
	char inherit[1024] = "";
	if (ok) {
		const char *names = ini_value(&ini, "Icon Theme", "Inherits");
		snprintf(inherit, sizeof(inherit), "%s", names != NULL ? names : "");
	}
	ini_fini(&ini);
	if (!ok) {
		return false;
	}
	char *save = NULL;
	bool any = false;
	for (char *token = strtok_r(inherit, " ,", &save); token != NULL;
			token = strtok_r(NULL, " ,", &save)) {
		any = true;
		if (!theme_load(theme, token, chain + 1, loaded, loaded_count, roots,
				root_count, err, errlen)) {
			return false;
		}
	}
	if (!any && strcmp(name, "hicolor") != 0) {
		return theme_load(theme, "hicolor", chain + 1, loaded, loaded_count,
			roots, root_count, err, errlen);
	}
	return true;
}

bool icon_theme_load(struct icon_theme *theme, const char *name, char *err,
		size_t errlen) {
	memset(theme, 0, sizeof(*theme));
	snprintf(theme->name, sizeof(theme->name), "%s",
		name != NULL && *name != '\0' ? name : "hicolor");
	char roots[8][PATH_MAX];
	size_t root_count = data_roots(roots, 8);
	char loaded[ICON_CHAIN_MAX][ICON_THEME_MAX];
	size_t loaded_count = 0;
	// The name the chain starts from is the one the caller asked for, and the
	// root is `.../icons` — the same shape `theme_load()` derives from a file
	if (!theme_load(theme, theme->name, 0, loaded, &loaded_count, roots,
			root_count, err, errlen)) {
		icon_theme_fini(theme);
		return false;
	}
	if (theme->count == 0) {
		snprintf(err, errlen, "theme `%s` has no directories", theme->name);
		icon_theme_fini(theme);
		return false;
	}
	return true;
}

void icon_theme_fini(struct icon_theme *theme) {
	free(theme->dirs);
	theme->dirs = NULL;
	theme->count = 0;
}

/*
 * The specification's choice of size, as a number that sorts: a directory that
 * holds the wanted size first, then the nearest one above it, then the nearest
 * below, and a scalable directory last — an SVG is always drawn at the wanted
 * size, so it is only wrong when a fixed picture was there to be found.
 */
struct icon_candidate {
	const struct icon_theme_dir *dir;
	int rank;
	int distance;
};

static int candidate_rank(const struct icon_theme_dir *dir, int size) {
	if (dir->scalable) {
		return 3;
	}
	if (size >= dir->min && size <= dir->max) {
		return 0;
	}
	return dir->size > size ? 1 : 2;
}

static int candidate_compare(const void *a, const void *b) {
	const struct icon_candidate *left = a;
	const struct icon_candidate *right = b;
	if (left->rank != right->rank) {
		return left->rank - right->rank;
	}
	if (left->distance != right->distance) {
		return left->distance - right->distance;
	}
	if (left->dir->chain != right->dir->chain) {
		return left->dir->chain - right->dir->chain;
	}
	return left->dir->order - right->dir->order;
}

static void premultiply(uint32_t *out, const uint8_t *rgba, int width,
		int height) {
	for (int i = 0; i < width * height; i++) {
		const uint8_t *in = rgba + (size_t)i * 4;
		unsigned alpha = in[3];
		// ARGB8888, as a little-endian word: A in the top byte, and the colour
		// channels already multiplied by it, which is what every wlroots buffer
		// here expects
		out[i] = (uint32_t)alpha << 24
			| (uint32_t)((in[0] * alpha + 127) / 255) << 16
			| (uint32_t)((in[1] * alpha + 127) / 255) << 8
			| (uint32_t)((in[2] * alpha + 127) / 255);
	}
}

#ifdef HAVE_LIBPNG
/* The PNG, at the size it was installed at: the scene buffer scales it to where
 * it goes with the GPU's filtering, which is better than resampling here and is
 * why `icon_lookup()` does not promise the wanted size for a PNG. */
static bool decode_png(const char *path, struct icon_image *out, char *err,
		size_t errlen) {
	png_image image = {0};
	image.version = PNG_IMAGE_VERSION;
	if (!png_image_begin_read_from_file(&image, path)) {
		snprintf(err, errlen, "%s: %s", path, image.message);
		return false;
	}
	if (image.width == 0 || image.height == 0 || image.width > ICON_MAX_SIZE
			|| image.height > ICON_MAX_SIZE) {
		snprintf(err, errlen, "%s: %ux%u is not an icon size", path,
			image.width, image.height);
		png_image_free(&image);
		return false;
	}
	image.format = PNG_FORMAT_RGBA;
	uint8_t *rgba = malloc(PNG_IMAGE_SIZE(image));
	uint32_t *pixels = malloc((size_t)image.width * image.height * 4);
	bool ok = rgba != NULL && pixels != NULL
		&& png_image_finish_read(&image, NULL, rgba, 0, NULL);
	if (!ok) {
		snprintf(err, errlen, "%s: %s", path,
			image.message[0] != '\0' ? image.message : "out of memory");
		free(rgba);
		free(pixels);
		png_image_free(&image);
		return false;
	}
	premultiply(pixels, rgba, (int)image.width, (int)image.height);
	free(rgba);
	out->pixels = pixels;
	out->width = (int)image.width;
	out->height = (int)image.height;
	png_image_free(&image);
	return true;
}
#else
static bool decode_png(const char *path, struct icon_image *out, char *err,
		size_t errlen) {
	(void)out;
	snprintf(err, errlen, "%s: this build has no PNG decoder", path);
	return false;
}
#endif

#ifdef HAVE_NANOSVG
/* nanosvg, to exactly the wanted box: the picture keeps its aspect and is
 * centred in the square the bar asked for, and the rasterizer's RGBA is
 * premultiplied on the way out. */
static bool decode_svg(const char *path, int size, struct icon_image *out,
		char *err, size_t errlen) {
	NSVGimage *image = nsvgParseFromFile(path, "px", 96.0f);
	if (image == NULL) {
		snprintf(err, errlen, "%s: cannot be parsed as an SVG", path);
		return false;
	}
	if (image->width <= 0.0f || image->height <= 0.0f) {
		snprintf(err, errlen, "%s: the SVG has no size", path);
		nsvgDelete(image);
		return false;
	}
	float extent = image->width > image->height ? image->width : image->height;
	float scale = (float)size / extent;
	int width = size;
	int height = size;
	uint8_t *rgba = malloc((size_t)width * height * 4);
	uint32_t *pixels = malloc((size_t)width * height * 4);
	NSVGrasterizer *rasterizer = nsvgCreateRasterizer();
	if (rgba == NULL || pixels == NULL || rasterizer == NULL) {
		snprintf(err, errlen, "%s: out of memory", path);
		free(rgba);
		free(pixels);
		nsvgDeleteRasterizer(rasterizer);
		nsvgDelete(image);
		return false;
	}
	// The aspect is kept by scaling to the longer side, and the shorter one is
	// centred rather than stretched
	float tx = (float)(size - image->width * scale) / 2.0f;
	float ty = (float)(size - image->height * scale) / 2.0f;
	memset(rgba, 0, (size_t)width * height * 4);
	nsvgRasterize(rasterizer, image, tx, ty, scale, rgba, width, height,
		width * 4);
	premultiply(pixels, rgba, width, height);
	free(rgba);
	nsvgDeleteRasterizer(rasterizer);
	nsvgDelete(image);
	out->pixels = pixels;
	out->width = width;
	out->height = height;
	return true;
}
#else
static bool decode_svg(const char *path, int size, struct icon_image *out,
		char *err, size_t errlen) {
	(void)size;
	(void)out;
	snprintf(err, errlen, "%s: this build cannot read an SVG (-Dsvg=disabled)",
		path);
	return false;
}
#endif

static bool file_exists(const char *path) {
	FILE *file = fopen(path, "r");
	if (file == NULL) {
		return false;
	}
	fclose(file);
	return true;
}

bool icon_rasterize_file(const char *path, int size, struct icon_image *out,
		char *err, size_t errlen) {
	memset(out, 0, sizeof(*out));
	if (size <= 0) {
		snprintf(err, errlen, "%s: a size of %d is not one", path, size);
		return false;
	}
	if (size > ICON_MAX_SIZE) {
		size = ICON_MAX_SIZE;
	}
	const char *extension = strrchr(path, '.');
	if (extension != NULL && strcasecmp(extension, ".png") == 0) {
		return decode_png(path, out, err, errlen);
	}
	if (extension != NULL && strcasecmp(extension, ".svg") == 0) {
		return decode_svg(path, size, out, err, errlen);
	}
	snprintf(err, errlen, "%s: neither a PNG nor an SVG", path);
	return false;
}

bool icon_lookup(const struct icon_theme *theme, const char *name, int size,
		struct icon_image *out, char *err, size_t errlen) {
	memset(out, 0, sizeof(*out));
	if (name == NULL || *name == '\0') {
		snprintf(err, errlen, "an icon with no name");
		return false;
	}
	// A name with a slash is a path the desktop entry wrote, not a name in the
	// theme: `Icon=/usr/share/pixmaps/foo.png` is legal
	if (strchr(name, '/') != NULL) {
		return icon_rasterize_file(name, size, out, err, errlen);
	}
	if (size <= 0) {
		snprintf(err, errlen, "a size of %d is not one", size);
		return false;
	}
	if (size > ICON_MAX_SIZE) {
		size = ICON_MAX_SIZE;
	}
	if (theme->count == 0) {
		snprintf(err, errlen, "no theme is loaded");
		return false;
	}

	struct icon_candidate *candidates = malloc(theme->count
		* sizeof(*candidates));
	if (candidates == NULL) {
		snprintf(err, errlen, "out of memory");
		return false;
	}
	for (size_t i = 0; i < theme->count; i++) {
		const struct icon_theme_dir *dir = &theme->dirs[i];
		candidates[i].dir = dir;
		candidates[i].rank = candidate_rank(dir, size);
		candidates[i].distance = dir->size > size ? dir->size - size
			: size - dir->size;
	}
	qsort(candidates, theme->count, sizeof(*candidates), candidate_compare);

	/* Every directory is tried in order of how well it fits, and the PNG before
	 * the SVG inside one: a fixed picture at the asked-for size is exact, and a
	 * broken file falls through to the next candidate rather than ending the
	 * search */
	char last_error[ICON_MESSAGE_MAX] = "";
	for (size_t i = 0; i < theme->count; i++) {
		const char *extensions[] = { "png", "svg" };
		for (size_t e = 0; e < 2; e++) {
			char path[PATH_MAX];
			int written = snprintf(path, sizeof(path), "%s/%s.%s",
				candidates[i].dir->path, name, extensions[e]);
			if (written <= 0 || (size_t)written >= sizeof(path)) {
				continue;
			}
			if (!file_exists(path)) {
				continue;
			}
			if (icon_rasterize_file(path, size, out, last_error,
					sizeof(last_error))) {
				free(candidates);
				return true;
			}
		}
	}
	free(candidates);
	if (last_error[0] != '\0') {
		snprintf(err, errlen, "%s", last_error);
	} else {
		snprintf(err, errlen, "no icon `%s` in `%s`", name, theme->name);
	}
	return false;
}

void icon_image_fini(struct icon_image *image) {
	free(image->pixels);
	image->pixels = NULL;
	image->width = 0;
	image->height = 0;
}
