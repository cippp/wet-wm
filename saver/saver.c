/*
 * wet-saver: the lock screen this project draws itself.
 *
 *   wet-saver [--dim 0..100] [--drops N] [--no-blur] [--unlock-after MS]
 *             [--colour RRGGBB]
 *
 * It takes `ext-session-lock-v1` — the protocol the compositor answers — and
 * puts one surface on every output. The surface is translucent: a veil of black
 * over the session (`--dim`, 55% by default) and rain falling on it. The
 * session is under it, and `ext-background-effect-v1` is the client's request
 * for the blur behind its own surface, which is the compositor's to draw with
 * the same passes a window's blur takes: the veil and the rain are what this
 * program owns, the blur is not.
 *
 * Nothing here is input: a locker that drew a field would need a text input
 * protocol and a password file, and this is not one. What it is, is the picture
 * a lock can have when the compositor draws the session under it — and the
 * rain is a memory and a clock, not a compositor's business (`docs/wet-wm.md`,
 * design-decisions/effects-in-wlroots.md).
 *
 * SIGUSR1 ends the lock politely, `--unlock-after MS` does it after a delay (for
 * a scenario), and SIGTERM ends the process: with `--unlock-after` unset and no
 * signal, it locks until somebody unlocks it — which, with no field, is a VT
 * switch or a restart. That is what the protocol asks for and what a screensaver
 * is: a picture, not an authentication.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
// `struct wl_listener` is in the server's core header, and a client that listens
// to a buffer release needs it too
#include <wayland-server-core.h>
#include <wayland-util.h>

#include "ext-background-effect-v1-client-protocol.h"
#include "ext-session-lock-v1-client-protocol.h"

#define MAX_OUTPUTS 8
#define BUFFERS 2

struct drop {
	float x, y, length, speed, alpha;
};

struct output {
	struct wl_output *output;
	uint32_t width, height;
	struct wl_surface *surface;
	struct ext_session_lock_surface_v1 *lock_surface;
	struct ext_background_effect_surface_v1 *effect;
	struct wl_callback *frame;
	int32_t scale;
	struct wl_buffer *buffer[BUFFERS];
	uint32_t *pixels[BUFFERS];
	size_t size[BUFFERS];
	bool busy[BUFFERS];
	struct wl_buffer_listener release[BUFFERS];
	bool used;
};

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct ext_session_lock_manager_v1 *lock_manager;
static struct ext_background_effect_manager_v1 *effect_manager;
static struct ext_session_lock_v1 *lock;
static struct wl_display *display;

static struct output outputs[MAX_OUTPUTS];
static int output_count;

static struct drop *drops;
static int drop_count = 200;
static int dim = 55;
static uint32_t drop_color = 0xcfe6ff;
static bool blur = true;
static bool locked;
static bool done;
static int unlock_after;

static struct timespec last_time;

static int64_t now_ms(void) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static double elapsed(void) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	double dt = (double)(now.tv_sec - last_time.tv_sec)
		+ (double)(now.tv_nsec - last_time.tv_nsec) / 1e9;
	last_time = now;
	// A frame after a pause is not a frame of ten seconds of rain
	return dt > 0.1 ? 0.1 : (dt < 0 ? 0 : dt);
}

static int create_shm_file(size_t size) {
	char name[64];
	snprintf(name, sizeof(name), "/wet-saver-%d", getpid());
	int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
	if (fd < 0) {
		return -1;
	}
	shm_unlink(name);
	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

/* A drop at the top of a screen, of a length and a speed of its own: the rain is
 * the same list for every output, and a drop that reaches the bottom starts
 * again above it */
static void drop_reset(struct drop *drop, int width, int height, bool anywhere) {
	drop->x = (float)(rand() % (width > 0 ? width : 1));
	drop->length = 12.0f + (float)(rand() % 34);
	drop->speed = 320.0f + (float)(rand() % 700);
	drop->alpha = 0.20f + (float)(rand() % 30) / 100.0f;
	drop->y = anywhere ? (float)(rand() % (height > 0 ? height : 1))
		: -(float)(rand() % 200);
}

static void rain_init(int width, int height) {
	if (drops == NULL) {
		drops = calloc((size_t)drop_count, sizeof(*drops));
		if (drops == NULL) {
			return;
		}
		for (int i = 0; i < drop_count; i++) {
			drop_reset(&drops[i], width, height, true);
		}
	}
}

/* Premultiplied over, the way every buffer here is written: the veil is black
 * with an alpha and a drop is a light line whose tail fades */
static uint32_t blend(uint32_t dst, uint32_t src, uint32_t alpha) {
	uint32_t r = ((src >> 16) & 0xff) * alpha / 255;
	uint32_t g = ((src >> 8) & 0xff) * alpha / 255;
	uint32_t b = (src & 0xff) * alpha / 255;
	uint32_t inv = 255 - alpha;
	uint32_t dr = ((dst >> 16) & 0xff) * inv / 255;
	uint32_t dg = ((dst >> 8) & 0xff) * inv / 255;
	uint32_t db = (dst & 0xff) * inv / 255;
	uint32_t da = ((dst >> 24) & 0xff) * inv / 255;
	return (((da + alpha) & 0xff) << 24) | (((dr + r) & 0xff) << 16)
		| (((dg + g) & 0xff) << 8) | ((db + b) & 0xff);
}

static void render(struct output *out, uint32_t *pixels, uint32_t width,
		uint32_t height) {
	uint32_t veil = (uint32_t)((255 * dim / 100) & 0xff) << 24;
	for (uint32_t i = 0; i < width * height; i++) {
		pixels[i] = veil;
	}
	if (drops == NULL) {
		return;
	}
	for (int d = 0; d < drop_count; d++) {
		struct drop *drop = &drops[d];
		int x = (int)drop->x;
		if (x < 0 || (uint32_t)x >= width) {
			continue;
		}
		int top = (int)drop->y;
		int length = (int)drop->length;
		for (int i = 0; i < length; i++) {
			int y = top - i;
			if (y < 0 || (uint32_t)y >= height) {
				continue;
			}
			// The head of the drop is the bright end and the tail fades
			float fade = 1.0f - (float)i / (float)length;
			uint32_t alpha = (uint32_t)(drop->alpha * fade * 255.0f);
			pixels[(uint32_t)y * width + (uint32_t)x] =
				blend(pixels[(uint32_t)y * width + (uint32_t)x],
					drop_color, alpha);
		}
	}
}

static void start_frame(struct output *out);

static void handle_release(void *data, struct wl_buffer *buffer) {
	struct output *out = data;
	for (int i = 0; i < BUFFERS; i++) {
		if (out->buffer[i] == buffer) {
			out->busy[i] = false;
		}
	}
}

static bool buffer_make(struct output *out, int index) {
	uint32_t width = out->width * (uint32_t)out->scale;
	uint32_t height = out->height * (uint32_t)out->scale;
	size_t size = (size_t)width * height * 4;

	if (out->buffer[index] != NULL) {
		wl_buffer_destroy(out->buffer[index]);
		munmap(out->pixels[index], out->size[index]);
		out->buffer[index] = NULL;
	}
	int fd = create_shm_file(size);
	if (fd < 0) {
		return false;
	}
	uint32_t *pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (pixels == MAP_FAILED) {
		close(fd);
		return false;
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
	out->buffer[index] = wl_shm_pool_create_buffer(pool, 0, (int32_t)width,
		(int32_t)height, (int32_t)width * 4, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	if (out->buffer[index] == NULL) {
		munmap(pixels, size);
		return false;
	}
	out->pixels[index] = pixels;
	out->size[index] = size;
	out->busy[index] = false;
	out->release[index].release = handle_release;
	wl_buffer_add_listener(out->buffer[index], &out->release[index], out);
	return true;
}

static void draw(struct output *out) {
	if (out->surface == NULL || out->width == 0 || out->height == 0) {
		return;
	}
	if (out->buffer[0] == NULL || out->buffer[1] == NULL) {
		if (!buffer_make(out, 0) || !buffer_make(out, 1)) {
			return;
		}
		rain_init((int)out->width, (int)out->height);
	}
	int index = out->busy[0] ? 1 : 0;
	if (out->busy[index]) {
		// Both buffers are still the compositor's: the frame is dropped, and the
		// next callback draws it
		return;
	}
	uint32_t width = out->width * (uint32_t)out->scale;
	uint32_t height = out->height * (uint32_t)out->scale;
	render(out, out->pixels[index], width, height);
	wl_surface_set_buffer_scale(out->surface, out->scale);
	wl_surface_attach(out->surface, out->buffer[index], 0, 0);
	wl_surface_damage_buffer(out->surface, 0, 0, (int32_t)width,
		(int32_t)height);
	wl_surface_commit(out->surface);
	out->busy[index] = true;
}

static void handle_frame(void *data, struct wl_callback *callback, uint32_t time);

static const struct wl_callback_listener frame_listener = {
	.done = handle_frame,
};

static void start_frame(struct output *out) {
	if (out->surface == NULL) {
		return;
	}
	if (out->frame != NULL) {
		wl_callback_destroy(out->frame);
	}
	out->frame = wl_surface_frame(out->surface);
	wl_callback_add_listener(out->frame, &frame_listener, out);
}

static void handle_frame(void *data, struct wl_callback *callback,
		uint32_t time) {
	struct output *out = data;
	wl_callback_destroy(callback);
	out->frame = NULL;

	double dt = elapsed();
	for (int i = 0; i < drop_count; i++) {
		struct drop *drop = &drops[i];
		drop->y += drop->speed * (float)dt;
		if (drop->y - drop->length > (float)out->height) {
			drop_reset(drop, (int)out->width, 0, false);
		}
	}
	start_frame(out);
	draw(out);
}

/* The blur: the region is the whole surface, because the veil covers the whole
 * of it, and the compositor draws the passes behind it. A surface that asks for
 * nothing is a surface over the session and nothing more */
static void blur_apply(struct output *out) {
	if (!blur || effect_manager == NULL || out->surface == NULL
			|| out->width == 0 || out->height == 0) {
		return;
	}
	if (out->effect == NULL) {
		out->effect = ext_background_effect_manager_v1_get_background_effect(
			effect_manager, out->surface);
		if (out->effect == NULL) {
			return;
		}
	}
	struct wl_region *region = wl_compositor_create_region(compositor);
	wl_region_add(region, 0, 0, (int32_t)out->width, (int32_t)out->height);
	ext_background_effect_surface_v1_set_blur_region(out->effect, region);
	wl_region_destroy(region);
}

static void handle_lock_surface_configure(void *data,
		struct ext_session_lock_surface_v1 *lock_surface, uint32_t serial,
		uint32_t width, uint32_t height) {
	struct output *out = data;

	ext_session_lock_surface_v1_ack_configure(lock_surface, serial);
	if (out->width == width && out->height == height) {
		return;
	}
	out->width = width;
	out->height = height;
	blur_apply(out);
	printf("wet-saver: surface %ux%u\n", width, height);
	fflush(stdout);
	// The callback is asked for before the commit: the compositor schedules the
	// next frame when a commit has one pending, and a commit without one is a
	// surface that stops
	start_frame(out);
	draw(out);
}

static const struct ext_session_lock_surface_v1_listener lock_surface_listener = {
	.configure = handle_lock_surface_configure,
};

static void handle_locked(void *data, struct ext_session_lock_v1 *session_lock) {
	locked = true;
	// The rain falls on every output the session has, and the clock starts now
	clock_gettime(CLOCK_MONOTONIC, &last_time);
	printf("wet-saver: locked\n");
	fflush(stdout);
	for (int i = 0; i < MAX_OUTPUTS; i++) {
		struct output *out = &outputs[i];
		if (!out->used || out->output == NULL) {
			continue;
		}
		if (out->surface == NULL) {
			out->surface = wl_compositor_create_surface(compositor);
		}
		out->lock_surface = ext_session_lock_v1_get_lock_surface(
			session_lock, out->surface, out->output);
		if (out->lock_surface == NULL) {
			continue;
		}
		ext_session_lock_surface_v1_add_listener(out->lock_surface,
			&lock_surface_listener, out);
	}
}

static void handle_finished(void *data, struct ext_session_lock_v1 *lock) {
	printf("wet-saver: finished\n");
	fflush(stdout);
	done = true;
}

static const struct ext_session_lock_v1_listener lock_listener = {
	.locked = handle_locked,
	.finished = handle_finished,
};

static void handle_signal(int signo) {
	done = true;
}

/* What a screen is, before it has a surface: the scale is the one the compositor
 * asks for, and the size comes with the configure */
static void handle_output_geometry(void *data, struct wl_output *wl_output,
		int32_t x, int32_t y, int32_t width, int32_t height, int32_t subpixel,
		const char *make, const char *model, int32_t transform) {
}

static void handle_output_mode(void *data, struct wl_output *wl_output,
		uint32_t flags, int32_t width, int32_t height, int32_t refresh) {
}

static void handle_output_done(void *data, struct wl_output *wl_output) {
}

static void handle_output_scale(void *data, struct wl_output *wl_output,
		int32_t scale) {
	struct output *out = data;
	out->scale = scale > 0 ? scale : 1;
}

static void handle_output_name(void *data, struct wl_output *wl_output,
		const char *name) {
}

static void handle_output_description(void *data, struct wl_output *wl_output,
		const char *description) {
}

static const struct wl_output_listener output_listener = {
	.geometry = handle_output_geometry,
	.mode = handle_output_mode,
	.done = handle_output_done,
	.scale = handle_output_scale,
	.name = handle_output_name,
	.description = handle_output_description,
};

static void handle_global(void *data, struct wl_registry *registry,
		uint32_t name, const char *interface, uint32_t version) {
	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		compositor = wl_registry_bind(registry, name, &wl_compositor_interface,
			version < 4 ? version : 4);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, wl_output_interface.name) == 0
			&& output_count < MAX_OUTPUTS) {
		struct output *out = &outputs[output_count++];
		out->used = true;
		out->scale = 1;
		out->output = wl_registry_bind(registry, name, &wl_output_interface,
			version < 2 ? version : 2);
		wl_output_add_listener(out->output, &output_listener, out);
	} else if (strcmp(interface, ext_session_lock_manager_v1_interface.name)
			== 0) {
		lock_manager = wl_registry_bind(registry, name,
			&ext_session_lock_manager_v1_interface, 1);
	} else if (strcmp(interface,
			ext_background_effect_manager_v1_interface.name) == 0) {
		effect_manager = wl_registry_bind(registry, name,
			&ext_background_effect_manager_v1_interface, 1);
	}
}

static void handle_global_remove(void *data, struct wl_registry *registry,
		uint32_t name) {
}

static const struct wl_registry_listener registry_listener = {
	.global = handle_global,
	.global_remove = handle_global_remove,
};

int main(int argc, char **argv) {
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--dim") == 0 && i + 1 < argc) {
			dim = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--drops") == 0 && i + 1 < argc) {
			drop_count = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--colour") == 0 && i + 1 < argc) {
			drop_color = (uint32_t)strtoul(argv[++i], NULL, 16) & 0xffffff;
		} else if (strcmp(argv[i], "--no-blur") == 0) {
			blur = false;
		} else if (strcmp(argv[i], "--unlock-after") == 0 && i + 1 < argc) {
			unlock_after = atoi(argv[++i]);
		} else {
			fprintf(stderr, "wet-saver: unknown argument: %s\n", argv[i]);
			return 2;
		}
	}
	if (dim < 0) {
		dim = 0;
	}
	if (dim > 100) {
		dim = 100;
	}
	if (drop_count < 0) {
		drop_count = 0;
	}
	if (drop_count > 4000) {
		drop_count = 4000;
	}

	display = wl_display_connect(NULL);
	if (display == NULL) {
		fprintf(stderr, "wet-saver: cannot connect to the compositor\n");
		return 1;
	}
	struct wl_registry *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	if (wl_display_roundtrip(display) < 0 || wl_display_roundtrip(display) < 0) {
		fprintf(stderr, "wet-saver: the compositor went away\n");
		return 1;
	}
	if (lock_manager == NULL || compositor == NULL || shm == NULL) {
		fprintf(stderr, "wet-saver: no session lock manager\n");
		return 1;
	}

	lock = ext_session_lock_manager_v1_lock(lock_manager);
	ext_session_lock_v1_add_listener(lock, &lock_listener, NULL);
	wl_display_flush(display);

	struct sigaction action = { .sa_handler = handle_signal };
	sigaction(SIGUSR1, &action, NULL);
	sigaction(SIGTERM, &action, NULL);

	int64_t locked_at = -1;
	while (!done) {
		while (wl_display_prepare_read(display) != 0) {
			if (wl_display_dispatch_pending(display) < 0) {
				goto out;
			}
		}
		wl_display_flush(display);
		struct pollfd pfd = { .fd = wl_display_get_fd(display),
			.events = POLLIN };
		int ready = poll(&pfd, 1, 10);
		if (ready > 0) {
			if (wl_display_read_events(display) < 0
					|| wl_display_dispatch_pending(display) < 0) {
				goto out;
			}
		} else {
			wl_display_cancel_read(display);
			if (ready < 0 && errno != EINTR) {
				break;
			}
		}

		if (locked && locked_at < 0) {
			locked_at = now_ms();
		}
		if (unlock_after > 0 && locked && locked_at >= 0
				&& now_ms() - locked_at >= unlock_after) {
			printf("wet-saver: unlocked\n");
			fflush(stdout);
			ext_session_lock_v1_unlock_and_destroy(lock);
			lock = NULL;
			// The request is on the wire and the process has to stay until the
			// compositor read it, or it is a locker that died
			wl_display_flush(display);
			for (int i = 0; i < 20; i++) {
				wl_display_roundtrip(display);
				struct timespec pause = { .tv_nsec = 10000000 };
				nanosleep(&pause, NULL);
			}
			done = true;
		}
	}

out:
	return 0;
}
