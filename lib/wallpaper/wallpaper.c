#include "wallpaper.h"

#include <drm_fourcc.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/box.h>
#include <wlr/util/log.h>

#ifdef HAVE_LIBPNG
#include <png.h>
#endif

/* The scene's buffers are the renderer's; a picture written by the CPU needs one
 * of its own. `owned` says whether the pixels go away with the buffer: a
 * generated pattern belongs to the one output it was drawn for, an image belongs
 * to the wallpaper and is shared by every output. */
struct wallpaper_buffer {
	struct wlr_buffer base;
	uint32_t *pixels;
	size_t stride;
	bool owned;
};

static void wallpaper_buffer_destroy(struct wlr_buffer *wlr_buffer) {
	struct wallpaper_buffer *buffer = wl_container_of(wlr_buffer, buffer, base);
	if (buffer->owned) {
		free(buffer->pixels);
	}
	free(buffer);
}

static bool wallpaper_buffer_begin_data_ptr_access(
		struct wlr_buffer *wlr_buffer, uint32_t flags, void **data,
		uint32_t *format, size_t *stride) {
	struct wallpaper_buffer *buffer = wl_container_of(wlr_buffer, buffer, base);
	*data = buffer->pixels;
	*format = DRM_FORMAT_XRGB8888;
	*stride = buffer->stride;
	return true;
}

static void wallpaper_buffer_end_data_ptr_access(struct wlr_buffer *wlr_buffer) {
}

static const struct wlr_buffer_impl wallpaper_buffer_impl = {
	.destroy = wallpaper_buffer_destroy,
	.begin_data_ptr_access = wallpaper_buffer_begin_data_ptr_access,
	.end_data_ptr_access = wallpaper_buffer_end_data_ptr_access,
};

void wallpaper_solid(struct wallpaper *wallpaper, uint32_t color) {
	wallpaper_fini(wallpaper);
	*wallpaper = (struct wallpaper){ .cell = 0, .a = color, .b = color };
}

void wallpaper_checker(struct wallpaper *wallpaper, int cell, uint32_t a,
		uint32_t b) {
	wallpaper_fini(wallpaper);
	*wallpaper = (struct wallpaper){ .cell = cell, .a = a, .b = b };
}

void wallpaper_fini(struct wallpaper *wallpaper) {
	if (wallpaper->pixels != NULL) {
		free(wallpaper->pixels);
		wallpaper->pixels = NULL;
	}
	wallpaper->width = 0;
	wallpaper->height = 0;
}

#ifdef HAVE_LIBPNG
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

/* RGBA in, XRGB8888 out, the image's alpha composited over `backdrop`: a
 * wallpaper is opaque, and a translucent picture over nothing would be a hole in
 * the screen. From memory, so the decoder is a pure function of bytes: the unit
 * test hands it a picture and looks at the pixels, with no file and no output. */
static bool decode_png(const void *data, size_t len, const char *what,
		struct wallpaper *wallpaper, char *err, size_t errlen) {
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
		(uint8_t)(wallpaper->a >> 16), (uint8_t)(wallpaper->a >> 8),
		(uint8_t)wallpaper->a,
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
	wallpaper->pixels = pixels;
	wallpaper->width = (int)image.width;
	wallpaper->height = (int)image.height;
	png_image_free(&image);
	return true;
}
#endif

bool wallpaper_image(struct wallpaper *wallpaper, const char *path, char *err,
		size_t errlen) {
#ifdef HAVE_LIBPNG
	char resolved[4096];
	if (!expand_path(path, resolved, sizeof(resolved))) {
		snprintf(err, errlen, "%s: not a path", path);
		return false;
	}
	// The whole file in memory: a wallpaper is one picture, read once, and the
	// decoder below takes bytes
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
	bool ok = !failed && wallpaper_png(bytes.data, bytes.len, wallpaper, err,
			errlen);
	free(bytes.data);
	if (failed) {
		snprintf(err, errlen, "%s: cannot be read", resolved);
		return false;
	}
	return ok;
#else
	snprintf(err, errlen, "%s: this build has no PNG support (libpng was not "
		"found at build time)", path);
	return false;
#endif
}

bool wallpaper_png(const void *data, size_t len, struct wallpaper *wallpaper,
		char *err, size_t errlen) {
#ifdef HAVE_LIBPNG
	if (data == NULL || len == 0) {
		snprintf(err, errlen, "no bytes: there is nothing to decode");
		return false;
	}
	return decode_png(data, len, "the picture", wallpaper, err, errlen);
#else
	snprintf(err, errlen, "this build has no PNG support (libpng was not found "
		"at build time)");
	return false;
#endif
}

/* The image scaled to the output and cropped from the middle: the smaller of the
 * two scales covers the box, and the source box is what is left of the picture —
 * so the aspect is kept and no band of the screen is empty. */
static struct wlr_fbox cover_box(const struct wallpaper *wallpaper,
		const struct wlr_box *box) {
	double scale_x = (double)box->width / wallpaper->width;
	double scale_y = (double)box->height / wallpaper->height;
	double scale = scale_x > scale_y ? scale_x : scale_y;
	double width = box->width / scale;
	double height = box->height / scale;
	return (struct wlr_fbox){
		.x = (wallpaper->width - width) / 2.0,
		.y = (wallpaper->height - height) / 2.0,
		.width = width,
		.height = height,
	};
}

struct wlr_scene_buffer *wallpaper_create(const struct wallpaper *wallpaper,
		struct wlr_scene_tree *parent, const struct wlr_box *box) {
	struct wallpaper_buffer *buffer = calloc(1, sizeof(*buffer));
	if (buffer == NULL) {
		return NULL;
	}

	int width = box->width;
	int height = box->height;
	if (wallpaper->pixels != NULL) {
		// Shared, not copied: one decoding, one buffer per output, and the
		// scene scales it
		buffer->pixels = wallpaper->pixels;
		buffer->stride = (size_t)wallpaper->width * 4;
		width = wallpaper->width;
		height = wallpaper->height;
	} else {
		buffer->stride = (size_t)box->width * 4;
		buffer->pixels = malloc(buffer->stride * (size_t)box->height);
		if (buffer->pixels == NULL) {
			free(buffer);
			return NULL;
		}
		buffer->owned = true;
		int cell = wallpaper->cell;
		for (int y = 0; y < box->height; y++) {
			uint32_t *row = (uint32_t *)((char *)buffer->pixels
				+ (size_t)y * buffer->stride);
			for (int x = 0; x < box->width; x++) {
				bool other = cell > 0 && (((x / cell) + (y / cell)) % 2 == 1);
				row[x] = other ? wallpaper->b : wallpaper->a;
			}
		}
	}
	wlr_buffer_init(&buffer->base, &wallpaper_buffer_impl, width, height);

	struct wlr_scene_buffer *scene_buffer = wlr_scene_buffer_create(parent,
		&buffer->base);
	// The scene holds its own reference from here on
	wlr_buffer_drop(&buffer->base);
	if (scene_buffer == NULL) {
		return NULL;
	}

	if (wallpaper->pixels != NULL) {
		struct wlr_fbox source = cover_box(wallpaper, box);
		wlr_scene_buffer_set_source_box(scene_buffer, &source);
		wlr_scene_buffer_set_dest_size(scene_buffer, box->width, box->height);
	}
	wlr_scene_node_set_position(&scene_buffer->node, box->x, box->y);
	wlr_scene_node_lower_to_bottom(&scene_buffer->node);
	return scene_buffer;
}
