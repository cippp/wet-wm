#include "background.h"

#include <drm_fourcc.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/box.h>
#include <wlr/util/log.h>

#ifdef HAVE_LIBPNG
#include <png.h>
#endif
#ifdef HAVE_LIBJPEG
#include <jpeglib.h>
#include <setjmp.h>
#endif

/* One channel of a 0xRRGGBB colour as a gradient wants it, in [0, 1]. */
static float color_channel(uint32_t color, int shift) {
	return (float)((color >> shift) & 0xff) / 255.0f;
}

/* The scene's buffers are the renderer's; a picture written by the CPU needs one
 * of its own. `owned` says whether the pixels go away with the buffer: a
 * generated pattern belongs to the one output it was drawn for, an image belongs
 * to the background and is shared by every output. */
struct background_buffer {
	struct wlr_buffer base;
	uint32_t *pixels;
	size_t stride;
	bool owned;
};

static void background_buffer_destroy(struct wlr_buffer *wlr_buffer) {
	struct background_buffer *buffer = wl_container_of(wlr_buffer, buffer, base);
	if (buffer->owned) {
		free(buffer->pixels);
	}
	free(buffer);
}

static bool background_buffer_begin_data_ptr_access(
		struct wlr_buffer *wlr_buffer, uint32_t flags, void **data,
		uint32_t *format, size_t *stride) {
	struct background_buffer *buffer = wl_container_of(wlr_buffer, buffer, base);
	*data = buffer->pixels;
	*format = DRM_FORMAT_XRGB8888;
	*stride = buffer->stride;
	return true;
}

static void background_buffer_end_data_ptr_access(struct wlr_buffer *wlr_buffer) {
}

static const struct wlr_buffer_impl background_buffer_impl = {
	.destroy = background_buffer_destroy,
	.begin_data_ptr_access = background_buffer_begin_data_ptr_access,
	.end_data_ptr_access = background_buffer_end_data_ptr_access,
};

void background_solid(struct background *background, uint32_t color) {
	background_fini(background);
	*background = (struct background){
		.kind = BACKGROUND_SOLID, .a = color, .b = color };
}

void background_checker(struct background *background, int cell, uint32_t a,
		uint32_t b) {
	background_fini(background);
	*background = (struct background){
		.kind = BACKGROUND_CHECKER, .cell = cell, .a = a, .b = b };
}

void background_gradient(struct background *background, float angle,
		uint32_t from, uint32_t to) {
	background_fini(background);
	*background = (struct background){
		.kind = BACKGROUND_GRADIENT, .angle = angle, .a = from, .b = to };
}

void background_fini(struct background *background) {
	if (background->pixels != NULL) {
		free(background->pixels);
		background->pixels = NULL;
	}
	background->width = 0;
	background->height = 0;
}

#if defined(HAVE_LIBPNG) || defined(HAVE_LIBJPEG)
/* A path a person writes: `~/pictures/wall.png` is the home directory, and
 * everything else is taken as it is, relative to wherever the compositor was
 * started from. */
static bool expand_path(const char *path, char *out, size_t outlen) {
	if (path[0] == '~' && (path[1] == '/' || path[1] == '\0')) {
		const char *home = getenv("HOME");
		if (home == NULL || *home == '\0') {
			return false;
		}
		int written = snprintf(out, outlen, "%s%s", home, path + 1);
		return written > 0 && (size_t)written < outlen;
	}
	int written = snprintf(out, outlen, "%s", path);
	return written > 0 && (size_t)written < outlen;
}

#endif

#ifdef HAVE_LIBPNG
/* RGBA in, XRGB8888 out, the image's alpha composited over `backdrop`: a
 * background is opaque, and a translucent picture over nothing would be a hole in
 * the screen. From memory, so the decoder is a pure function of bytes: the unit
 * test hands it a picture and looks at the pixels, with no file and no output. */
static bool decode_png(const void *data, size_t len, const char *what,
		struct background *background, char *err, size_t errlen) {
	const char *path = what;
	png_image image = {0};
	image.version = PNG_IMAGE_VERSION;
	if (!png_image_begin_read_from_memory(&image, data, len)) {
		snprintf(err, errlen, "%s: %s", path, image.message);
		return false;
	}
	// A picture larger than an output has any use for is not a bug worth
	// crashing over, and PNG_IMAGE_SIZE() would overflow the arithmetic below
	if (image.width == 0 || image.height == 0 || image.width > 16384
			|| image.height > 16384) {
		snprintf(err, errlen, "%s: %ux%u is not a size", path, image.width,
			image.height);
		png_image_free(&image);
		return false;
	}

	image.format = PNG_FORMAT_RGBA;
	size_t bytes = PNG_IMAGE_SIZE(image);
	uint8_t *rgba = malloc(bytes);
	uint32_t *pixels = malloc((size_t)image.width * image.height * 4);
	if (rgba == NULL || pixels == NULL
			|| !png_image_finish_read(&image, NULL, rgba, 0, NULL)) {
		snprintf(err, errlen, "%s: %s", path,
			image.message[0] != '\0' ? image.message : "out of memory");
		free(rgba);
		free(pixels);
		png_image_free(&image);
		return false;
	}

	uint8_t back[3] = {
		(uint8_t)(background->a >> 16), (uint8_t)(background->a >> 8),
		(uint8_t)background->a,
	};
	for (size_t i = 0; i < (size_t)image.width * image.height; i++) {
		const uint8_t *in = rgba + i * 4;
		unsigned alpha = in[3];
		uint32_t out = 0;
		for (int channel = 0; channel < 3; channel++) {
			unsigned value = (in[channel] * alpha
				+ back[channel] * (255 - alpha) + 127) / 255;
			out = (out << 8) | value;
		}
		pixels[i] = out;
	}

	free(rgba);
	background->kind = BACKGROUND_IMAGE;
	background->pixels = pixels;
	background->width = (int)image.width;
	background->height = (int)image.height;
	png_image_free(&image);
	return true;
}
#endif

/* JPEG in, XRGB8888 out. A JPEG has no alpha, so there is nothing to composite
 * over the backdrop: every pixel is opaque. The decoder reports a broken file
 * through a longjmp instead of an error code, which is libjpeg's shape; the state
 * it wants freed lives in a struct on the stack, so it is still reachable after
 * the jump. */
#ifdef HAVE_LIBJPEG
struct jpeg_reader {
	struct jpeg_decompress_struct cinfo;
	struct jpeg_error_mgr base_error;
	char message[JMSG_LENGTH_MAX];
	jmp_buf jump;
	uint32_t *pixels;
	unsigned char *row;
	unsigned width, height;
};

static void jpeg_read_error(j_common_ptr cinfo) {
	struct jpeg_reader *reader = cinfo->client_data;
	(*cinfo->err->format_message)(cinfo, reader->message);
	longjmp(reader->jump, 1);
}

/* libjpeg writes warnings to stderr unless a compositor says otherwise, and a
 * picture with a harmless quirk in it is not the compositor's news to report */
static void jpeg_read_silence(j_common_ptr cinfo) {
}

static bool decode_jpeg(const void *data, size_t len, const char *what,
		struct background *background, char *err, size_t errlen) {
	const char *path = what;
	struct jpeg_reader *reader = calloc(1, sizeof(*reader));
	if (reader == NULL) {
		snprintf(err, errlen, "%s: out of memory", path);
		return false;
	}

	reader->cinfo.err = jpeg_std_error(&reader->base_error);
	reader->base_error.error_exit = jpeg_read_error;
	reader->base_error.output_message = jpeg_read_silence;
	reader->cinfo.client_data = reader;

	if (setjmp(reader->jump) != 0) {
		snprintf(err, errlen, "%s: %s", path, reader->message);
		jpeg_destroy_decompress(&reader->cinfo);
		free(reader->pixels);
		free(reader->row);
		free(reader);
		return false;
	}

	jpeg_create_decompress(&reader->cinfo);
	jpeg_mem_src(&reader->cinfo, data, len);
	jpeg_read_header(&reader->cinfo, TRUE);
	// Not the file's own colour space: a CMYK JPEG converted to RGB here is what
	// the screen wants, and libjpeg does that conversion while decoding
	reader->cinfo.out_color_space = JCS_RGB;
	reader->width = reader->cinfo.image_width;
	reader->height = reader->cinfo.image_height;
	if (reader->width == 0 || reader->height == 0 || reader->width > 16384
			|| reader->height > 16384) {
		snprintf(err, errlen, "%s: %ux%u is not a size", path,
			reader->width, reader->height);
		jpeg_destroy_decompress(&reader->cinfo);
		free(reader);
		return false;
	}

	jpeg_start_decompress(&reader->cinfo);
	if (reader->cinfo.output_components != 3) {
		snprintf(err, errlen, "%s: %d components, not three", path,
			reader->cinfo.output_components);
		jpeg_destroy_decompress(&reader->cinfo);
		free(reader);
		return false;
	}

	unsigned width = reader->cinfo.output_width;
	unsigned height = reader->cinfo.output_height;
	reader->pixels = malloc((size_t)width * height * 4);
	reader->row = malloc((size_t)width * 3);
	if (reader->pixels == NULL || reader->row == NULL) {
		snprintf(err, errlen, "%s: out of memory", path);
		jpeg_destroy_decompress(&reader->cinfo);
		free(reader->pixels);
		free(reader->row);
		free(reader);
		return false;
	}

	while (reader->cinfo.output_scanline < height) {
		unsigned char *row = reader->row;
		if (jpeg_read_scanlines(&reader->cinfo, &row, 1) != 1) {
			snprintf(err, errlen, "%s: the picture ends early", path);
			jpeg_destroy_decompress(&reader->cinfo);
			free(reader->pixels);
			free(reader->row);
			free(reader);
			return false;
		}
		uint32_t *out = reader->pixels
			+ (size_t)(reader->cinfo.output_scanline - 1) * width;
		for (unsigned x = 0; x < width; x++) {
			out[x] = ((uint32_t)row[x * 3] << 16)
				| ((uint32_t)row[x * 3 + 1] << 8) | row[x * 3 + 2];
		}
	}
	jpeg_finish_decompress(&reader->cinfo);
	jpeg_destroy_decompress(&reader->cinfo);

	background->kind = BACKGROUND_IMAGE;
	background->pixels = reader->pixels;
	background->width = (int)width;
	background->height = (int)height;
	free(reader->row);
	free(reader);
	return true;
}
#endif

/* What a path says the picture is. The extension decides, and not the bytes: a
 * compositor cannot sniff a format it cannot decode, and a `.png` that is really a
 * JPEG is a file named wrong. */
#if defined(HAVE_LIBPNG) || defined(HAVE_LIBJPEG)
enum picture_format {
	PICTURE_PNG,
	PICTURE_JPEG,
	PICTURE_UNKNOWN,
};

static enum picture_format picture_format_of(const char *path) {
	size_t len = strlen(path);
	const char *dot = len > 4 ? path + len - 4 : NULL;
	if (dot != NULL && strcasecmp(dot, ".png") == 0) {
		return PICTURE_PNG;
	}
	const char *jpeg = len > 4 ? path + len - 4 : NULL;
	if (jpeg != NULL && strcasecmp(jpeg, ".jpg") == 0) {
		return PICTURE_JPEG;
	}
	const char *jpeg_long = len > 5 ? path + len - 5 : NULL;
	if (jpeg_long != NULL && strcasecmp(jpeg_long, ".jpeg") == 0) {
		return PICTURE_JPEG;
	}
	return PICTURE_UNKNOWN;
}
#endif

bool background_image(struct background *background, const char *path, char *err,
		size_t errlen) {
#if defined(HAVE_LIBPNG) || defined(HAVE_LIBJPEG)
	char resolved[4096];
	if (!expand_path(path, resolved, sizeof(resolved))) {
		snprintf(err, errlen, "%s: not a path", path);
		return false;
	}

	// The extension first: a format this build cannot read is refused without
	// opening the file, and the message says which one
	enum picture_format format = picture_format_of(resolved);
	if (format == PICTURE_UNKNOWN) {
		snprintf(err, errlen, "%s: not a .png, .jpg or .jpeg", resolved);
		return false;
	}
#ifdef HAVE_LIBPNG
	bool have_format = format == PICTURE_PNG;
#else
	bool have_format = false;
#endif
#ifdef HAVE_LIBJPEG
	have_format = have_format || format == PICTURE_JPEG;
#endif
	if (!have_format) {
		snprintf(err, errlen,
			"%s: this build has no %s support (the decoder was not found at "
			"build time)", resolved,
			format == PICTURE_PNG ? "PNG" : "JPEG");
		return false;
	}

	// The whole file in memory: a background is one picture, read once, and the
	// decoders take bytes
	FILE *file = fopen(resolved, "rb");
	if (file == NULL) {
		snprintf(err, errlen, "%s: %s", resolved, strerror(errno));
		return false;
	}
	struct {
		unsigned char *data;
		size_t len, capacity;
	} bytes = {0};
	while (true) {
		if (bytes.len == bytes.capacity) {
			size_t capacity = bytes.capacity == 0 ? 1 << 20
				: bytes.capacity * 2;
			unsigned char *grown = realloc(bytes.data, capacity);
			if (grown == NULL) {
				free(bytes.data);
				fclose(file);
				snprintf(err, errlen, "%s: out of memory", resolved);
				return false;
			}
			bytes.data = grown;
			bytes.capacity = capacity;
		}
		size_t got = fread(bytes.data + bytes.len, 1,
			bytes.capacity - bytes.len, file);
		bytes.len += got;
		if (got == 0) {
			break;
		}
	}
	bool failed = ferror(file) != 0;
	fclose(file);
	if (failed) {
		free(bytes.data);
		snprintf(err, errlen, "%s: cannot be read", resolved);
		return false;
	}

	bool ok = format == PICTURE_PNG
		? background_png(bytes.data, bytes.len, background, err, errlen)
		: background_jpeg(bytes.data, bytes.len, background, err, errlen);
	free(bytes.data);
	return ok;
#else
	snprintf(err, errlen, "%s: this build has no picture support (libpng and "
		"libjpeg were not found at build time)", path);
	return false;
#endif
}

bool background_png(const void *data, size_t len, struct background *background,
		char *err, size_t errlen) {
#ifdef HAVE_LIBPNG
	if (data == NULL || len == 0) {
		snprintf(err, errlen, "no bytes: there is nothing to decode");
		return false;
	}
	return decode_png(data, len, "the picture", background, err, errlen);
#else
	snprintf(err, errlen, "this build has no PNG support (libpng was not found "
		"at build time)");
	return false;
#endif
}

bool background_png_write(const char *path, int width, int height,
		const unsigned char *rgb) {
#ifdef HAVE_LIBPNG
	if (path == NULL || width <= 0 || height <= 0 || rgb == NULL) {
		return false;
	}
	FILE *file = fopen(path, "wb");
	if (file == NULL) {
		wlr_log_errno(WLR_ERROR, "cannot write %s", path);
		return false;
	}
	png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL,
		NULL);
	png_infop info = png != NULL ? png_create_info_struct(png) : NULL;
	if (info == NULL) {
		png_destroy_write_struct(png != NULL ? &png : NULL, NULL);
		fclose(file);
		return false;
	}
	// libpng's own error path is a longjmp: a write that fails half way is not
	// something to unwind through, so it lands here and the file is left as it is
	if (setjmp(png_jmpbuf(png)) != 0) {
		png_destroy_write_struct(&png, &info);
		fclose(file);
		wlr_log(WLR_ERROR, "%s: libpng failed to write the picture", path);
		return false;
	}
	png_init_io(png, file);
	png_set_IHDR(png, info, (png_uint_32)width, (png_uint_32)height, 8,
		PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
		PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
	png_write_info(png, info);
	for (int y = 0; y < height; y++) {
		png_write_row(png, (png_const_bytep)(rgb
			+ (size_t)y * (size_t)width * 3));
	}
	png_write_end(png, NULL);
	png_destroy_write_struct(&png, &info);
	fclose(file);
	return true;
#else
	wlr_log(WLR_ERROR, "%s: this build has no PNG support (libpng was not "
		"found at build time)", path);
	return false;
#endif
}

bool background_jpeg(const void *data, size_t len, struct background *background,
		char *err, size_t errlen) {
#ifdef HAVE_LIBJPEG
	if (data == NULL || len == 0) {
		snprintf(err, errlen, "no bytes: there is nothing to decode");
		return false;
	}
	return decode_jpeg(data, len, "the picture", background, err, errlen);
#else
	snprintf(err, errlen, "this build has no JPEG support (libjpeg was not "
		"found at build time)");
	return false;
#endif
}

void background_fit_rects(const struct background *background,
		const struct wlr_box *box, struct wlr_box *dest,
		struct wlr_fbox *source) {
	*dest = (struct wlr_box){ .x = 0, .y = 0,
		.width = box->width, .height = box->height };
	*source = (struct wlr_fbox){ .x = 0, .y = 0,
		.width = background->width, .height = background->height };
	if (background->pixels == NULL || background->width <= 0
			|| background->height <= 0) {
		return;
	}
	// A box with no size is an output that has not been given a mode yet — a
	// connector that just came back. Its scales are 0, and a cover is the box
	// divided by them: 0/0, which the scene's source box asserts on (NaN is
	// neither >= 0 nor anything else). Nothing is drawn for it, and the frame
	// that gives it a size draws the backdrop again
	if (box->width <= 0 || box->height <= 0) {
		*dest = (struct wlr_box){0};
		*source = (struct wlr_fbox){0};
		return;
	}

	double scale_x = (double)box->width / background->width;
	double scale_y = (double)box->height / background->height;
	switch (background->fit) {
	case BACKGROUND_STRETCH:
	case BACKGROUND_TILE:
		// A stretch is the box with the whole picture in it; a tile is drawn as
		// a buffer already the box's size, so both are the plain rectangle
		return;
	case BACKGROUND_COVER: {
		// The bigger of the two scales covers the box, and the source is what is
		// left of the picture — the aspect is kept and no band is empty
		double scale = scale_x > scale_y ? scale_x : scale_y;
		double width = box->width / scale;
		double height = box->height / scale;
		*source = (struct wlr_fbox){
			.x = (background->width - width) / 2.0,
			.y = (background->height - height) / 2.0,
			.width = width,
			.height = height,
		};
		return;
	}
	case BACKGROUND_CONTAIN: {
		// The smaller of the two scales fits it whole, centred: the bands are the
		// colour under the picture, which is exactly what the fallback is
		double scale = scale_x < scale_y ? scale_x : scale_y;
		int width = (int)(background->width * scale + 0.5);
		int height = (int)(background->height * scale + 0.5);
		if (width > box->width) {
			width = box->width;
		}
		if (height > box->height) {
			height = box->height;
		}
		*dest = (struct wlr_box){
			.x = (box->width - width) / 2,
			.y = (box->height - height) / 2,
			.width = width,
			.height = height,
		};
		return;
	}
	}
}

/* A gradient is a scene rect, not a buffer: the GPU draws it, and the fork's
 * gradient fill (the one the focused window's border uses) does the rest. */
static struct wlr_scene_node *background_create_gradient(
		const struct background *background, struct wlr_scene_tree *parent,
		const struct wlr_box *box) {
	float start[4] = {
		color_channel(background->a, 16), color_channel(background->a, 8),
		color_channel(background->a, 0), 1.0f,
	};
	const float colors[8] = {
		color_channel(background->a, 16), color_channel(background->a, 8),
		color_channel(background->a, 0), 1.0f,
		color_channel(background->b, 16), color_channel(background->b, 8),
		color_channel(background->b, 0), 1.0f,
	};
	struct wlr_scene_rect *rect = wlr_scene_rect_create(parent, box->width,
		box->height, start);
	if (rect == NULL) {
		return NULL;
	}
	struct fx_gradient gradient = {
		.kind = FX_GRADIENT_LINEAR,
		.angle = background->angle,
		// The rect's own box: the gradient runs from one end of the output to
		// the other, which is what a backdrop means
		.range = { .x = 0, .y = 0, .width = box->width, .height = box->height },
		.origin = { 0.5f, 0.5f },
		.blend = true,
		.colors_size = 2,
		.colors = colors,
	};
	wlr_scene_rect_set_gradient(rect, &gradient);
	wlr_scene_node_set_position(&rect->node, box->x, box->y);
	wlr_scene_node_lower_to_bottom(&rect->node);
	return &rect->node;
}

struct wlr_scene_node *background_create(const struct background *background,
		struct wlr_scene_tree *parent, const struct wlr_box *box) {
	if (background->kind == BACKGROUND_GRADIENT) {
		return background_create_gradient(background, parent, box);
	}

	// A picture is one node, except when it is contained: the bands it leaves
	// are the colour under it, so the two nodes go in a tree of their own —
	// destroyed together by whoever destroys what this returns
	struct wlr_scene_tree *tree = parent;
	bool contained = background->pixels != NULL
		&& background->fit == BACKGROUND_CONTAIN;
	if (contained) {
		tree = wlr_scene_tree_create(parent);
		if (tree == NULL) {
			return NULL;
		}
		wlr_scene_node_set_position(&tree->node, box->x, box->y);
		const float color[4] = {
			color_channel(background->a, 16), color_channel(background->a, 8),
			color_channel(background->a, 0), 1.0f,
		};
		if (wlr_scene_rect_create(tree, box->width, box->height, color)
				== NULL) {
			wlr_scene_node_destroy(&tree->node);
			return NULL;
		}
	}

	struct background_buffer *buffer = calloc(1, sizeof(*buffer));
	if (buffer == NULL) {
		return NULL;
	}

	int width = box->width;
	int height = box->height;
	bool tiled = background->pixels != NULL
		&& background->fit == BACKGROUND_TILE;
	if (background->pixels != NULL && !tiled) {
		// Shared, not copied: one decoding, one buffer per output, and the
		// scene scales it
		buffer->pixels = background->pixels;
		buffer->stride = (size_t)background->width * 4;
		width = background->width;
		height = background->height;
	} else if (tiled) {
		// A tile is the one fit the scene cannot draw by itself: it repeats, and
		// a scene buffer is one draw. The repetition is written once per output,
		// into a buffer the size of the box, which is what the checker does too
		buffer->stride = (size_t)box->width * 4;
		buffer->pixels = malloc(buffer->stride * (size_t)box->height);
		if (buffer->pixels == NULL) {
			free(buffer);
			if (contained) {
				wlr_scene_node_destroy(&tree->node);
			}
			return NULL;
		}
		buffer->owned = true;
		int image_width = background->width;
		int image_height = background->height;
		for (int y = 0; y < box->height; y++) {
			uint32_t *row = (uint32_t *)((char *)buffer->pixels
				+ (size_t)y * buffer->stride);
			const uint32_t *from = background->pixels
				+ (size_t)(y % image_height) * image_width;
			for (int x = 0; x < box->width; x++) {
				row[x] = from[x % image_width];
			}
		}
	} else {
		buffer->stride = (size_t)box->width * 4;
		buffer->pixels = malloc(buffer->stride * (size_t)box->height);
		if (buffer->pixels == NULL) {
			free(buffer);
			return NULL;
		}
		buffer->owned = true;
		int cell = background->cell;
		for (int y = 0; y < box->height; y++) {
			uint32_t *row = (uint32_t *)((char *)buffer->pixels
				+ (size_t)y * buffer->stride);
			for (int x = 0; x < box->width; x++) {
				bool other = cell > 0 && (((x / cell) + (y / cell)) % 2 == 1);
				row[x] = other ? background->b : background->a;
			}
		}
	}
	wlr_buffer_init(&buffer->base, &background_buffer_impl, width, height);

	struct wlr_scene_buffer *scene_buffer = wlr_scene_buffer_create(tree,
		&buffer->base);
	// The scene holds its own reference from here on
	wlr_buffer_drop(&buffer->base);
	if (scene_buffer == NULL) {
		if (contained) {
			wlr_scene_node_destroy(&tree->node);
		}
		return NULL;
	}

	if (background->pixels != NULL) {
		struct wlr_box dest = {0};
		struct wlr_fbox source = {0};
		background_fit_rects(background, box, &dest, &source);
		if (tiled) {
			// The buffer is the tiled box, not the picture: sampling all of it is
			// what draws the repetition, and 1:1 means no scaling at all
			source = (struct wlr_fbox){ .x = 0, .y = 0,
				.width = width, .height = height };
		}
		wlr_scene_buffer_set_source_box(scene_buffer, &source);
		wlr_scene_buffer_set_dest_size(scene_buffer, dest.width, dest.height);
		// The tree is already at the box, so the picture sits at its place in it
		wlr_scene_node_set_position(&scene_buffer->node,
			contained ? dest.x : box->x, contained ? dest.y : box->y);
	} else {
		wlr_scene_node_set_position(&scene_buffer->node, box->x, box->y);
	}
	struct wlr_scene_node *node = contained ? &tree->node : &scene_buffer->node;
	wlr_scene_node_lower_to_bottom(node);
	return node;
}
