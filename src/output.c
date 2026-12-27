/*
 * An output: the scene's view of it, the backdrop under everything, the frame
 * and commit hooks the fixture waits on, and the timer a benchmark reads.
 */
#include "wm.h"
#include "bar.h"
#include "infobar.h"
#include "menu.h"
#include "welcome.h"

#include <stdint.h>
#include <stdlib.h>
#include <strings.h>

// All three are used before they are defined: the destroy path asks how many
// outputs draw and what happens when the last of them goes, and a size change
// re-places every output
static int outputs_active(struct wm *wm);
static void layout_place_outputs(struct wm *wm);
static void outputs_places_refresh(struct wm *wm);
static void outputs_revive_soon(struct wm *wm);

/* Takes the reading out of a slot and gives the slot back. The duration is only
 * there once the GPU has finished that frame; waiting for it here, inside the
 * benchmark, is what turns "the GPU was still running" into a sample instead of
 * a gap. Bounded, because a frame whose timestamps never arrive (its pass was
 * never submitted) must not hang the compositor - the same bound the renderer
 * uses before it destroys a timer. */
void perf_timer_release(struct wm *wm, struct perf_timer *slot) {
	if (!slot->measuring) {
		return;
	}
	slot->measuring = false;

	if (slot->timer.render_timer == NULL &&
			slot->timer.pre_render_duration == 0) {
		// Nothing was measured: the commit never got to create the timer
		return;
	}

	wlr_scene_timer_wait(&slot->timer, 200 * 1000 * 1000);
	int64_t duration = wlr_scene_timer_get_duration_ns(&slot->timer);
	wlr_scene_timer_finish(&slot->timer);
	slot->timer = (struct wlr_scene_timer){0};

	if (duration > 0 && wm->perf_sample_count < 4096) {
		wm->perf_samples[wm->perf_sample_count++] = duration;
	}
}

/* A commit that failed took the frame with it: no page flip was armed, so the
 * frame event that would bring the next frame never arrives, and the screen
 * keeps the last buffer — the pointer included, since it is drawn with it —
 * until something else damages the output. Input is not affected, and a
 * workspace switch repairs it because switching damages everything: that is the
 * shape of the "the screen stopped, one key brings it back" freeze. So the frame
 * is asked for here, one refresh later, and the failure is logged once a second
 * instead of at the rate the compositor draws */
/* Test-only: the commits are made to fail for the first
 * `WET_TEST_COMMIT_FAIL` milliseconds of the session, which is the only way a
 * headless run reaches the recovery below — no headless backend answers a
 * commit with EBUSY. */
static bool commit_is_made_to_fail(void) {
	static int64_t until = -1;
	if (until == 0) {
		return false;
	}
	if (until < 0) {
		const char *value = getenv("WET_TEST_COMMIT_FAIL");
		struct timespec start;
		clock_gettime(CLOCK_MONOTONIC, &start);
		until = value != NULL
			? (int64_t)start.tv_sec * 1000000000 + start.tv_nsec
				+ atoll(value) * 1000000
			: 0;
		if (until == 0) {
			return false;
		}
	}
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (int64_t)now.tv_sec * 1000000000 + now.tv_nsec < until;
}

/* The streak has gone on too long to be a frame: the page flip armed before a
 * suspend — or before the panel came back from `idle_dpms` — never completed,
 * and the kernel answers every commit on that CRTC with EBUSY until it is given
 * a fresh modeset. In the session this was found in, the screens stayed black
 * from the resume until the next DPMS pass, minutes later; the person had
 * already given up on it. So the output is taken down and brought back here:
 * the same disable and enable a DPMS pass makes, and the only thing seen to
 * clear it. */
// How long the ask waits for a frame that failed, at most: a screen that cannot
// commit is asked once a second. The streak is recovered by the restart below,
// which takes three seconds, so the ticks are enough to reach it — and the
// alternative is what the failed resume did: fifty attempts a second, each one a
// render pass and a line of the backend's own log, 3954 of them in the log kept
// from that session (TODO.md, section 7).
#define COMMIT_RETRY_MAX_MS 1000

static void output_commit_restart(struct output *output) {
	struct wm *wm = output->wm;
	struct wlr_output *wlr_output = output->wlr_output;

	wlr_log(WLR_ERROR, "wet: %s: no frame has committed for a few seconds, "
		"starting the output again", wlr_output->name);

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, false);
	if (!wlr_output_commit_state(wlr_output, &state)) {
		wlr_log(WLR_ERROR, "wet: cannot switch off the output %s",
			wlr_output->name);
	}
	wlr_output_state_finish(&state);

	output->failing_since = (struct timespec){0};
	output->retry_ms = 0;
	output_enable(wm, output);
	// The panel is back with the frame it had before it was taken down, or
	// with none: the whole screen is drawn again
	if (output->scene_output != NULL) {
		pixman_region32_t damage;
		pixman_region32_init_rect(&damage, output->box.x, output->box.y,
			(unsigned)output->box.width, (unsigned)output->box.height);
		wlr_scene_output_damage(output->scene_output, &damage);
		pixman_region32_fini(&damage);
	}
}

static void output_commit_failed(struct output *output) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	if (now.tv_sec != output->last_failure.tv_sec) {
		wlr_log(WLR_ERROR, "wet: %s: a frame did not commit, asking for the "
			"next one", output->wlr_output->name);
	}
	output->last_failure = now;

	// A panel that is dark on purpose (`idle_dpms`, `monitor off`) is not a
	// frame that failed, and starting it again would be this compositor
	// fighting the answer the person gave
	if (!output->wlr_output->enabled || output->idle_dark) {
		return;
	}
	if (output->failing_since.tv_sec == 0) {
		output->failing_since = now;
	} else if ((now.tv_sec - output->failing_since.tv_sec) * 1000 +
			(now.tv_nsec - output->failing_since.tv_nsec) / 1000000 >= 3000) {
		output_commit_restart(output);
		return;
	}

	// The first frame after a failure is asked for at once — one page flip that
	// missed is one frame, and the slot waits the same 16 ms it always did. A
	// streak doubles the wait instead: a screen that will not commit is not
	// helped by asking it faster, and each ask costs a pass and a backend error
	if (output->retry_ms == 0) {
		output->retry_ms = 16;
	} else if (output->retry_ms < COMMIT_RETRY_MAX_MS) {
		output->retry_ms = output->retry_ms * 2 > COMMIT_RETRY_MAX_MS
			? COMMIT_RETRY_MAX_MS : output->retry_ms * 2;
	}
	if (output->retry != NULL) {
		wlr_log(WLR_DEBUG, "wet: %s: the next frame is asked for in %d ms",
			output->wlr_output->name, output->retry_ms);
		wl_event_source_timer_update(output->retry, output->retry_ms);
	}
}

static int output_retry(void *data) {
	struct output *output = data;

	wl_event_source_timer_update(output->retry, 0);
	wlr_output_schedule_frame(output->wlr_output);
	return 0;
}

void handle_output_frame(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, frame);
	struct wm *wm = output->wm;

	TRACY_ZONE_BEGIN(frame_ctx, "wet_frame");
	TRACY_ZONE_COLOR(frame_ctx, 0xffff00);

	// An output that is switched off has no scene output: it can still have a
	// frame in flight from the commit before the switch
	if (output->scene_output == NULL) {
		TRACY_ZONE_END(frame_ctx);
		return;
	}

	// Before the commit: the parameters have to be on the slot before the pass
	// reads them, and setting them is what damages the window for this frame.
	// The answer says whether another frame is needed.
	// The lock is above everything, and anything that was raised since the last
	// frame — a window, a panel, a notification — was raised above it: the tree
	// goes back on top before the frame is built. A tree that is on top already
	// costs a comparison and damages nothing
	TRACY_ZONE_BEGIN(animations_ctx, "wet_animations");
	TRACY_ZONE_COLOR(animations_ctx, 0xff00ff);
	lock_raise(wm);
	bool animating = animation_update(wm);
	// The bar's slide runs on the same frames, and asks for the next one the
	// same way
	animating = bar_update(wm) || animating;
	// The infobar's own slide, for the bar that hides at its edge
	animating = infobar_update(wm) || animating;
	// The launcher's plate coming down, on the same frames
	animating = menu_update(wm) || animating;
	// The wobble of a dragged window, on the animation clock and the model's own
	// tick: it is the frames of its springs, not of the screen
	animating = warp_update(wm) || animating;
	// ...and the blur it paints away, which outlives the model by its own fade
	animating = warp_fade_update(wm) || animating;
	// The seam left where two windows stuck together, on the same clock
	animating = weld_update(wm) || animating;
	TRACY_ZONE_END(animations_ctx);

	// The timer of the frame this one replaces is read here: the reading is taken
	// when the slot comes round again, not on the frame after the commit that
	// filled it, because on a slow GPU the pass is still running by then. dwl
	// samples its render time the same way, so the two compositors' numbers mean
	// the same thing
	TRACY_ZONE_BEGIN(commit_ctx, "wet_commit");
	TRACY_ZONE_COLOR(commit_ctx, 0x00aaff);
	struct wlr_scene_output_state_options options = {0};
	if (wm->perf_sampling) {
		struct perf_timer *slot =
			&output->perf_timers[output->perf_next++ % PERF_TIMERS];
		perf_timer_release(wm, slot);
		options.timer = &slot->timer;
		slot->measuring = true;
	}
	if (commit_is_made_to_fail() ||
			!wlr_scene_output_commit(output->scene_output, &options)) {
		TRACY_ZONE_END(commit_ctx);
		TRACY_ZONE_END(frame_ctx);
		output_commit_failed(output);
		return;
	}
	output->failing_since = (struct timespec){0};
	output->retry_ms = 0;

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(output->scene_output, &now);
	TRACY_ZONE_END(commit_ctx);

	if (animating && !wm->animation_clock_pinned) {
		// Setting the slot damaged the window, but this commit consumed that
		// damage: without asking for the next frame the animation would stop
		// at the frame it started on. A pinned clock changes nothing between
		// frames, so a scenario drives those frames itself.
		wlr_output_schedule_frame(output->wlr_output);
	}
	TRACY_ZONE_END(frame_ctx);
}

/*
 * The pixels of a rendered frame, or of the part of it a `shot window` asked
 * for, as three bytes per pixel with the top row first. The readback format is
 * not the same on both renderers (GLES2 reports what it read, Vulkan the
 * texture's own), so the bytes are taken in the order the format names rather
 * than in the order one renderer happens to produce them. A `box` of zeros is
 * the whole buffer.
 */
static unsigned char *read_pixels(struct wlr_renderer *renderer,
		struct wlr_buffer *buffer, struct wlr_box box, int *out_width,
		int *out_height) {
	struct wlr_texture *texture = wlr_texture_from_buffer(renderer, buffer);
	if (texture == NULL) {
		return NULL;
	}

	struct wlr_box src = box;
	if (wlr_box_empty(&src)) {
		src = (struct wlr_box){0, 0, (int)texture->width,
			(int)texture->height};
	}
	int width = src.width;
	int height = src.height;
	if (width <= 0 || height <= 0) {
		wlr_texture_destroy(texture);
		return NULL;
	}

	uint32_t format = wlr_texture_preferred_read_format(texture);
	size_t bpp = (format == DRM_FORMAT_BGR888 || format == DRM_FORMAT_RGB888)
		? 3 : 4;
	size_t stride = (size_t)width * bpp;
	unsigned char *data = calloc(1, stride * (size_t)height);
	unsigned char *rgb = calloc(1, (size_t)width * (size_t)height * 3);
	if (data == NULL || rgb == NULL) {
		free(data);
		free(rgb);
		wlr_texture_destroy(texture);
		return NULL;
	}

	bool read = wlr_texture_read_pixels(texture,
		&(struct wlr_texture_read_pixels_options) {
			.data = data,
			.format = format,
			.stride = stride,
			.src_box = src,
		});
	wlr_texture_destroy(texture);
	if (!read) {
		free(data);
		free(rgb);
		return NULL;
	}

	for (int y = 0; y < height; y++) {
		for (int x = 0; x < width; x++) {
			unsigned char *px = data + stride * (size_t)y + (size_t)x * bpp;
			unsigned char *out = rgb
				+ ((size_t)y * (size_t)width + (size_t)x) * 3;
			switch (format) {
			case DRM_FORMAT_XRGB8888:
			case DRM_FORMAT_ARGB8888:
			case DRM_FORMAT_BGR888:
				out[0] = px[2];
				out[1] = px[1];
				out[2] = px[0];
				break;
			default:
				out[0] = px[0];
				out[1] = px[1];
				out[2] = px[2];
				break;
			}
		}
	}
	free(data);
	*out_width = width;
	*out_height = height;
	return rgb;
}

/* PPM (P6): dependency-free, and what the scenarios read without a decoder. */
static bool write_ppm(const char *path, int width, int height,
		const unsigned char *rgb) {
	FILE *file = fopen(path, "wb");
	if (file == NULL) {
		wlr_log_errno(WLR_ERROR, "cannot write %s", path);
		return false;
	}
	fprintf(file, "P6\n%d %d\n255\n", width, height);
	bool written = fwrite(rgb, 1, (size_t)width * (size_t)height * 3, file)
		== (size_t)width * (size_t)height * 3;
	if (fclose(file) != 0) {
		written = false;
	}
	if (!written) {
		wlr_log_errno(WLR_ERROR, "%s: the picture was not written", path);
	}
	return written;
}

/* The extension names the format: what a screenshot is, and what a scenario
 * asks for. Anything but `.png` is a PPM, so a test that wants to read the
 * pixels needs no decoder. */
bool write_capture(struct wlr_renderer *renderer, struct wlr_buffer *buffer,
		struct wlr_box box, const char *path) {
	int width = 0, height = 0;
	unsigned char *rgb = read_pixels(renderer, buffer, box, &width, &height);
	if (rgb == NULL) {
		return false;
	}

	bool png = false;
	size_t length = strlen(path);
	if (length >= 4) {
		png = strcasecmp(path + length - 4, ".png") == 0;
	}
	// Written beside the name and renamed onto it: a screenshot is a file a
	// script globs for, and one that appears only when it is whole is a file that
	// a reader cannot catch half-written. The name is the instant it was taken
	// (`shot-<stamp>-screen.png`), so the file showing up *is* the signal that it
	// is there — and a glob that finds it has found all of it
	char partial[PATH_MAX];
	snprintf(partial, sizeof(partial), "%s.tmp", path);
	bool written = png ? background_png_write(partial, width, height, rgb)
		: write_ppm(partial, width, height, rgb);
	free(rgb);
	if (!written) {
		unlink(partial);
		return false;
	}
	if (rename(partial, path) != 0) {
		wlr_log_errno(WLR_ERROR, "%s: the picture could not be moved into "
			"place", path);
		unlink(partial);
		return false;
	}
	return true;
}

/* The output is not the size it was placed for: `add_auto` gave it a place when
 * it arrived, and that place was computed from the box it had then. A panel that
 * comes up at a fallback mode and is set to its own resolution afterwards, or a
 * cable that comes back from sleep at another size, would otherwise end up drawn
 * under its neighbour — which is what makes windows land on the wrong screen and
 * the pointer stop agreeing with them. The place is recomputed here, and the
 * parts of the scene cut to the old box are made again. */
static void output_place(struct wm *wm, struct output *output) {
	// The order gives every output its place again, so an output that grew
	// pushes the ones after it instead of being drawn on top of them
	layout_place_outputs(wm);
	wlr_output_layout_get_box(wm->output_layout, output->wlr_output,
		&output->box);

	// The usable area was the old box minus whatever a panel reserved, and the
	// output that grew pushed the ones after it: the places are made again for
	// every screen that is drawing
	outputs_places_refresh(wm);
	arrange(wm);
}

/* The answer to "settle" and to "dump_framebuffer": the frame they were waiting
 * for has been committed, so everything the harness did before is on screen. */
void handle_output_commit(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, commit);
	struct wm *wm = output->wm;
	struct wlr_output_event_commit *event = data;

	// Every commit passes through here, so the size is read rather than the
	// event's state: a mode is not the only way an output grows
	struct wlr_box box;
	wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &box);
	if (box.width > 0 && box.height > 0 && !wlr_box_equal(&box, &output->box)
			&& !wm->shutting_down) {
		output_place(wm, output);
	}
	// What a client can see of an output changed: a mode, a scale, a transform,
	// or the screen being enabled or switched off. Every other commit is a frame
	// and says nothing new to `wlr-randr`
	if (event->state != NULL && (event->state->committed
			& (WLR_OUTPUT_STATE_MODE
			| WLR_OUTPUT_STATE_SCALE | WLR_OUTPUT_STATE_TRANSFORM
			| WLR_OUTPUT_STATE_ENABLED
			| WLR_OUTPUT_STATE_ADAPTIVE_SYNC_ENABLED)) != 0) {
		output_management_publish(wm);
	}

	bool settling = wm->settle_pending && output->wlr_output == wm->settle_output;
	bool dumping = wm->dump_pending && output->wlr_output == wm->dump_output;
	bool timing = wm->perf_pending && output->wlr_output == wm->perf_output;
	if (!settling && !dumping && !timing) {
		return;
	}
	if (event->state == NULL ||
			!(event->state->committed & WLR_OUTPUT_STATE_BUFFER)) {
		return;
	}

	if (dumping) {
		wm->dump_pending = false;
		wm->dump_output = NULL;
		struct wlr_box box = wm->dump_box;
		wm->dump_box = (struct wlr_box){0};
		// The buffer of a commit is still valid here: wlroots unlocks it after
		// the event
		bool written = write_capture(output->wlr_output->renderer,
			event->state->buffer, box, wm->dump_path);
		if (written) {
			wlr_log(WLR_INFO, "wet: shot written to %s", wm->dump_path);
		} else {
			wlr_log(WLR_ERROR, "wet: cannot write the shot to %s",
				wm->dump_path);
		}
		// A binding has nobody to answer: the log line above is its answer
		if (wm->dump_command[0] != '\0') {
			if (written) {
				control_reply_ok(wm->control, wm->dump_command);
			} else {
				control_reply_err(wm->control, wm->dump_command,
					"readback failed");
			}
			control_reply_send(wm->control);
		}
	}

	if (settling) {
		wm->settle_pending = false;
		wm->settle_output = NULL;
		control_reply_ok(wm->control, "settle");
		control_reply_send(wm->control);
	}

	if (timing) {
		wm->perf_pending = false;
		wm->perf_output = NULL;
		control_reply_ok(wm->control, "perf_frame");
		control_reply_send(wm->control);
	}
}

void handle_output_destroy(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, destroy);
	struct wm *wm = output->wm;
	if (output->wm->settle_output == output->wlr_output) {
		output->wm->settle_pending = false;
		output->wm->settle_output = NULL;
	}
	if (output->wm->dump_output == output->wlr_output) {
		// The frame that would have answered it is not coming
		output->wm->dump_pending = false;
		output->wm->dump_output = NULL;
	}
	if (output->background != NULL) {
		// A backdrop is sized for one output's box; it goes with it
		wlr_scene_node_destroy(output->background);
		output->background = NULL;
	}
	// The scene output is what told the windows' surfaces that they are on this
	// output, and it is where they stop being on it: an output left in the scene
	// keeps a listener on a wlr_output that is being freed, which the rest of the
	// scene asserts against. dwl destroys it in cleanupmon() for the same reason
	if (output->scene_output != NULL) {
		wlr_scene_output_destroy(output->scene_output);
	}
	if (output->background_tree != NULL) {
		wlr_scene_node_destroy(&output->background_tree->node);
	}
	if (output->vignette_tree != NULL) {
		wlr_scene_node_destroy(&output->vignette_tree->node);
	}
	// The bar and the infobar are trees of their own, not children of the
	// background, and a screen that is destroyed — a cable out, a resume that
	// makes the DRM backend build its outputs again — leaves them in the scene
	// at the place and with the content they had. The next screen draws its own
	// over them: two plates at two widths, and a clock frozen at the time the
	// panel went away
	bar_output_remove(output);
	infobar_output_remove(output);
	notify_output_gone(wm, output);
	welcome_output_gone(wm, output);
	wl_list_remove(&output->request_state.link);
	if (output->retry != NULL) {
		wl_event_source_remove(output->retry);
		output->retry = NULL;
	}
	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->commit.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->link);
	free(output);

	if (wm->shutting_down) {
		return;
	}
	// Whatever is left closes the gap, so the desktop still starts at 0,0,
	// and its bars are placed again for the box it now has: a plate centred on
	// the box it had before the screen went away would hang off the edge
	layout_place_outputs(wm);
	outputs_places_refresh(wm);
	output_management_publish(wm);
	// The screen that went away might have been the only one drawing: a panel
	// that is still here and was switched off comes back, or the session is left
	// with windows nothing can show
	if (outputs_active(wm) == 0) {
		outputs_revive_soon(wm);
	}
	// The windows it had come back to the ones that are left: `output_of_client`
	// no longer has an output to answer for a window that was on this one, so an
	// arrange is what gives them their place again
	if (!wl_list_empty(&wm->outputs)) {
		arrange(wm);
	}
	// A screen that is gone is a line that goes too, and a session with no
	// output has no arrange to write it
	runtime_changed(wm);
}

/* A new backdrop for every output. The old nodes go first, so the scene damages
 * what they covered — a blur sees the change as it sees any other backdrop
 * change, and a cached blur that does not refresh here is the finding, not
 * something to paper over by invalidating the cache from here. The pixels are
 * freed once, after the nodes that sampled them are gone: an image is shared by
 * every output, the nodes are what reference it. */
void background_apply(struct wm *wm, struct background *next) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->background != NULL) {
			wlr_scene_node_destroy(output->background);
			output->background = NULL;
		}
	}
	background_fini(&wm->background);
	wm->background = *next;
	*next = (struct background){0};
	wm->background_set = true;

	wl_list_for_each(output, &wm->outputs, link) {
		// A switched-off output has no place in the layout and nothing drawn on
		// it: it gets its backdrop when it comes back, from output_attach()
		if (output->off || output->background_tree == NULL) {
			continue;
		}
		{
			struct wlr_box box;
			wlr_output_layout_get_box(wm->output_layout, output->wlr_output,
				&box);
			output->background = background_create(&wm->background,
				output->background_tree, &box);
		}
	}
	mark_blur_caches_dirty(wm);
	// The backdrop is one `background =` line, and the channel can change it
	runtime_changed(wm);
}

/* How many outputs are drawing: a switched-off one is not one of them, and that
 * count is what keeps the last screen from being switched off. */
static int outputs_active(struct wm *wm) {
	struct output *output;
	int count = 0;
	wl_list_for_each(output, &wm->outputs, link) {
		if (!output->off) {
			count++;
		}
	}
	return count;
}

/* How many outputs are drawing, not counting this one: what a screen that is
 * about to be switched off would leave behind. */
static int outputs_active_other(struct wm *wm, const struct output *self) {
	struct output *output;
	int count = 0;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output != self && !output->off) {
			count++;
		}
	}
	return count;
}

struct output *first_output(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (!output->off) {
			return output;
		}
	}
	return NULL;
}

bool monitor_off_named(struct wm *wm, const char *name) {
	return monitor_names_has(&wm->monitors_off, name);
}

void monitor_off_name_set(struct wm *wm, const char *name, bool off) {
	monitor_names_set(&wm->monitors_off, name, off);
}

/* Where the outputs are, in the order they appeared: the oldest at 0,0 and each
 * one after it to the right of the one before. dwl gives its monitors their boxes
 * the same way, out of its own list, and this is a list too — but the reason it is
 * here and not `wlr_output_layout_add_auto()` is that the layout moves the auto
 * outputs around whenever another one is placed by hand: a panel coming back from
 * `monitor off` is placed by hand, and the layout answered that by moving the
 * screen it came back beside to x=1440. Placed here, no output is ever moved by
 * the layout behind the WM's back, and a panel that was switched off comes back in
 * its own place because it is still where it belongs in the order. */
/* A window, the screen it is on and the box that screen had before it moved. */
struct window_place {
	struct client *client;
	struct output *output;
	struct wlr_box box;
};

static void layout_place_outputs(struct wm *wm) {
	// A window's output is the screen under its corner, so a window left where
	// it is while its screen moves changes screens instead: a panel coming back
	// at 0,0 pushes the one that was drawing to the right and takes every
	// window of it. Each window is remembered with the box its screen had, and
	// moved by the difference once the places are new.
	struct wl_array places;
	wl_array_init(&places);
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (client->group == NULL || !client->mapped) {
			continue;
		}
		struct output *on = output_of_client(wm, client);
		if (on == NULL || on->off) {
			continue;
		}
		struct window_place *place = wl_array_add(&places, sizeof(*place));
		place->client = client;
		place->output = on;
		wlr_output_layout_get_box(wm->output_layout, on->wlr_output,
			&place->box);
	}

	struct output *output;
	int x = 0;
	// The list is newest first, so the walk goes backwards and the first screen
	// ends up leftmost
	wl_list_for_each_reverse(output, &wm->outputs, link) {
		if (output->off) {
			continue;
		}
		struct wlr_box box;
		// A screen a client placed keeps that place, and the order carries on
		// from its right edge: `--pos` is the one thing the protocol can say
		// that this model did not have
		wlr_output_layout_add(wm->output_layout, output->wlr_output,
			output->placed ? output->placed_x : x,
			output->placed ? output->placed_y : 0);
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &box);
		// The box is the WM's record of the place, and the arrange that follows
		// hands out tiles from it: a screen that moved and kept the old box has
		// its windows laid out where it used to be
		output->box = box;
		// The order carries on from the right edge of the screen before
		x = box.x + box.width;
	}

	// The places are new: the windows go with the screens they are on.
	// `client_set_position()` is the one place the scene moves a window, so the
	// popups, X11 and the box a float keeps follow; the arrange that comes after
	// hands the tiled ones their tiles again.
	struct window_place *place;
	wl_array_for_each(place, &places) {
		struct wlr_box now;
		wlr_output_layout_get_box(wm->output_layout,
			place->output->wlr_output, &now);
		int dx = now.x - place->box.x;
		int dy = now.y - place->box.y;
		if (dx == 0 && dy == 0) {
			continue;
		}
		client_set_position(place->client,
			place->client->group->node.x + dx,
			place->client->group->node.y + dy);
	}
	wl_array_release(&places);
}

/* The places are new — a screen came back, one went away, another grew — and
 * everything that was cut to a screen's old box is made again for the new one:
 * the area its panels leave (the layouts hand out tiles from it), the backdrop
 * and the bar. Without this a screen that moved keeps laying its windows out
 * where it used to be, which on the screen that stayed was off the screen. */
static void outputs_places_refresh(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->off) {
			continue;
		}
		if (output->bar_tree == NULL) {
			bar_output_add(wm, output);
		}
		if (output->infobar_tree == NULL) {
			infobar_output_add(wm, output);
		}
		arrange_layers(wm, output->wlr_output);
		output_effects_resized(wm, output);
		bar_output_place(wm, output);
		infobar_output_place(wm, output);
	}
	notify_error_refresh(wm);
	welcome_refresh(wm);
}

/* The vignette of one screen: a fullscreen rect above the windows, with the
 * falloff of the wlrain fx (see fx_vignette). It is one draw and no pass: the
 * rect's colour is black, and the effect turns its alpha into the falloff, so
 * the centre is untouched and the corners are where the darkening is. 0 strength
 * disables the node entirely, which is the frame without the line.
 *
 * The order is the point: raised above the windows, and then put under the bars
 * and the lock so that their plates stay as bright as they were drawn. Both
 * passes that reorder the scene say it — arrange() at its end and restack(),
 * which a window mapping, closing or taking the focus runs — because whichever
 * of the two runs last is the one the frame is drawn with.
 *
 * It takes no pointer events: a picture over the whole screen is not a thing to
 * click on, and a scene rect is a hit-test target by default (that was the bug:
 * after a workspace switch every point on the screen was the vignette, so no
 * window under it got hover or a click until a restack put it back below them). */
static void vignette_place(struct wm *wm, struct output *output) {
	if (output->vignette == NULL) {
		return;
	}
	wlr_scene_node_raise_to_top(&output->vignette_tree->node);
	// Under the lowest plate there is, which is the launcher's bar: restack()
	// raises the bar first and the infobar over it, and the lock over all
	struct wlr_scene_node *plate = output->bar_tree != NULL
		? &output->bar_tree->node
		: (output->infobar_tree != NULL ? &output->infobar_tree->node : NULL);
	if (plate != NULL) {
		wlr_scene_node_place_below(&output->vignette_tree->node, plate);
	} else if (lock_tree(wm) != NULL) {
		wlr_scene_node_place_below(&output->vignette_tree->node,
			&lock_tree(wm)->node);
	}
}

/* The vignette goes back over the windows after anything that raised them: a
 * restack, which a window mapping, closing or taking the focus runs. Without it
 * the order depends on which pass ran last, and the effect is there in one and
 * gone in the other. */
void vignette_raise(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		vignette_place(wm, output);
	}
}

void vignette_output_update(struct wm *wm, struct output *output) {
	struct wlr_box box = output->box;
	if (output->vignette_tree == NULL) {
		return;
	}
	if (!(wm->vignette.strength > 0.0f) || box.width <= 0 || box.height <= 0) {
		if (output->vignette != NULL) {
			wlr_scene_node_set_enabled(&output->vignette->node, false);
		}
		return;
	}
	if (output->vignette == NULL) {
		output->vignette = wlr_scene_rect_create(output->vignette_tree,
			box.width, box.height, (float[4]) { 0.0f, 0.0f, 0.0f, 1.0f });
		if (output->vignette == NULL) {
			return;
		}
		// Drawn over everything, heard by nothing: it is the screen's picture
		wlr_scene_node_set_accepts_input(&output->vignette->node, false);
	}
	wlr_scene_rect_set_size(output->vignette, box.width, box.height);
	wlr_scene_node_set_position(&output->vignette->node, box.x, box.y);
	wlr_scene_rect_set_vignette(output->vignette, wm->vignette);
	wlr_scene_node_set_enabled(&output->vignette->node, true);

	vignette_place(wm, output);
}

void vignette_refresh(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		vignette_output_update(wm, output);
	}
}

/* The scene side of an output: its window onto the scene, the backdrop under it
 * and the cached blur above that. Everything here exists while the output draws
 * and goes when it is switched off; the listeners and the tree the backdrop
 * lives in stay, so coming back is this function and nothing else. */
static bool output_attach(struct wm *wm, struct output *output) {
	struct wlr_output *wlr_output = output->wlr_output;
	// In the layout before the scene, because a scene output is attached to a
	// layout output and not to a wlr_output
	struct wlr_output_layout_output *layout_output =
		wlr_output_layout_add(wm->output_layout, wlr_output, 0, 0);
	if (layout_output == NULL) {
		return false;
	}
	layout_place_outputs(wm);

	// The scene output is what tells the windows' surfaces that they are on this
	// output, so it is created with the place and not before it
	output->scene_output = wlr_scene_output_create(wm->scene, wlr_output);
	if (output->scene_output == NULL) {
		wlr_output_layout_remove(wm->output_layout, wlr_output);
		return false;
	}
	wlr_scene_output_layout_add_output(wm->scene_layout, layout_output,
		output->scene_output);

	wlr_output_layout_get_box(wm->output_layout, wlr_output, &output->box);
	vignette_output_update(wm, output);
	// A connector that comes back has no mode yet, so its box is 0x0: there is no
	// backdrop to draw into one, and the frame that sets the mode calls this
	// again through output_place(). A node made here would be one the next frame
	// replaces anyway
	if (wm->background_set && output->background_tree != NULL
			&& output->box.width > 0 && output->box.height > 0) {
		output->background = background_create(&wm->background,
			output->background_tree, &output->box);
	}
	if (wm->blur_cache) {
		output->blur_cache = wlr_scene_optimized_blur_create(&wm->scene->tree,
			output->box.width, output->box.height);
		if (output->blur_cache != NULL) {
			wlr_scene_node_set_position(&output->blur_cache->node,
				output->box.x, output->box.y);
		}
	}
	// The launcher bar draws on every screen that is on, and a screen that
	// arrives later finds the entries already resolved; the infobar is the
	// same rule, of its own plate
	bar_output_add(wm, output);
	infobar_output_add(wm, output);
	// A session with no config file at all says so once, on the first screen
	// that is ready to draw it: a person looking at a session that does
	// nothing has no other way to find out why (src/welcome.c)
	welcome_show(wm);
	return true;
}

/* The other direction. Out of the layout first: the part of the desktop that is
 * not there is a part the pointer cannot enter and the windows cannot be put on.
 * The scene output follows, so the surfaces are told they left it, and then the
 * nodes cut to its box. */
static void output_detach(struct wm *wm, struct output *output) {
	wlr_output_layout_remove(wm->output_layout, output->wlr_output);
	if (output->background != NULL) {
		wlr_scene_node_destroy(output->background);
		output->background = NULL;
	}
	bar_output_remove(output);
	infobar_output_remove(output);
	notify_output_gone(wm, output);
	welcome_output_gone(wm, output);
	if (output->blur_cache != NULL) {
		wlr_scene_node_destroy(&output->blur_cache->node);
		output->blur_cache = NULL;
	}
	if (output->scene_output != NULL) {
		wlr_scene_output_destroy(output->scene_output);
		output->scene_output = NULL;
	}
	output->usable = (struct wlr_box){0};
	output->box = (struct wlr_box){0};
}

/* What a screen says about itself, for the `monitor` lines that name one that way:
 * wlroots' description when the backend publishes one (every backend here does),
 * else the make, the model and the serial joined. */
static void output_description(struct wlr_output *wlr_output, char *buffer,
		size_t size) {
	monitor_description_format(buffer, size, wlr_output->description,
		wlr_output->make, wlr_output->model, wlr_output->serial);
}

/* A headless output starts disabled, and a disabled output never asks for a
 * frame: enabling it is what makes the scene render at all. The same commit
 * brings a panel back from `monitor off`, which is why it is one function. */
void output_enable(struct wm *wm, struct output *output) {
	struct wlr_output *wlr_output = output->wlr_output;
	// A screen draws from here on: a grace that was waiting to light a panel
	// for a session with none has nothing left to do. This is the one place a
	// panel is turned on, so it is where the wait ends — the cable's blip and
	// the screen that came back look the same from here
	if (wm->revive_timer != NULL) {
		wl_event_source_timer_update(wm->revive_timer, 0);
	}
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);
	// A panel that came back on a cable is a new output with no mode at all, and
	// wlroots will not enable one: it answers "Tried to enable an output with a
	// zero mode" and the commit fails, which on a hotplug is a screen that stays
	// black while the compositor believes it did what it was asked. A hotplug
	// asks for a modeset and nothing else, so the mode is chosen here — the
	// preferred one, which is the answer dwl gives a monitor nobody configured.
	// An output that already has a mode (a panel coming back from `monitor off`,
	// which keeps its current mode through the DPMS commit) keeps it.
	// The file's word for this screen comes first: a mode line is what the
	// person asked for, and it outranks both "keep what it has" and "the
	// preferred one". A screen with no line is the answer below
	char description[MONITOR_DESCRIPTION_MAX];
	output_description(wlr_output, description, sizeof(description));
	const struct monitor_rule *rule = monitor_rules_find(
		&wm->config.monitor_rules, wlr_output->name, description);
	if (rule != NULL && rule->placed) {
		// The file's place: the same one a client's `--pos` sets, so the order
		// places the other screens around it instead of moving it. Set before the
		// commit, because the frame that sets the mode is what places the screens
		output->placed = true;
		output->placed_x = rule->x;
		output->placed_y = rule->y;
	}
	if (rule != NULL) {
		// A size that is one of the panel's own modes keeps that mode's refresh
		// rate, which is the number the panel knows and a config line does not;
		// anything else is a custom mode, with the rate the file asked for or
		// the 60 Hz fallback every other custom mode here uses
		struct wlr_output_mode *own = NULL;
		if (rule->refresh == 0) {
			struct wlr_output_mode *candidate;
			wl_list_for_each(candidate, &wlr_output->modes, link) {
				if (candidate->width == rule->width
						&& candidate->height == rule->height) {
					own = candidate;
					break;
				}
			}
		}
		if (own != NULL) {
			wlr_output_state_set_mode(&state, own);
		} else if (rule->width > 0) {
			wlr_output_state_set_custom_mode(&state, rule->width,
				rule->height, rule->refresh > 0
					? rule->refresh : MONITOR_CUSTOM_REFRESH);
		} else {
			// A line with only a scale or a transform: the mode is whatever
			// this screen comes with, which is the answer above
			switch (monitor_mode_for(wlr_output->current_mode != NULL,
					wlr_output->width, wlr_output->height,
					wlr_output->refresh)) {
			case MONITOR_MODE_PREFERRED: {
				struct wlr_output_mode *preferred =
					wlr_output_preferred_mode(wlr_output);
				if (preferred != NULL) {
					wlr_output_state_set_mode(&state, preferred);
				}
				break;
			}
			case MONITOR_MODE_CUSTOM:
				wlr_output_state_set_custom_mode(&state, wlr_output->width,
					wlr_output->height, MONITOR_CUSTOM_REFRESH);
				break;
			case MONITOR_MODE_KEEP:
				break;
			}
		}
		// The line is the whole answer for the screen it names: what it does
		// not say is 1 and `normal`, which is what a screen nobody touched has,
		// so a reload and a restart agree
		wlr_output_state_set_scale(&state,
			(float)(rule->scale > 0 ? rule->scale : 1));
		wlr_output_state_set_transform(&state, rule->transform >= 0
			? (enum wl_output_transform)rule->transform
			: WL_OUTPUT_TRANSFORM_NORMAL);
	}
	if (rule == NULL) switch (monitor_mode_for(wlr_output->current_mode != NULL,
			wlr_output->width, wlr_output->height, wlr_output->refresh)) {
	case MONITOR_MODE_PREFERRED: {
		struct wlr_output_mode *mode = wlr_output_preferred_mode(wlr_output);
		if (mode != NULL) {
			wlr_output_state_set_mode(&state, mode);
		}
		break;
	}
	case MONITOR_MODE_CUSTOM:
		wlr_output_state_set_custom_mode(&state, wlr_output->width,
			wlr_output->height, MONITOR_CUSTOM_REFRESH);
		break;
	case MONITOR_MODE_KEEP:
		break;
	}
	// A mode with no refresh rate is a mode a client cannot turn into a frame
	// interval: GTK4 computes a second in picoseconds over the refresh rate in
	// mHz and, handed a zero, dies on the division (SIGFPE, which is how ghostty
	// went away right after mapping). A nested output takes its mode from the
	// compositor above and that one may well report no refresh at all, so the
	// rate is set here rather than trusted from it — 60 Hz is wlroots' own
	// fallback, and clients see a mode they can use.
	if (!wlr_output_commit_state(wlr_output, &state)) {
		wlr_log(WLR_ERROR, "wet: cannot enable the output %s",
			wlr_output->name);
		if (wm->wm_mode) {
			// The one thing that fails here on a real panel and is not a mode
			// problem: an atomic commit from a process that is not the DRM
			// master, which is EACCES behind wlroots' `Swapchain ... failed
			// test`. Worth naming, because the compositor looks like it cannot
			// modeset when the card is simply held by a console on the VT.
			wlr_log(WLR_ERROR, "wet: if the log says `Atomic commit "
				"failed: Permission denied`, another process holds the "
				"card (a console on this VT, or another compositor): "
				"`fuser -v /dev/dri/card*` says who");
		}
	}
	wlr_output_state_finish(&state);
	// A place is not a mode: a screen that comes back at the size it had commits
	// nothing that changes its box, so the frame that would have placed it never
	// arrives and the file's `pos` has to be applied here
	if (rule != NULL && rule->placed && output->scene_output != NULL) {
		output_place(wm, output);
	}
}

bool output_set_off(struct wm *wm, struct output *output, bool off) {
	if (output->off == off) {
		return true;
	}
	if (off) {
		if (monitor_off_refused(outputs_active(wm))) {
			wlr_log(WLR_INFO, "wet: %s stays on: it is the only screen",
				output->wlr_output->name);
			return false;
		}
		output->off = true;
		output_detach(wm, output);
		// The screens that are left close the gap the dark one leaves, so the
		// desktop still starts at 0,0
		layout_place_outputs(wm);

		// The panel goes dark here: on DRM this is the DPMS commit, and on the
		// fixture it is the same commit an unplug would make
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		wlr_output_state_set_enabled(&state, false);
		if (!wlr_output_commit_state(output->wlr_output, &state)) {
			wlr_log(WLR_ERROR, "wet: cannot switch off the output %s",
				output->wlr_output->name);
		}
		wlr_output_state_finish(&state);

		// The gap the dark one left is closed: the screens that are left have a
		// new place, and the tiles below are handed out from it
		outputs_places_refresh(wm);
		// Its windows are somebody else's now: `output_of_client` no longer
		// finds this output in the layout, and an arrange puts them back
		arrange(wm);
		return true;
	}

	output->off = false;
	if (!output_attach(wm, output)) {
		output->off = true;
		wlr_log(WLR_ERROR, "wet: cannot bring the output %s back",
			output->wlr_output->name);
		return false;
	}
	output_enable(wm, output);
	outputs_places_refresh(wm);
	arrange(wm);
	return true;
}

/* The file's mode lines, for the screens that are drawing. Called at startup and
 * on `reload`: a line that the screen already is is not committed again, so a
 * reload does not modeset every panel to say the same thing. */
void monitors_mode_apply(struct wm *wm) {
	struct output *output;

	wl_list_for_each(output, &wm->outputs, link) {
		if (output->off) {
			continue;
		}
		char description[MONITOR_DESCRIPTION_MAX];
		output_description(output->wlr_output, description, sizeof(description));
		const struct monitor_rule *rule = monitor_rules_find(
			&wm->config.monitor_rules, output->wlr_output->name, description);
		if (rule == NULL) {
			continue;
		}
		struct wlr_output *wlr_output = output->wlr_output;
		bool same = (rule->width == 0
				|| (wlr_output->width == rule->width
				&& wlr_output->height == rule->height
				&& (rule->refresh <= 0
					|| wlr_output->refresh == rule->refresh)))
			&& wlr_output->scale == (float)(rule->scale > 0 ? rule->scale : 1)
			&& (int)wlr_output->transform == (rule->transform >= 0
				? rule->transform : WL_OUTPUT_TRANSFORM_NORMAL);
		if (same) {
			continue;
		}
		output_enable(wm, output);
	}
}

void monitors_place_apply(struct wm *wm) {
	struct output *output;
	bool moved = false;

	wl_list_for_each(output, &wm->outputs, link) {
		if (output->off) {
			continue;
		}
		char description[MONITOR_DESCRIPTION_MAX];
		output_description(output->wlr_output, description, sizeof(description));
		const struct monitor_rule *rule = monitor_rules_find(
			&wm->config.monitor_rules, output->wlr_output->name, description);
		if (rule == NULL || !rule->placed) {
			continue;
		}
		if (output->placed && output->placed_x == rule->x
				&& output->placed_y == rule->y) {
			continue;
		}
		output->placed = true;
		output->placed_x = rule->x;
		output->placed_y = rule->y;
		moved = true;
	}
	if (!moved) {
		return;
	}
	// Every screen's box, backdrop and layers, and then the windows: a place is
	// part of the layout, and a layout that moved is a layout to arrange
	wl_list_for_each(output, &wm->outputs, link) {
		if (!output->off) {
			output_place(wm, output);
		}
	}
}

void monitors_off_apply(struct wm *wm) {
	for (int i = 0; i < wm->monitors_off.count; i++) {
		struct output *output;
		wl_list_for_each(output, &wm->outputs, link) {
			if (strcmp(output->wlr_output->name,
					wm->monitors_off.names[i]) != 0 || output->off) {
				continue;
			}
			// Refused for the screen that would leave the session blind
			output_set_off(wm, output, true);
			break;
		}
	}
}

// How long a session with nothing drawing waits before it lights a panel the
// file keeps off. The case this is for is in the owner's log: the dock's cable
// loses contact for 0.4-2 s, the one screen that draws leaves the list, and the
// panel that was told to stay out is woken with a whole modeset — for the
// length of the blip. A second is longer than a bump and shorter than anyone
// would wait for a screen
#define OUTPUT_REVIVE_GRACE_MS 1000

static int output_revive_expire(void *data) {
	struct wm *wm = data;

	wl_event_source_timer_update(wm->revive_timer, 0);
	outputs_revive(wm);
	return 0;
}

/* The session has just lost the screen that was drawing: the panel that is off
 * is asked for in a moment, not on this frame. `remove_output` in the test's
 * channel and a cable are the same thing here, so the wait is what tells a
 * blip from a screen that is gone. */
static void outputs_revive_soon(struct wm *wm) {
	if (wm->idle_dark) {
		return;
	}
	if (wm->revive_timer == NULL) {
		wm->revive_timer = wl_event_loop_add_timer(
			wl_display_get_event_loop(wm->display), output_revive_expire, wm);
		if (wm->revive_timer == NULL) {
			// No timer is no grace: the session is better off with a screen
			outputs_revive(wm);
			return;
		}
	}
	wl_event_source_timer_update(wm->revive_timer, OUTPUT_REVIVE_GRACE_MS);
}

/* Nothing is drawing and there is a panel that was switched off: it comes back.
 * A session with no screen is a session with no windows, and a person who turned
 * a panel off to save power did not ask for a compositor that cannot show
 * anything. The name stays in the list, so the config still says what it says
 * and the panel goes dark again as soon as another screen is there.
 *
 * A dark session (`idle_dpms`) is not this: the person left the machine, the
 * screens went out, and a panel brought back here would light the room with
 * nobody asking. The log of the session this was found in has it — the dock's
 * cable blipped 12 s into the dark, `eDP-1` came back and stayed lit for a
 * second and a half before its own `off` line put it out again. So the dark
 * keeps them all out, and the wake asks again: by then the session is meant to
 * draw, and a screen that was taken down in the meantime has to come back. */
void outputs_revive(struct wm *wm) {
	struct output *output;
	if (wm->idle_dark) {
		return;
	}
	if (!monitor_should_revive(outputs_active(wm),
			wm->monitors_off.count > 0)) {
		return;
	}
	wl_list_for_each(output, &wm->outputs, link) {
		if (!output->off) {
			continue;
		}
		wlr_log(WLR_INFO, "wet: %s comes back: nothing else is drawing",
			output->wlr_output->name);
		output_set_off(wm, output, false);
		return;
	}
}

/* The session asks for the panel back — after a VT switch, or a resume. An
 * output that was switched off by name stays off: the person said so, and this
 * is the session talking, not them. dwl keeps the outputs clients turned off for
 * the same reason, and its `requestmonstate()` is the same commit. */
static void handle_output_request_state(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, request_state);
	struct wlr_output_event_request_state *event = data;

	if (!output->off) {
		wlr_output_commit_state(output->wlr_output, event->state);
		return;
	}
	if (!event->state->enabled) {
		return;
	}
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, false);
	wlr_output_commit_state(output->wlr_output, &state);
	wlr_output_state_finish(&state);
}

/* Every new screen is a head a client is told about, in the place the order
 * gives it. */
void add_output(struct wm *wm, struct wlr_output *wlr_output) {
	struct output *output = calloc(1, sizeof(*output));
	if (output == NULL) {
		return;
	}
	wlr_output_init_render(wlr_output, wm->allocator, wm->renderer);

	output->wm = wm;
	output->wlr_output = wlr_output;

	// A background under everything, at the output's place in the layout: a
	// capture of a bare scene would otherwise be black, and a shadow (black,
	// 50%) on black cannot be measured. Green and solid by default; a scenario
	// that measures a blur asks for the checker. The tree outlives the backdrop:
	// an output that is switched off and back on gets a new shape in the same
	// place in the scene
	output->background_tree = wlr_scene_tree_create(&wm->scene->tree);
	if (output->background_tree != NULL) {
		wlr_scene_node_lower_to_bottom(&output->background_tree->node);
	}
	// The vignette's tree, in the same place for the same reason: the rect in it
	// is raised over the windows by vignette_output_update(), and the tree
	// outlives a screen that is switched off and on again
	output->vignette_tree = wlr_scene_tree_create(&wm->scene->tree);

	// A timer, not a frame: a commit that failed is retried a frame later,
	// outside the frame handler it failed in
	output->retry = wl_event_loop_add_timer(
		wl_display_get_event_loop(wm->display), output_retry, output);

	output->frame.notify = handle_output_frame;
	wl_signal_add(&wlr_output->events.frame, &output->frame);
	output->commit.notify = handle_output_commit;
	wl_signal_add(&wlr_output->events.commit, &output->commit);
	output->destroy.notify = handle_output_destroy;
	wl_signal_add(&wlr_output->events.destroy, &output->destroy);
	output->request_state.notify = handle_output_request_state;
	wl_signal_add(&wlr_output->events.request_state, &output->request_state);

	wl_list_insert(&wm->outputs, &output->link);

	// An output that is to stay dark — a config line, or a `monitor off` that
	// outlived the cable — is not drawn and is not part of the layout, so the
	// pointer and the windows leave it alone. The exception is the only screen
	// there is: darkening it would be a session with no windows, and a config
	// that names a panel which has not come back yet would do exactly that.
	// This one is already in the list, so it does not count as a screen that is
	// drawing: a laptop with only its own panel connected keeps it, and the
	// panel goes dark when another one is added (monitors_off_apply below)
	if (monitor_off_named(wm, wlr_output->name) && outputs_active_other(wm, output) > 0) {
		output->off = true;
		wlr_log(WLR_INFO, "wet: %s starts off: the config or `monitor off` "
			"said so", wlr_output->name);
		// The panel has to go dark here too, and not only leave the layout: an
		// output that was never enabled by this session is still scanning out
		// whatever the console left on the connector, so a screen that is
		// merely "not drawn" shows the tty it booted on. On DRM this is the
		// same DPMS commit `monitor off` makes; on the fixture it is a commit
		// nobody draws after
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		wlr_output_state_set_enabled(&state, false);
		if (!wlr_output_commit_state(wlr_output, &state)) {
			wlr_log(WLR_ERROR, "wet: cannot switch off the output %s",
				wlr_output->name);
		}
		wlr_output_state_finish(&state);
		// It is off and drawing nothing: `state` gets the line here, because
		// nothing is arranged for an output that never joined the layout
		runtime_changed(wm);
		output_management_publish(wm);
		return;
	}

	if (!output_attach(wm, output)) {
		wl_list_remove(&output->request_state.link);
		wl_list_remove(&output->destroy.link);
		wl_list_remove(&output->commit.link);
		wl_list_remove(&output->frame.link);
		wl_list_remove(&output->link);
		if (output->background_tree != NULL) {
			wlr_scene_node_destroy(&output->background_tree->node);
		}
		if (output->vignette_tree != NULL) {
			wlr_scene_node_destroy(&output->vignette_tree->node);
		}
		free(output);
		return;
	}
	output_enable(wm, output);

	// An output that appears while the session runs is not a special case: the
	// area its panels left, whatever was sized from its box, and the windows it
	// takes are the same work the first one got at startup
	outputs_places_refresh(wm);
	arrange(wm);

	// The first screen is the first chance for a message that was asked for
	// before there was one — the config a session reads at start-up
	notify_pending_show(wm);

	// A panel that stayed on only because it was the only screen goes dark now
	// that there is another one, which is what its config line said all along
	monitors_off_apply(wm);
	output_management_publish(wm);
}

void handle_new_output(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, new_output);
	add_output(wm, data);
}
