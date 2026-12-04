/*
 * A picture from `lib/icon` as a buffer the scene can sample: see picture.h.
 */
#include "picture.h"

#include <stdlib.h>

#include <drm_fourcc.h>

#include <wlr/interfaces/wlr_buffer.h>

#include "icon.h"

struct picture {
	struct wlr_buffer base;
	uint32_t *pixels;
	size_t stride;
};

static void picture_destroy(struct wlr_buffer *buffer) {
	struct picture *picture = wl_container_of(buffer, picture, base);
	free(picture->pixels);
	free(picture);
}

static bool picture_begin_access(struct wlr_buffer *buffer, uint32_t flags,
		void **data, uint32_t *format, size_t *stride) {
	struct picture *picture = wl_container_of(buffer, picture, base);
	*data = picture->pixels;
	*format = DRM_FORMAT_ARGB8888;
	*stride = picture->stride;
	return true;
}

static void picture_end_access(struct wlr_buffer *buffer) {
	(void)buffer;
}

static const struct wlr_buffer_impl picture_impl = {
	.destroy = picture_destroy,
	.begin_data_ptr_access = picture_begin_access,
	.end_data_ptr_access = picture_end_access,
};

struct wlr_buffer *picture_buffer(struct icon_image *image) {
	if (image == NULL || image->pixels == NULL || image->width <= 0
			|| image->height <= 0) {
		return NULL;
	}
	struct picture *picture = calloc(1, sizeof(*picture));
	if (picture == NULL) {
		return NULL;
	}
	picture->pixels = image->pixels;
	picture->stride = (size_t)image->width * 4;
	image->pixels = NULL;
	wlr_buffer_init(&picture->base, &picture_impl, image->width,
		image->height);
	return &picture->base;
}
