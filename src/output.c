/*
 * An output: the scene's view of it, the backdrop under everything, the frame
 * and commit hooks the fixture waits on, and the timer a benchmark reads.
 */
#include "wm.h"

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

void handle_output_frame(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, frame);
	struct wm *wm = output->wm;

	// Before the commit: the parameters have to be on the slot before the pass
	// reads them, and setting them is what damages the window for this frame.
	// The answer says whether another frame is needed.
	const bool animating = animation_update(wm);

	// The timer of the frame this one replaces is read here: the reading is taken
	// when the slot comes round again, not on the frame after the commit that
	// filled it, because on a slow GPU the pass is still running by then. dwl
	// samples its render time the same way, so the two compositors' numbers mean
	// the same thing
	struct wlr_scene_output_state_options options = {0};
	if (wm->perf_sampling) {
		struct perf_timer *slot =
			&output->perf_timers[output->perf_next++ % PERF_TIMERS];
		perf_timer_release(wm, slot);
		options.timer = &slot->timer;
		slot->measuring = true;
	}
	if (!wlr_scene_output_commit(output->scene_output, &options)) {
		return;
	}

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(output->scene_output, &now);

	if (animating && !wm->animation_clock_pinned) {
		// Setting the slot damaged the window, but this commit consumed that
		// damage: without asking for the next frame the animation would stop
		// at the frame it started on. A pinned clock changes nothing between
		// frames, so a scenario drives those frames itself.
		wlr_output_schedule_frame(output->wlr_output);
	}
}

/*
 * The pixels of a rendered frame, as PPM (P6): simple, dependency-free, and
 * convertible with any image tool. The readback format is not the same on both
 * renderers (GLES2 reports what it read, Vulkan the texture's own), so the
 * bytes are taken in the order the format names rather than in the order one
 * renderer happens to produce them.
 */
bool write_ppm(struct wlr_renderer *renderer, struct wlr_buffer *buffer,
		const char *path) {
	struct wlr_texture *texture = wlr_texture_from_buffer(renderer, buffer);
	if (texture == NULL) {
		return false;
	}

	int width = (int)texture->width;
	int height = (int)texture->height;
	if (width <= 0 || height <= 0) {
		wlr_texture_destroy(texture);
		return false;
	}

	uint32_t format = wlr_texture_preferred_read_format(texture);
	size_t bpp = (format == DRM_FORMAT_BGR888 || format == DRM_FORMAT_RGB888)
		? 3 : 4;
	size_t stride = (size_t)width * bpp;
	unsigned char *data = calloc(1, stride * (size_t)height);
	if (data == NULL) {
		wlr_texture_destroy(texture);
		return false;
	}

	bool read = wlr_texture_read_pixels(texture,
		&(struct wlr_texture_read_pixels_options) {
			.data = data,
			.format = format,
			.stride = stride,
			.src_box = {0, 0, width, height},
		});
	wlr_texture_destroy(texture);

	bool written = false;
	if (read) {
		FILE *f = fopen(path, "wb");
		if (f != NULL) {
			fprintf(f, "P6\n%d %d\n255\n", width, height);
			for (int y = 0; y < height; y++) {
				for (int x = 0; x < width; x++) {
					unsigned char *px = data + stride * (size_t)y + (size_t)x * bpp;
					unsigned char rgb[3];
					switch (format) {
					case DRM_FORMAT_XRGB8888:
					case DRM_FORMAT_ARGB8888:
					case DRM_FORMAT_BGR888:
						rgb[0] = px[2];
						rgb[1] = px[1];
						rgb[2] = px[0];
						break;
					default:
						rgb[0] = px[0];
						rgb[1] = px[1];
						rgb[2] = px[2];
						break;
					}
					fwrite(rgb, 1, sizeof(rgb), f);
				}
			}
			fclose(f);
			written = true;
		}
	}

	free(data);
	return written;
}

/* The output is not the size it was placed for: `add_auto` gave it a place when
 * it arrived, and that place was computed from the box it had then. A panel that
 * comes up at a fallback mode and is set to its own resolution afterwards, or a
 * cable that comes back from sleep at another size, would otherwise end up drawn
 * under its neighbour — which is what makes windows land on the wrong screen and
 * the pointer stop agreeing with them. The place is recomputed here, and the
 * parts of the scene cut to the old box are made again. */
static void output_place(struct wm *wm, struct output *output) {
	wlr_output_layout_add_auto(wm->output_layout, output->wlr_output);
	wlr_output_layout_get_box(wm->output_layout, output->wlr_output,
		&output->box);

	// The usable area was the old box minus whatever a panel reserved: the next
	// arrange_layers() takes the new one
	arrange_layers(wm, output->wlr_output);
	output_effects_resized(wm, output);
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
		// The buffer of a commit is still valid here: wlroots unlocks it after
		// the event
		if (write_ppm(output->wlr_output->renderer, event->state->buffer,
				wm->dump_path)) {
			control_reply_ok(wm->control, wm->dump_command);
		} else {
			control_reply_err(wm->control, wm->dump_command, "readback failed");
		}
		control_reply_send(wm->control);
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
		wlr_scene_node_destroy(&output->background->node);
		output->background = NULL;
	}
	// The scene output is what told the windows' surfaces that they are on this
	// output, and it is where they stop being on it: an output left in the scene
	// keeps a listener on a wlr_output that is being freed, which the rest of the
	// scene asserts against. dwl destroys it in cleanupmon() for the same reason
	wlr_scene_output_destroy(output->scene_output);
	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->commit.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->link);
	free(output);

	// The windows it had come back to the ones that are left: `output_of_client`
	// no longer has an output to answer for a window that was on this one, so an
	// arrange is what gives them their place again
	if (!wm->shutting_down && !wl_list_empty(&wm->outputs)) {
		arrange(wm);
	}
}

/* A new backdrop for every output. The old nodes go first, so the scene damages
 * what they covered — a blur sees the change as it sees any other backdrop
 * change, and a cached blur that does not refresh here is the finding, not
 * something to paper over by invalidating the cache from here. The pixels are
 * freed once, after the nodes that sampled them are gone: an image is shared by
 * every output, the nodes are what reference it. */
void wallpaper_apply(struct wm *wm, struct wallpaper *next) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->background != NULL) {
			wlr_scene_node_destroy(&output->background->node);
			output->background = NULL;
		}
	}
	wallpaper_fini(&wm->wallpaper);
	wm->wallpaper = *next;
	*next = (struct wallpaper){0};
	wm->wallpaper_set = true;

	wl_list_for_each(output, &wm->outputs, link) {
		if (output->background_tree != NULL) {
			struct wlr_box box;
			wlr_output_layout_get_box(wm->output_layout, output->wlr_output,
				&box);
			output->background = wallpaper_create(&wm->wallpaper,
				output->background_tree, &box);
		}
	}
	mark_blur_caches_dirty(wm);
}

void add_output(struct wm *wm, struct wlr_output *wlr_output) {
	struct output *output = calloc(1, sizeof(*output));
	if (output == NULL) {
		return;
	}
	wlr_output_init_render(wlr_output, wm->allocator, wm->renderer);

	struct wlr_output_layout_output *layout_output =
		wlr_output_layout_add_auto(wm->output_layout, wlr_output);
	if (layout_output == NULL) {
		free(output);
		return;
	}

	output->wm = wm;
	output->wlr_output = wlr_output;
	output->scene_output = wlr_scene_output_create(wm->scene, wlr_output);
	if (output->scene_output == NULL) {
		free(output);
		return;
	}
	wlr_scene_output_layout_add_output(wm->scene_layout, layout_output,
		output->scene_output);

	// A background under everything, at the output's place in the layout: a
	// capture of a bare scene would otherwise be black, and a shadow (black,
	// 50%) on black cannot be measured. Green and solid by default; a scenario
	// that measures a blur asks for the checker.
	struct wlr_box box;
	wlr_output_layout_get_box(wm->output_layout, wlr_output, &box);
	output->box = box;
	output->background_tree = wlr_scene_tree_create(&wm->scene->tree);
	if (output->background_tree != NULL) {
		wlr_scene_node_lower_to_bottom(&output->background_tree->node);
	}
	if (wm->wallpaper_set && output->background_tree != NULL) {
		output->background = wallpaper_create(&wm->wallpaper,
			output->background_tree, &box);
	}
	if (wm->blur_cache) {
		output->blur_cache = wlr_scene_optimized_blur_create(&wm->scene->tree,
			box.width, box.height);
		if (output->blur_cache != NULL) {
			wlr_scene_node_set_position(&output->blur_cache->node, box.x, box.y);
		}
	}

	// A headless output starts disabled, and a disabled output never asks for a
	// frame: enabling it is what makes the scene render at all.
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);
	// A mode with no refresh rate is a mode a client cannot turn into a frame
	// interval: GTK4 computes a second in picoseconds over the refresh rate in
	// mHz and, handed a zero, dies on the division (SIGFPE, which is how ghostty
	// went away right after mapping). A nested output takes its mode from the
	// compositor above and that one may well report no refresh at all, so the
	// rate is set here rather than trusted from it — 60 Hz is wlroots' own
	// fallback, and clients see a mode they can use.
	if (wlr_output->refresh == 0 && wlr_output->width > 0 &&
			wlr_output->height > 0) {
		wlr_output_state_set_custom_mode(&state, wlr_output->width,
			wlr_output->height, 60000);
	}
	if (!wlr_output_commit_state(wlr_output, &state)) {
		wlr_log(WLR_ERROR, "fx-test: cannot enable the output %s",
			wlr_output->name);
		if (wm->wm_mode) {
			// The one thing that fails here on a real panel and is not a mode
			// problem: an atomic commit from a process that is not the DRM
			// master, which is EACCES behind wlroots' `Swapchain ... failed
			// test`. Worth naming, because the compositor looks like it cannot
			// modeset when the card is simply held by a console on the VT.
			wlr_log(WLR_ERROR, "fx-test: if the log says `Atomic commit "
				"failed: Permission denied`, another process holds the "
				"card (a console on this VT, or another compositor): "
				"`fuser -v /dev/dri/card*` says who");
		}
	}
	wlr_output_state_finish(&state);

	output->frame.notify = handle_output_frame;
	wl_signal_add(&wlr_output->events.frame, &output->frame);
	output->commit.notify = handle_output_commit;
	wl_signal_add(&wlr_output->events.commit, &output->commit);
	output->destroy.notify = handle_output_destroy;
	wl_signal_add(&wlr_output->events.destroy, &output->destroy);

	wl_list_insert(&wm->outputs, &output->link);

	// An output that appears while the session runs is not a special case: the
	// area its panels left, whatever was sized from its box, and the windows it
	// takes are the same work the first one got at startup
	arrange_layers(wm, wlr_output);
	arrange(wm);
}

void handle_new_output(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, new_output);
	add_output(wm, data);
}
