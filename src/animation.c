/*
 * The open animation: a slot on a window's node, a program the renderer runs,
 * and a clock. The fixture pins the clock; nothing else here knows about time.
 */
#include "wm.h"



/* The open animation: the window fades in from black. At progress 1 this is the
 * frame the window has with no animation at all, which is why the slot is taken
 * off at that point instead of being drawn with a no-op program. */
const char *animation_source =
	"vec4 window(vec2 uv) {\n"
	"  vec4 src = umbriel_sample(uv);\n"
	"  return vec4(src.rgb * umbriel_clamped_progress, src.a);\n"
	"}\n";



/* The close animation is the same fade the other way round: at progress 0 the
 * frame is the window as it stands, and the last frame of it is black. */
const char *animation_close_source =
	"vec4 window(vec2 uv) {\n"
	"  vec4 src = umbriel_sample(uv);\n"
	"  return vec4(src.rgb * (1.0 - umbriel_clamped_progress), src.a);\n"
	"}\n";



int64_t animation_now(struct wm *wm) {
	if (wm->animation_clock_pinned) {
		return wm->animation_clock_ms;
	}
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}



/* Moves every running animation to the current clock, and returns whether any is
 * still running. The slot is the whole state: the scene draws it, and the
 * compositor only keeps the progress. */
/* The slot for a running animation: the compositor's own program where the
 * renderer compiles one, the built-in fade where the renderer draws the
 * built-ins itself (Vulkan). The parameters are the same either way. */
void animation_set_slot(struct wm *wm, struct wlr_scene_node *node,
		bool closing, const struct fx_animation_parameters *parameters) {
	if (wm->animation_shader != NULL) {
		wlr_scene_node_set_animation(node,
			closing ? FX_SLOT_WINDOWS_OUT : FX_SLOT_WINDOWS_IN,
			closing ? wm->animation_close_shader : wm->animation_shader,
			parameters);
		return;
	}

	wlr_scene_node_set_animation_builtin(node,
		closing ? FX_SLOT_WINDOWS_OUT : FX_SLOT_WINDOWS_IN,
		closing ? FX_ANIMATION_BUILTIN_FADE_OUT : FX_ANIMATION_BUILTIN_FADE_IN,
		parameters);
}



bool animation_update(struct wm *wm) {
	if (!wm->animation_supported) {
		return false;
	}

	const int64_t now = animation_now(wm);
	bool running = false;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (!client->animation_running) {
			continue;
		}

		float progress = 1.0f;
		if (client->animation_duration_ms > 0) {
			progress = (float)(now - client->animation_start_ms) /
				(float)client->animation_duration_ms;
		}
		if (progress < 0.0f) {
			progress = 0.0f;
		}
		if (progress >= 1.0f) {
			client->animation_running = false;
			wlr_scene_node_set_animation(&client->group->node,
				client->animation_closing ? FX_SLOT_WINDOWS_OUT :
					FX_SLOT_WINDOWS_IN, NULL, NULL);
			if (client->animation_closing) {
				// The window has faded out: it leaves the scene now, which is
				// the unmap the animation was for (the client itself stays,
				// so a scenario can still name it)
				wlr_scene_node_set_enabled(&client->group->node, false);
				client->mapped = false;
			}
			continue;
		}

		struct fx_animation_parameters parameters = {0};
		parameters.progress = progress;
		parameters.linear_progress = progress;
		animation_set_slot(wm, &client->group->node, client->animation_closing,
			&parameters);
		running = true;
	}
	return running;
}



/*
 * animate [<id> open|close [duration_ms]]
 *
 * Starts an animation on a mapped window — `open` fades it in from black, `close`
 * fades it out and then takes it out of the scene — over the duration (200 ms by
 * default), driven by the animation clock. Nothing is answered later: the
 * animation ends on its own, and the reply is the ACK that it started. The
 * progress comes from the clock, so a scenario that pins it lands on the frame it
 * asks for.
 *
 * With no arguments it reports what is animating right now. That is the only
 * visible difference between "the animation ended" and "the program returns the
 * frame unchanged at progress 1": a scenario that only compared captures could
 * not tell them apart.
 */
/* The open (or close) animation of one window, the program the renderer runs on
 * its group node. The command asks for it with a clock, and the WM asks for it
 * when `animations` is on and a window maps. */
void client_start_animation(struct wm *wm, struct client *client,
		bool closing, int duration_ms) {
	client->animation_running = true;
	client->animation_closing = closing;
	client->animation_start_ms = animation_now(wm);
	client->animation_duration_ms = duration_ms;

	// One slot at a time, and the window is in the scene again: an open after a
	// close is a window that faded out and comes back, not two fades at once.
	wlr_scene_node_set_animation(&client->group->node, FX_SLOT_WINDOWS_IN, NULL,
		NULL);
	wlr_scene_node_set_animation(&client->group->node, FX_SLOT_WINDOWS_OUT, NULL,
		NULL);
	wlr_scene_node_set_enabled(&client->group->node, true);
	client->mapped = true;

	// The slot is set now, at progress 0, so the first frame after this is the
	// start of the animation and not the window it will become.
	struct fx_animation_parameters parameters = {0};
	animation_set_slot(wm, &client->group->node, closing, &parameters);
}
