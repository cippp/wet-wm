#include "thumbnail.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include <drm_fourcc.h>

#include <wlr/backend.h>
#include <wlr/backend/interface.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/interfaces/wlr_output.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/box.h>
#include <wlr/util/log.h>

/* The real output is the compositor's; this one exists for one render and has
 * no backend behind it, the same shape the capture source uses. */
struct thumbnail_device {
	struct wlr_backend backend;
	struct wlr_output output;
	struct wlr_scene_output *scene_output;
};

static bool device_commit(struct wlr_output *output,
		const struct wlr_output_state *state) {
	(void)output;
	(void)state;
	return true;
}

static const struct wlr_output_impl device_output_impl = {
	.commit = device_commit,
};

static const struct wlr_backend_impl device_backend_impl = {0};

/* The buffer the caller keeps: premultiplied ARGB8888, the layout the scene's
 * own buffers and `picture.c` use. */
struct thumbnail_buffer {
	struct wlr_buffer base;
	uint32_t *pixels;
};

static void thumbnail_buffer_destroy(struct wlr_buffer *buffer) {
	struct thumbnail_buffer *thumbnail =
		wl_container_of(buffer, thumbnail, base);
	free(thumbnail->pixels);
	free(thumbnail);
}

static bool thumbnail_buffer_begin_access(struct wlr_buffer *buffer,
		uint32_t flags, void **data, uint32_t *format, size_t *stride) {
	struct thumbnail_buffer *thumbnail =
		wl_container_of(buffer, thumbnail, base);
	(void)flags;
	*data = thumbnail->pixels;
	*format = DRM_FORMAT_ARGB8888;
	*stride = (size_t)thumbnail->base.width * 4;
	return true;
}

static void thumbnail_buffer_end_access(struct wlr_buffer *buffer) {
	(void)buffer;
}

static const struct wlr_buffer_impl thumbnail_buffer_impl = {
	.destroy = thumbnail_buffer_destroy,
	.begin_data_ptr_access = thumbnail_buffer_begin_access,
	.end_data_ptr_access = thumbnail_buffer_end_access,
};

static struct wlr_scene *scene_of_node(struct wlr_scene_node *node) {
	struct wlr_scene_tree *tree = node->type == WLR_SCENE_NODE_TREE
		? wlr_scene_tree_from_node(node) : node->parent;
	while (tree->node.parent != NULL) {
		tree = tree->node.parent;
	}
	struct wlr_scene *scene = wl_container_of(tree, scene, tree);
	return scene;
}

/* One pixel as premultiplied ARGB8888 in a uint32: 0xAARRGGBB. The readback
 * format differs between renderers (GLES2 reports what it read, Vulkan the
 * texture's own), so the bytes are taken in the order the format names. */
static bool convert_pixels(const unsigned char *src, size_t stride,
		int width, int height, uint32_t format, uint32_t *dst) {
	size_t bpp;
	switch (format) {
	case DRM_FORMAT_ARGB8888:
	case DRM_FORMAT_XRGB8888:
	case DRM_FORMAT_ABGR8888:
	case DRM_FORMAT_XBGR8888:
		bpp = 4;
		break;
	case DRM_FORMAT_BGR888:
	case DRM_FORMAT_RGB888:
		bpp = 3;
		break;
	default:
		wlr_log(WLR_ERROR, "wet: thumbnail read format 0x%08"
			PRIX32 " is not supported", format);
		return false;
	}
	for (int y = 0; y < height; y++) {
		const unsigned char *row = src + stride * (size_t)y;
		for (int x = 0; x < width; x++) {
			const unsigned char *p = row + (size_t)x * bpp;
			uint32_t pixel;
			switch (format) {
			case DRM_FORMAT_ARGB8888:
				pixel = (uint32_t)p[0] | (uint32_t)p[1] << 8
					| (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
				break;
			case DRM_FORMAT_XRGB8888:
				pixel = (uint32_t)p[0] | (uint32_t)p[1] << 8
					| (uint32_t)p[2] << 16 | 0xff000000u;
				break;
			case DRM_FORMAT_ABGR8888:
				pixel = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8
					| (uint32_t)p[2] | (uint32_t)p[3] << 24;
				break;
			case DRM_FORMAT_XBGR8888:
				pixel = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8
					| (uint32_t)p[2] | 0xff000000u;
				break;
			case DRM_FORMAT_BGR888:
				pixel = (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8
					| (uint32_t)p[0] | 0xff000000u;
				break;
			default: // DRM_FORMAT_RGB888
				pixel = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8
					| (uint32_t)p[2] | 0xff000000u;
				break;
			}
			dst[(size_t)y * (size_t)width + (size_t)x] = pixel;
		}
	}
	return true;
}

/* The rendered frame's pixels as a buffer of our own. `current_buffer` is held
 * by the output until it is finished, so the texture reads what the commit
 * put there. */
static struct wlr_buffer *readback(struct wlr_renderer *renderer,
		struct wlr_buffer *source) {
	struct wlr_texture *texture = wlr_texture_from_buffer(renderer, source);
	if (texture == NULL) {
		return NULL;
	}
	int width = texture->width;
	int height = texture->height;
	uint32_t format = wlr_texture_preferred_read_format(texture);
	if (format == DRM_FORMAT_INVALID) {
		wlr_texture_destroy(texture);
		return NULL;
	}
	size_t bpp = (format == DRM_FORMAT_BGR888 || format == DRM_FORMAT_RGB888)
		? 3 : 4;
	size_t stride = (size_t)width * bpp;
	unsigned char *data = calloc(1, stride * (size_t)height);
	struct thumbnail_buffer *out = calloc(1, sizeof(*out));
	if (data == NULL || out == NULL) {
		free(data);
		free(out);
		wlr_texture_destroy(texture);
		return NULL;
	}
	out->pixels = calloc((size_t)width * (size_t)height, sizeof(uint32_t));
	if (out->pixels == NULL) {
		free(data);
		free(out);
		wlr_texture_destroy(texture);
		return NULL;
	}
	bool read = wlr_texture_read_pixels(texture,
		&(struct wlr_texture_read_pixels_options) {
			.data = data,
			.format = format,
			.stride = stride,
		});
	wlr_texture_destroy(texture);
	bool ok = read && convert_pixels(data, stride, width, height, format,
		out->pixels);
	free(data);
	if (!ok) {
		free(out->pixels);
		free(out);
		return NULL;
	}
	wlr_buffer_init(&out->base, &thumbnail_buffer_impl, width, height);
	return &out->base;
}

struct wlr_buffer *thumbnail_capture(struct wlr_scene_node *node,
		struct wlr_renderer *renderer, struct wlr_allocator *allocator,
		struct wl_event_loop *event_loop, double scale) {
	if (node == NULL || renderer == NULL || allocator == NULL
			|| event_loop == NULL) {
		return NULL;
	}
	if (!(scale > 0.0) || !isfinite(scale)) {
		scale = 1.0;
	}
	struct wlr_box extents;
	if (!wlr_scene_node_get_extents(node, &extents)
			|| extents.width <= 0 || extents.height <= 0) {
		return NULL;
	}
	/* The mode is a uint32 in the protocol underneath and a thumbnail has no
	 * use for a scale past a few times the node's own pixels */
	if (scale > 4.0) {
		scale = 4.0;
	}
	int width = (int)(extents.width * scale + 0.5);
	int height = (int)(extents.height * scale + 0.5);
	if (width < 1) {
		width = 1;
	}
	if (height < 1) {
		height = 1;
	}

	static unsigned counter;
	struct thumbnail_device device = {0};
	wlr_backend_init(&device.backend, &device_backend_impl);
	device.backend.buffer_caps = WLR_BUFFER_CAP_DMABUF | WLR_BUFFER_CAP_SHM;
	wlr_output_init(&device.output, &device.backend, &device_output_impl,
		event_loop, NULL);
	char name[64];
	snprintf(name, sizeof(name), "THUMB-%u", ++counter);
	wlr_output_set_name(&device.output, name);

	struct wlr_buffer *result = NULL;
	if (wlr_output_init_render(&device.output, allocator, renderer)) {
		device.scene_output = wlr_scene_output_create(
			scene_of_node(node), &device.output);
	}
	if (device.scene_output != NULL) {
		wlr_scene_output_set_position(device.scene_output, extents.x,
			extents.y);
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		wlr_output_state_set_enabled(&state, true);
		wlr_output_state_set_custom_mode(&state, width, height, 0);
		wlr_output_state_set_scale(&state, (float)scale);
		bool ok = wlr_scene_output_build_state(device.scene_output,
			&state, NULL) &&
			wlr_output_commit_state(device.scene_output->output, &state);
		wlr_output_state_finish(&state);
		if (ok) {
			struct wlr_buffer *current =
				wlr_output_get_current_buffer(&device.output);
			if (current != NULL) {
				wlr_buffer_lock(current);
				result = readback(renderer, current);
				wlr_buffer_unlock(current);
			}
		}
		if (device.scene_output != NULL) {
			wlr_scene_output_destroy(device.scene_output);
		}
	}
	wlr_output_finish(&device.output);
	wlr_backend_finish(&device.backend);
	return result;
}
