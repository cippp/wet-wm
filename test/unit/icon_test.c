/*
 * Icons without a compositor: a theme written into a temporary data directory,
 * and the two things that are easy to get wrong.
 *
 * The first is the choice of directory. The specification puts a directory that
 * holds the wanted size first, then the nearest *larger* one, then the nearest
 * smaller — so a 20 px request lands in `48x48` and not in `16x16`, and the
 * picture that comes back is the 48 one's colour. Getting this backwards is how a
 * bar ends up with the wrong icon at the wrong size, and nothing but a test with
 * two same-named pictures tells them apart.
 *
 * The second is what the rasterizer leaves in memory: the alpha channel, the
 * transparent hole of an even-odd path, and the premultiplication a `wlr_buffer`
 * wants. A picture blended wrongly still looks like an icon, so the assertions are
 * on pixels: the hole is `alpha == 0`, the 50% red is `alpha ~= 128` with its red
 * already multiplied down, and the opaque green is exactly itself.
 */

#include "icon.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;

#define CHECK(what, condition) do { \
	if (!(condition)) { \
		fprintf(stderr, "icon: %s\n", what); \
		failures++; \
	} \
} while (0)

/* A red square at a quarter strength, an even-odd path whose hole must stay
 * empty, and a colour that tells this file apart from the other one. */
static const char *svg(const char *color) {
	static char text[1024];
	snprintf(text, sizeof(text),
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"48\" "
		"height=\"48\" viewBox=\"0 0 48 48\">"
		"<path fill=\"%s\" fill-rule=\"evenodd\" "
		"d=\"M24 0 H48 V48 H24 Z M32 16 H40 V24 H32 Z\"/>"
		"<rect x=\"0\" y=\"0\" width=\"8\" height=\"8\" fill=\"#ff0000\" "
		"opacity=\"0.5\"/>"
		"</svg>", color);
	return text;
}

static bool write_text(const char *path, const char *text) {
	FILE *file = fopen(path, "w");
	if (file == NULL) {
		return false;
	}
	bool ok = fputs(text, file) >= 0;
	fclose(file);
	return ok;
}

static bool make_dir(const char *path) {
	char command[4096];
	snprintf(command, sizeof(command), "mkdir -p '%s'", path);
	return system(command) == 0;
}

static void test_theme(char *root, const char *data_home) {
	char path[4096];

	// A theme that is not installed is a false and a reason, not a crash
	struct icon_theme missing = {0};
	char err[ICON_MESSAGE_MAX] = "";
	CHECK("a theme that is not installed is refused",
		!icon_theme_load(&missing, "no-such-theme", err, sizeof(err)));
	CHECK("and says which name it looked for",
		strstr(err, "no-such-theme") != NULL);

	snprintf(path, sizeof(path), "%s/icons/testtheme", data_home);
	CHECK("the theme directory", make_dir(path));
	snprintf(path, sizeof(path), "%s/icons/testtheme/48x48/apps", data_home);
	CHECK("48x48", make_dir(path));
	snprintf(path, sizeof(path), "%s/icons/testtheme/16x16/apps", data_home);
	CHECK("16x16", make_dir(path));

	snprintf(path, sizeof(path), "%s/icons/testtheme/index.theme", data_home);
	CHECK("index.theme", write_text(path,
		"[Icon Theme]\n"
		"Directories=16x16/apps,48x48/apps\n"
		"\n"
		"[16x16/apps]\n"
		"Size=16\n"
		"Type=Fixed\n"
		"\n"
		"[48x48/apps]\n"
		"Size=48\n"
		"Type=Fixed\n"));

	snprintf(path, sizeof(path), "%s/icons/testtheme/48x48/apps/box.svg",
		data_home);
	CHECK("the 48 picture", write_text(path, svg("#00ff00")));
	snprintf(path, sizeof(path), "%s/icons/testtheme/16x16/apps/box.svg",
		data_home);
	CHECK("the 16 picture", write_text(path, svg("#0000ff")));

	struct icon_theme theme = {0};
	err[0] = '\0';
	CHECK("the theme loads", icon_theme_load(&theme, "testtheme", err,
		sizeof(err)));
	CHECK("both directories are in it", theme.count == 2);

#ifdef HAVE_NANOSVG
	/* 48: an exact directory, and the pixels the file asks for */
	struct icon_image big = {0};
	CHECK("a 48 icon is found", icon_lookup(&theme, "box", 48, &big, err,
		sizeof(err)));
	CHECK("at 48x48", big.width == 48 && big.height == 48);
	if (big.width == 48 && big.height == 48) {
		// The right half is the opaque green of the path
		CHECK("the picture is the 48 one's colour",
			big.pixels[40 * 48 + 40] == 0xff00ff00u);
		// The hole of the even-odd path, at (36, 20)
		CHECK("the hole of the path is empty",
			(big.pixels[20 * 48 + 36] >> 24) == 0);
		// The 50% red at (4, 4): alpha 128 and the red already multiplied by it
		uint32_t half = big.pixels[4 * 48 + 4];
		unsigned alpha = half >> 24;
		unsigned red = (half >> 16) & 0xff;
		unsigned green = (half >> 8) & 0xff;
		CHECK("a half-strength pixel keeps its alpha",
			alpha > 100 && alpha < 156);
		CHECK("and is premultiplied", red > 100 && red < 156);
		CHECK("over nothing, not over a colour", green == 0);
	}
	icon_image_fini(&big);

	/* 20: no directory holds it, so the nearest larger one wins over the nearer
	 * smaller one — the 48 picture, rasterized at 20 */
	struct icon_image middle = {0};
	CHECK("a 20 icon is found", icon_lookup(&theme, "box", 20, &middle, err,
		sizeof(err)));
	CHECK("rasterized at 20", middle.width == 20 && middle.height == 20);
	if (middle.width == 20) {
		CHECK("and it is the larger directory's picture",
			middle.pixels[17 * 20 + 17] == 0xff00ff00u);
	}
	icon_image_fini(&middle);

	/* 16: the exact directory, with its own colour */
	struct icon_image small = {0};
	CHECK("a 16 icon is found", icon_lookup(&theme, "box", 16, &small, err,
		sizeof(err)));
	CHECK("at 16x16", small.width == 16 && small.height == 16);
	if (small.width == 16 && small.height == 16) {
		CHECK("and it is the 16 one's picture",
			small.pixels[12 * 16 + 12] == 0xff0000ffu);
	}
	icon_image_fini(&small);
#else
	/* Built without the SVG renderer: the files are there, but nothing can
	 * read them, and the reason has to say which option was turned off */
	struct icon_image svg = {0};
	err[0] = '\0';
	CHECK("an SVG needs the renderer",
		!icon_lookup(&theme, "box", 48, &svg, err, sizeof(err)));
	CHECK("and the reason names the option",
		strstr(err, "-Dsvg") != NULL);
#endif

	// A path is not a name: an entry that says `Icon=/usr/share/…/x.png` is
	// decoded as the file it is, with no theme in the way
	struct icon_image by_path = {0};
	char path_to[PATH_MAX];
	snprintf(path_to, sizeof(path_to), "%s/icons/testtheme/16x16/apps/box.svg",
		data_home);
	CHECK("a path is decoded", icon_lookup(&theme, path_to, 16, &by_path, err,
		sizeof(err)));
	CHECK("at the size asked for", by_path.width == 16 && by_path.height == 16);
	icon_image_fini(&by_path);

	// A name the theme does not have
	struct icon_image none = {0};
	err[0] = '\0';
	CHECK("a missing icon is a false",
		!icon_lookup(&theme, "nothing", 24, &none, err, sizeof(err)));
	CHECK("with every candidate tried and a reason",
		strstr(err, "nothing") != NULL);
	icon_theme_fini(&theme);

	// A Directories line longer than any small fixed buffer (hicolor's is over
	// 2000 characters): the scalable directory at its end must still be loaded
	// and its picture found. A parser that cuts the line loses the whole tail,
	// and with it every scalable icon in the theme.
	snprintf(path, sizeof(path), "%s/icons/longtheme/scalable/apps", data_home);
	CHECK("the long theme's directory", make_dir(path));
	snprintf(path, sizeof(path), "%s/icons/longtheme/scalable/apps/wide.svg",
		data_home);
	CHECK("the wide picture", write_text(path, svg("#ff00ff")));
	char index[8192] = "[Icon Theme]\nDirectories=";
	for (int i = 0; i < 400; i++) {
		char pad[64];
		snprintf(pad, sizeof(pad), "missing%03d/apps,", i);
		strcat(index, pad);
	}
	strcat(index, "scalable/apps\n\n[scalable/apps]\nSize=48\nType=Scalable\n");
	snprintf(path, sizeof(path), "%s/icons/longtheme/index.theme", data_home);
	CHECK("the long index.theme", write_text(path, index));
	struct icon_theme long_theme = {0};
	err[0] = '\0';
	CHECK("the long theme loads", icon_theme_load(&long_theme, "longtheme",
		err, sizeof(err)));
	CHECK("only the real directory is in it", long_theme.count == 1);
	struct icon_image wide = {0};
	CHECK("the scalable picture after the long line is found",
		icon_lookup(&long_theme, "wide", 48, &wide, err, sizeof(err)));
	CHECK("at the asked size", wide.width == 48 && wide.height == 48);
	icon_image_fini(&wide);
	icon_theme_fini(&long_theme);
	(void)root;
}

int main(void) {
	// The data directories, pointed at a directory of our own: this is also the
	// only way to test a theme, since a real one is not something a test may
	// depend on
	char root[] = "/tmp/wet-icon-XXXXXX";
	if (mkdtemp(root) == NULL) {
		fprintf(stderr, "icon: cannot make a temporary directory\n");
		return 1;
	}
	char data_home[4096];
	snprintf(data_home, sizeof(data_home), "%s/data", root);
	char empty[4096];
	snprintf(empty, sizeof(empty), "%s/empty", root);
	if (!make_dir(data_home) || !make_dir(empty)) {
		fprintf(stderr, "icon: cannot make the data directory\n");
		return 1;
	}
	setenv("XDG_DATA_HOME", data_home, 1);
	// Nothing on the system: `hicolor` is inherited, and it must not add a
	// picture this test did not write
	setenv("XDG_DATA_DIRS", empty, 1);

	test_theme(root, data_home);

	char command[4096];
	snprintf(command, sizeof(command), "rm -rf '%s'", root);
	(void)system(command);

	if (failures != 0) {
		fprintf(stderr, "icon: %d failure(s)\n", failures);
		return 1;
	}
	printf("icon: the theme's directories, the size chosen by the spec, and the "
		"pixels the decoders leave\n");
	return 0;
}
