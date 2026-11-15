/*
 * The backdrop's decoder, from bytes.
 *
 * `background_png()` takes a picture and gives XRGB8888 back, so the test builds a
 * four-pixel PNG — opaque red, opaque green, white at half alpha, and a
 * transparent pixel — hands it over, and looks at the pixels: no file, no output,
 * no renderer. The colour the struct holds is the backdrop the alpha is
 * composited over, which is the half of the decode a background needs (a
 * translucent picture must not be a hole in the screen).
 *
 * With `-Dwallpaper=disabled` the same test runs and asserts the other contract:
 * the build says it cannot read a picture, and leaves the backdrop as it was.
 */

#include "background.h"

#include <stdio.h>
#include <string.h>

/* 4x1 RGBA, as PNG: red, green, white at alpha 128, magenta at alpha 0. Built
 * once with zlib and written down here so the test needs no encoder. */
static const unsigned char PNG[] = {
	0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
	0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x01,
	0x08, 0x06, 0x00, 0x00, 0x00, 0xf9, 0x3c, 0x0f, 0xcd, 0x00, 0x00, 0x00,
	0x13, 0x49, 0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xf8, 0xcf, 0xc0, 0xf0,
	0x1f, 0x04, 0x81, 0xa0, 0x01, 0xc4, 0x00, 0x00, 0x4e, 0x45, 0x09, 0x78,
	0x5e, 0x17, 0x05, 0xca, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44,
	0xae, 0x42, 0x60, 0x82,
};

static int failures;

#define CHECK(what, condition) do { \
	if (!(condition)) { \
		fprintf(stderr, "background: %s\n", what); \
		failures++; \
	} \
} while (0)

/* The backdrop colour the alpha is composited over: blue. */
#define BACKDROP 0x0000ff

static void test_decode(void) {
	// Zeroed first: `background_solid()` frees what the struct holds
	struct background background = {0};
	background_solid(&background, BACKDROP);

	char err[256] = "";
	bool ok = background_png(PNG, sizeof(PNG), &background, err, sizeof(err));

#ifdef HAVE_LIBPNG
	if (!ok) {
		fprintf(stderr, "background: the picture did not decode: %s\n", err);
		failures++;
		background_fini(&background);
		return;
	}

	CHECK("the size is the picture's",
			background.width == 4 && background.height == 1);
	CHECK("the pixels are there", background.pixels != NULL);
	if (background.pixels == NULL) {
		background_fini(&background);
		return;
	}
	CHECK("opaque red", background.pixels[0] == 0xff0000);
	CHECK("opaque green", background.pixels[1] == 0x00ff00);
	/* White at 128 over blue: red and green are half of 255 (128), blue is
	 * (255*128 + 255*127 + 127) / 255 = 255 — the compositing, not the pixel */
	CHECK("half white over blue",
			background.pixels[2] == 0x8080ff);
	/* A transparent pixel is the backdrop, not black: a hole in the screen is
	 * exactly what this has to avoid */
	CHECK("a transparent pixel is the backdrop",
			background.pixels[3] == BACKDROP);

	/* What the decode replaces: a second picture frees the first, and the
	 * struct is the new one */
	struct background other = {0};
	background_checker(&other, 16, 0, 0);
	CHECK("a checker has no pixels", other.pixels == NULL);
	CHECK("the decode does not read like a pattern",
			other.width == 0 && other.height == 0);
	background_fini(&other);
	background_fini(&background);
	CHECK("freed", background.pixels == NULL);
#else
	CHECK("a build without the decoder says so", !ok);
	CHECK("the message names the build",
			strstr(err, "no PNG support") != NULL);
	CHECK("and the backdrop is left as it was",
			background.pixels == NULL && background.cell == 0
			&& background.a == BACKDROP);
	background_fini(&background);
#endif
}

/* Garbage in: a message, not a crash, and nothing replaced. */
static void test_garbage(void) {
	// Zeroed first: `background_solid()` frees what the struct holds
	struct background background = {0};
	background_solid(&background, BACKDROP);

	char err[256] = "";
	bool ok = background_png("not a png at all", 16, &background, err,
			sizeof(err));
	CHECK("garbage does not decode", !ok);
	CHECK("garbage gets a message", err[0] != '\0');
	CHECK("garbage leaves the backdrop alone",
			background.pixels == NULL && background.a == BACKDROP);

	err[0] = '\0';
	CHECK("no bytes is not a picture",
			!background_png(NULL, 0, &background, err, sizeof(err)));
#ifdef HAVE_LIBPNG
	CHECK("and it says why", strstr(err, "nothing to decode") != NULL);
#else
	CHECK("and the build says it cannot read one",
			strstr(err, "no PNG support") != NULL);
#endif
	background_fini(&background);
}

int main(void) {
	test_decode();
	test_garbage();

	if (failures != 0) {
		fprintf(stderr, "background: %d check(s) failed\n", failures);
		return 1;
	}
#ifdef HAVE_LIBPNG
	printf("background: a PNG decodes to XRGB8888, with its alpha over the "
			"backdrop\n");
#else
	printf("background: without the decoder the build says so instead of "
			"drawing nothing\n");
#endif
	return 0;
}
