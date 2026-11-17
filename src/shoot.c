/*
 * The screenshot keys: the screen the focused window is on, or that window with
 * its ring.
 *
 * It is the compositor's own capture, not a client's. There is a protocol for
 * the screen — wlr-screencopy, and grim binds it — but not for one window: a
 * tool that wants a single window has to be told which, and `grim` has nothing to
 * be told with (ext-image-copy-capture, the protocol that can name one, is not
 * here). The compositor already knows which window has the focus and already
 * reads back the frame it drew, so the key is a request for the next committed
 * frame and the file comes out of that.
 *
 * What lands in the file is the frame on screen cropped to the window's box, so
 * what is over the window is what the shot shows: a window under another one, or
 * one dragged half off its screen, is a shot of what can be seen of it. Drawing
 * the window on its own would be a second renderer for the same picture — and
 * the point of the ring, the shadow and the blur is that they are the frame the
 * compositor produced.
 */

#include "wm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* `shot_dir` from the file, with `~` and `$HOME` expanded. Read here rather than
 * at load so that the dump writes what the person wrote, and so that a session
 * that changes HOME is not a session with a stale path. */
static bool shot_dir_resolved(struct wm *wm, char *out, size_t outlen) {
	const char *dir = wm->shot_dir;
	const char *home = getenv("HOME");
	if (dir[0] == '\0') {
		if (home == NULL || home[0] == '\0') {
			return false;
		}
		snprintf(out, outlen, "%s", home);
		return true;
	}
	if (dir[0] == '~' && (dir[1] == '/' || dir[1] == '\0')) {
		if (home == NULL || home[0] == '\0') {
			return false;
		}
		snprintf(out, outlen, "%s%s", home, dir + 1);
		return true;
	}
	snprintf(out, outlen, "%s", dir);
	return true;
}

/* The box of a window and its ring, in the output's own pixels.
 *
 * The scene is in layout coordinates: the frame box is relative to the window's
 * group, and the group is somewhere on the layout. The output's place on the
 * layout is subtracted, then the scale is applied — everything the compositor is
 * configured with is in logical units and the frame is made of device pixels —
 * and the transform moves the box into the buffer, which is what the readback
 * hands over. A window hanging off its screen is cut to the part that is on it. */
static struct wlr_box shot_window_box(struct wm *wm, struct client *client,
		struct output *output) {
	struct wlr_box frame = client_frame_box(client);
	// The ring, which is drawn outside the frame: a shot of the window is a shot
	// of the window as it looks, frame included. The shadow is not — it is drawn
	// to fade into the backdrop, and a crop of it fades into a wallpaper nobody
	// asked to see
	int border = client_border(client);
	frame.x -= border;
	frame.y -= border;
	frame.width += 2 * border;
	frame.height += 2 * border;
	int x = 0, y = 0;
	wlr_scene_node_coords(&client->group->node, &x, &y);
	struct wlr_box place;
	wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &place);

	struct wlr_output *wlr_output = output->wlr_output;
	double scale = wlr_output->scale;
	// The frame is inches away from the pixel grid at a fractional scale, and a
	// box rounded outwards takes the ring in rather than leaving a corner of it
	// behind
	struct wlr_box device = {
		.x = (int)((x + frame.x - place.x) * scale),
		.y = (int)((y + frame.y - place.y) * scale),
		.width = (int)(frame.width * scale + 0.5),
		.height = (int)(frame.height * scale + 0.5),
	};

	// On screen, or the part of it that is: a capture reads pixels that exist
	struct wlr_box on_screen = {0, 0, wlr_output->width, wlr_output->height};
	struct wlr_box clipped;
	if (!wlr_box_intersection(&clipped, &device, &on_screen)
			|| wlr_box_empty(&clipped)) {
		return (struct wlr_box){0};
	}
	if (!wlr_box_equal(&clipped, &device)) {
		wlr_log(WLR_INFO, "wet: a shot of window %d is cut to the part of it "
			"on %s", client->id, wlr_output->name);
	}

	struct wlr_box buffer_box;
	wlr_box_transform(&buffer_box, &clipped, wlr_output->transform,
		wlr_output->width, wlr_output->height);
	return buffer_box;
}

bool shot_request(struct wm *wm, enum shot_target target, const char *path,
		const char *command) {
	if (wm->dump_pending || wm->settle_pending) {
		// One capture at a time: the reply of the first is answered at the next
		// commit, and two requests would race for the same field
		wlr_log(WLR_INFO, "wet: a frame is already pending, no shot");
		return false;
	}
	struct output *output = first_output(wm);
	struct client *client = NULL;
	if (target == SHOT_WINDOW) {
		client = find_client(wm, wm->focused);
		if (client == NULL || !client_visible(wm, client)) {
			wlr_log(WLR_INFO, "wet: no window to photograph");
			return false;
		}
		struct output *own = output_of_client(wm, client);
		if (own != NULL) {
			output = own;
		}
	}
	if (output == NULL || output->off) {
		wlr_log(WLR_INFO, "wet: no screen to photograph");
		return false;
	}

	char name[SHOT_DIR + 64];
	if (path == NULL) {
		char dir[SHOT_DIR];
		if (!shot_dir_resolved(wm, dir, sizeof(dir))) {
			wlr_log(WLR_ERROR, "wet: no shot_dir and no HOME: nowhere to "
				"write the screenshot");
			return false;
		}
		time_t now = time(NULL);
		struct tm broken_down;
		if (localtime_r(&now, &broken_down) == NULL) {
			return false;
		}
		// The second it was taken, so two shots a minute apart are two files and
		// not one overwritten
		char stamp[32];
		if (strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &broken_down)
				== 0) {
			return false;
		}
		snprintf(name, sizeof(name), "%s/shot-%s-%s.png", dir, stamp,
			shot_target_to_name(target));
		path = name;
	}

	snprintf(wm->dump_path, sizeof(wm->dump_path), "%s", path);
	wm->dump_command[0] = '\0';
	if (command != NULL) {
		snprintf(wm->dump_command, sizeof(wm->dump_command), "%s", command);
	}
	wm->dump_box = client != NULL
		? shot_window_box(wm, client, output) : (struct wlr_box){0};
	if (client != NULL && wlr_box_empty(&wm->dump_box)) {
		wlr_log(WLR_INFO, "wet: window %d is off %s, no shot", client->id,
			output->wlr_output->name);
		return false;
	}
	wm->dump_pending = true;
	wm->dump_output = output->wlr_output;

	// A complete frame, not whatever damage the compositor happened to have: a
	// window that has not moved in a while has none, and the capture would be of
	// the pixels the last partial render left in the buffer
	pixman_region32_t whole;
	pixman_region32_init_rect(&whole, 0, 0, output->wlr_output->width,
		output->wlr_output->height);
	wlr_scene_output_damage(output->scene_output, &whole);
	pixman_region32_fini(&whole);
	wlr_output_schedule_frame(output->wlr_output);
	return true;
}
