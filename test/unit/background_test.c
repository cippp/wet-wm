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
 * A JPEG is the other decoder, and the other contract: no alpha, so nothing is
 * composited and the pixels are the file's. It is decoded from bytes too, and its
 * format is the path's extension, which is what `background_image()` dispatches on.
 *
 * With `-Dwallpaper=disabled` the same test runs and asserts the other contract:
 * the build says it cannot read a picture, and leaves the backdrop as it was.
 */

/* `mkstemps()`, to give the temporary picture an extension */
#define _DEFAULT_SOURCE

#include "background.h"

#include <wlr/util/box.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

/* 64x16, the left half red and the right half blue, as a baseline JPEG at quality
 * 95 with no chroma subsampling — written by an encoder this repo does not use, so
 * the decoder is not checked against itself. JPEG is lossy, so the colours are
 * asserted with a tolerance. */
static const unsigned char JPEG[] = {
	0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01,
	0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43,
	0x00, 0x02, 0x01, 0x01, 0x01, 0x01, 0x01, 0x02, 0x01, 0x01, 0x01, 0x02,
	0x02, 0x02, 0x02, 0x02, 0x04, 0x03, 0x02, 0x02, 0x02, 0x02, 0x05, 0x04,
	0x04, 0x03, 0x04, 0x06, 0x05, 0x06, 0x06, 0x06, 0x05, 0x06, 0x06, 0x06,
	0x07, 0x09, 0x08, 0x06, 0x07, 0x09, 0x07, 0x06, 0x06, 0x08, 0x0b, 0x08,
	0x09, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x06, 0x08, 0x0b, 0x0c, 0x0b, 0x0a,
	0x0c, 0x09, 0x0a, 0x0a, 0x0a, 0xff, 0xdb, 0x00, 0x43, 0x01, 0x02, 0x02,
	0x02, 0x02, 0x02, 0x02, 0x05, 0x03, 0x03, 0x05, 0x0a, 0x07, 0x06, 0x07,
	0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
	0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
	0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
	0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
	0x0a, 0x0a, 0xff, 0xc0, 0x00, 0x11, 0x08, 0x00, 0x10, 0x00, 0x40, 0x03,
	0x01, 0x11, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01, 0xff, 0xc4, 0x00,
	0x1f, 0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
	0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x10, 0x00,
	0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05, 0x05, 0x04, 0x04, 0x00,
	0x00, 0x01, 0x7d, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21,
	0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81,
	0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24,
	0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25,
	0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a,
	0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56,
	0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a,
	0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86,
	0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
	0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3,
	0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6,
	0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9,
	0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1,
	0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xff, 0xc4, 0x00,
	0x1f, 0x01, 0x00, 0x03, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
	0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
	0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x11, 0x00,
	0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00,
	0x01, 0x02, 0x77, 0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31,
	0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08,
	0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15,
	0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18,
	0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39,
	0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55,
	0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
	0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84,
	0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
	0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa,
	0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4,
	0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7,
	0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea,
	0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xff, 0xda, 0x00,
	0x0c, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00, 0xf8,
	0xbe, 0xbf, 0x94, 0xcf, 0xf7, 0xf0, 0x28, 0x00, 0xa0, 0x02, 0x80, 0x3e,
	0x43, 0xaf, 0xfa, 0xa8, 0x3f, 0xe6, 0xbc, 0x28, 0x00, 0xa0, 0x02, 0x80,
	0x3e, 0xbc, 0xaf, 0xf9, 0x57, 0x3f, 0xe9, 0x40, 0x28, 0x00, 0xa0, 0x02,
	0x80, 0x3e, 0x43, 0xaf, 0xfa, 0xa8, 0x3f, 0xe6, 0xbc, 0x28, 0x00, 0xa0,
	0x02, 0x80, 0x3f, 0xff, 0xd9,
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

/* The JPEG decoder: the file's own pixels, the size it says, and no alpha to
 * composite over the backdrop. */
static void test_decode_jpeg(void) {
	struct background background = {0};
	background_solid(&background, BACKDROP);

	char err[256] = "";
	bool ok = background_jpeg(JPEG, sizeof(JPEG), &background, err,
			sizeof(err));

#ifdef HAVE_LIBJPEG
	if (!ok) {
		fprintf(stderr, "background: the JPEG did not decode: %s\n", err);
		failures++;
		background_fini(&background);
		return;
	}
	CHECK("the JPEG's size", background.width == 64
			&& background.height == 16);
	CHECK("the JPEG has pixels", background.pixels != NULL);
	if (background.pixels != NULL) {
		/* A sample well inside each half: the boundary is where a lossy
		 * encoder and its chroma handling show, and a picture drawn
		 * cover-style needs the fields, not the seam */
		uint32_t red = background.pixels[8 * 64 + 8];
		uint32_t blue = background.pixels[8 * 64 + 55];
		int red_r = (red >> 16) & 0xff, red_b = red & 0xff;
		int blue_r = (blue >> 16) & 0xff, blue_b = blue & 0xff;
		CHECK("the left half is red", red_r > 220 && red_b < 32);
		CHECK("the right half is blue", blue_b > 220 && blue_r < 32);
		/* Opaque, and not tinted by the backdrop the struct held: a JPEG
		 * has no alpha, so a decode that blended would be blue */
		CHECK("a JPEG is opaque", background.pixels[0] != BACKDROP);
	}
	background_fini(&background);
#else
	CHECK("a build without the JPEG decoder says so", !ok);
	CHECK("the message names the format",
			strstr(err, "no JPEG support") != NULL);
	CHECK("and the backdrop is left as it was",
			background.pixels == NULL && background.a == BACKDROP);
	background_fini(&background);
#endif
}

/* How a picture meets the box, with no renderer in the way. `cover` crops the
 * source from the middle, `contain` shrinks the dest and centres it, `stretch`
 * takes the box and the whole picture. */
static bool near(double a, double b) {
	double d = a - b;
	return d < 0.001 && d > -0.001;
}

static void test_fit(void) {
	/* 400x100 in 800x600: twice as wide and six times as tall as it needs */
	struct background wide = {0};
	wide.width = 400;
	wide.height = 100;
	wide.pixels = (uint32_t *)"pixels";
	struct wlr_box box = { .x = 40, .y = 20, .width = 800, .height = 600 };
	struct wlr_box dest = {0};
	struct wlr_fbox source = {0};

	wide.fit = BACKGROUND_COVER;
	background_fit_rects(&wide, &box, &dest, &source);
	CHECK("cover is the whole box",
			dest.x == 0 && dest.y == 0 && dest.width == 800 && dest.height == 600);
	CHECK("cover crops the sides to keep the aspect",
			near(source.width, 800.0 / 6.0) && near(source.height, 100.0)
			&& near(source.x, (400.0 - 800.0 / 6.0) / 2.0) && near(source.y, 0.0));

	wide.fit = BACKGROUND_CONTAIN;
	background_fit_rects(&wide, &box, &dest, &source);
	CHECK("contain is the picture at its own aspect",
			dest.width == 800 && dest.height == 200);
	CHECK("contain is centred in the box",
			dest.x == 0 && dest.y == 200);
	CHECK("contain takes the whole picture",
			near(source.width, 400.0) && near(source.height, 100.0)
			&& near(source.x, 0.0) && near(source.y, 0.0));

	wide.fit = BACKGROUND_STRETCH;
	background_fit_rects(&wide, &box, &dest, &source);
	CHECK("stretch is the whole box and the whole picture",
			dest.width == 800 && dest.height == 600 && dest.x == 0 && dest.y == 0
			&& near(source.width, 400.0) && near(source.height, 100.0));

	/* ...and a picture taller than it is wide: contain leaves bands at the sides */
	struct background tall = {0};
	tall.width = 100;
	tall.height = 400;
	tall.pixels = (uint32_t *)"pixels";
	tall.fit = BACKGROUND_CONTAIN;
	background_fit_rects(&tall, &box, &dest, &source);
	CHECK("a tall picture fits in the height",
			dest.height == 600 && dest.width == 150);
	CHECK("and is centred across",
			dest.x == 325 && dest.y == 0);

	/* No pixels is not a picture: the box and nothing else, so a failed decode
	 * cannot divide by zero */
	struct background empty = {0};
	empty.fit = BACKGROUND_CONTAIN;
	background_fit_rects(&empty, &box, &dest, &source);
	CHECK("an empty background is the box",
			dest.width == 800 && dest.height == 600);
	CHECK("and has no source to sample", near(source.width, 0.0)
			&& near(source.height, 0.0));

	/* A box with no size is a connector that has come back and has no mode yet.
	 * Every scale is 0, and a cover is the box divided by them: 0/0. The source
	 * box reaches the scene as a NaN, and wlroots asserts on it (`box->width >=
	 * 0` is false for a NaN) — the compositor aborts on a cable. Nothing is
	 * drawn for a box of no size, and the frame that sets the mode draws it */
	struct background picture = {0};
	picture.width = 400;
	picture.height = 100;
	picture.pixels = (uint32_t *)"pixels";
	picture.fit = BACKGROUND_COVER;
	struct wlr_box nothing = {0};
	background_fit_rects(&picture, &nothing, &dest, &source);
	CHECK("a box with no size has nothing to draw",
			dest.width == 0 && dest.height == 0);
	CHECK("and samples nothing, not a NaN",
			source.width == 0 && source.height == 0 && source.x == 0
			&& source.y == 0);
}

/* The path's extension picks the decoder, and a format this build cannot read is
 * refused before the file is opened. */
static void test_format_dispatch(void) {
	char path[] = "/tmp/new-wm-background-XXXXXX.jpg";
	int fd = mkstemps(path, 4);
	CHECK("a temp file for the picture", fd >= 0);
	if (fd < 0) {
		return;
	}
	CHECK("the JPEG is written",
			write(fd, JPEG, sizeof(JPEG)) == (ssize_t)sizeof(JPEG));
	close(fd);

	struct background background = {0};
	background_solid(&background, BACKDROP);
	char err[256] = "";
	bool ok = background_image(&background, path, err, sizeof(err));
#ifdef HAVE_LIBJPEG
	CHECK("a .jpg path is decoded as a JPEG", ok);
	CHECK("and it is the picture", background.width == 64
			&& background.height == 16);
#elif defined(HAVE_LIBPNG)
	CHECK("without the JPEG decoder the path is refused", !ok);
	CHECK("and the message says which format",
			strstr(err, "no JPEG support") != NULL);
#else
	CHECK("without any decoder the path is refused", !ok);
	CHECK("and the message says so",
			strstr(err, "no picture support") != NULL);
#endif
	background_fini(&background);
	unlink(path);

	/* The same bytes under another extension are not that format: the
	 * extension decides, so a PNG decoder sees a JPEG and says no */
	char png_path[] = "/tmp/new-wm-background-XXXXXX.png";
	fd = mkstemps(png_path, 4);
	if (fd >= 0) {
		CHECK("the JPEG is written under a .png name",
				write(fd, JPEG, sizeof(JPEG)) == (ssize_t)sizeof(JPEG));
		close(fd);
		struct background other = {0};
		background_solid(&other, BACKDROP);
		err[0] = '\0';
		CHECK("a .png of JPEG bytes does not decode",
				!background_image(&other, png_path, err, sizeof(err)));
		CHECK("and it says why", err[0] != '\0');
		background_fini(&other);
		unlink(png_path);
	}

	struct background third = {0};
	background_solid(&third, BACKDROP);
	err[0] = '\0';
	CHECK("an extension nobody decodes is refused",
			!background_image(&third, "/tmp/picture.bmp", err, sizeof(err)));
#if defined(HAVE_LIBPNG) || defined(HAVE_LIBJPEG)
	CHECK("and the message names what it wanted",
			strstr(err, ".png") != NULL);
#else
	CHECK("and the message names the build",
			strstr(err, "no picture support") != NULL);
#endif
	CHECK("the refused path leaves the backdrop alone",
			third.pixels == NULL && third.a == BACKDROP);
	background_fini(&third);
}

int main(void) {
	test_decode();
	test_garbage();
	test_decode_jpeg();
	test_format_dispatch();
	test_fit();

	if (failures != 0) {
		fprintf(stderr, "background: %d check(s) failed\n", failures);
		return 1;
	}
#if defined(HAVE_LIBPNG) && defined(HAVE_LIBJPEG)
	printf("background: a PNG decodes to XRGB8888 with its alpha over the "
			"backdrop, a JPEG to its own opaque pixels, and the extension "
			"picks the decoder\n");
#elif defined(HAVE_LIBPNG)
	printf("background: a PNG decodes to XRGB8888, with its alpha over the "
			"backdrop\n");
#else
	printf("background: without the decoder the build says so instead of "
			"drawing nothing\n");
#endif
	return 0;
}
