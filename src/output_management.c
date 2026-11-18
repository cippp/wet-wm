/*
 * wlr-output-management-unstable-v1: the screens as a program sees them, which
 * is what `wlr-randr` reads and what it changes.
 *
 * The protocol itself is wlroots': the global, the heads with their modes, the
 * serials and the wire format are all in `wlr_output_manager_v1` and
 * `wlr_output_configuration_v1`. What is here is the two things only a
 * compositor can answer — what the current configuration *is*, and what to do
 * with the one a client sends — and both of them go through what this WM
 * already does rather than beside it: a screen that is switched off is
 * `output_set_off()` (and the last one is refused, the same rule `monitor
 * <name> off` has), a new mode or scale or transform is one commit built by
 * `wlr_output_head_v1_state_apply()`, and a place is the layout's.
 *
 * The one thing the protocol can say that this WM's model did not have is
 * `--pos`: every screen is normally placed by its order in the list, left to
 * right. A place a client gives a screen that is not already there is kept as
 * that screen's own (`placed`), and the order places the auto ones around it;
 * a configuration that repeats the place a screen already has changes nothing
 * and does not freeze it, so applying a mode does not quietly turn the layout
 * into a list of fixed boxes.
 */
#include "wm.h"

#include <wlr/types/wlr_output_management_v1.h>

/* The output a head is about. There is no map from `struct wlr_output` to
 * `struct output` because nothing else needs one: heads are made from the list
 * and applied to it. */
static struct output *output_from(struct wm *wm, struct wlr_output *wlr_output) {
	struct output *output;

	wl_list_for_each(output, &wm->outputs, link) {
		if (output->wlr_output == wlr_output) {
			return output;
		}
	}
	return NULL;
}

/* What the session looks like right now: one head per output, in the layout,
 * with the screens that were switched off marked as off. Called on every change
 * that a client can see — a mode, a scale, a transform, an output coming or
 * going — so `wlr-randr` and a bar never read a configuration that used to be
 * true. */
void output_management_publish(struct wm *wm) {
	if (wm->output_management.manager == NULL) {
		return;
	}
	struct wlr_output_configuration_v1 *config =
		wlr_output_configuration_v1_create();
	if (config == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot describe the outputs");
		return;
	}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		struct wlr_output_configuration_head_v1 *head =
			wlr_output_configuration_head_v1_create(config,
				output->wlr_output);
		if (head == NULL) {
			continue;
		}
		// A screen switched off by name is out of the layout: it has no place
		// to report, and a client would put a window there
		head->state.enabled = !output->off;
		if (output->off) {
			continue;
		}
		struct wlr_box box;
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output,
			&box);
		head->state.x = box.x;
		head->state.y = box.y;
	}
	wlr_output_manager_v1_set_configuration(wm->output_management.manager,
		config);
}

/* The protocol has no notion of a session that cannot show anything; this WM
 * has one, and it is the same rule the `monitor` command has. Counted before
 * anything is applied, because a refusal after half the screens are changed is
 * a client told `failed` about a change it can see. */
static bool keeps_a_screen(struct wm *wm,
		struct wlr_output_configuration_v1 *config) {
	int on_after = 0;
	struct output *output;

	wl_list_for_each(output, &wm->outputs, link) {
		if (!output->off) {
			on_after++;
		}
	}
	bool turns_one_off = false;
	const struct wlr_output_configuration_head_v1 *head;
	wl_list_for_each(head, &config->heads, link) {
		if (head->state.enabled) {
			continue;
		}
		struct output *one = output_from(wm, head->state.output);
		if (one != NULL && !one->off) {
			on_after--;
			turns_one_off = true;
		}
	}
	// What is left drawing, plus the one that went dark last: the question
	// `monitor_off_refused()` answers, asked for this configuration instead of
	// for one screen. A configuration that only sets modes places nobody in the
	// dark and is always allowed
	return !turns_one_off || !monitor_off_refused(on_after + 1);
}

/* The figure a head asks for, as a commit of the output — but only the parts
 * that are not what the output already has. That is not an optimisation: a
 * backend refuses a commit that carries a field it does not know, and the head
 * state a client sends always carries all of them, so sending the whole thing
 * would make `--mode` fail because the screen's *scale* was repeated. Returns
 * false when the client asks for something no commit can give it. */
static bool head_state_build(struct output *output,
		const struct wlr_output_configuration_head_v1 *head,
		struct wlr_output_state *state) {
	struct wlr_output *wlr_output = output->wlr_output;
	bool changed = false;

	if (head->state.mode != NULL && head->state.mode != wlr_output->current_mode) {
		wlr_output_state_set_mode(state, head->state.mode);
		changed = true;
	} else if (head->state.mode == NULL && head->state.custom_mode.width > 0
			&& (head->state.custom_mode.width != wlr_output->width
			|| head->state.custom_mode.height != wlr_output->height)) {
		// A mode with no refresh rate is one a client cannot turn into a frame
		// interval; 60 Hz is the fallback `monitor off/on` uses too
		wlr_output_state_set_custom_mode(state,
			head->state.custom_mode.width, head->state.custom_mode.height,
			head->state.custom_mode.refresh > 0
				? head->state.custom_mode.refresh : MONITOR_CUSTOM_REFRESH);
		changed = true;
	}
	if (head->state.scale != wlr_output->scale) {
		wlr_output_state_set_scale(state, head->state.scale);
		changed = true;
	}
	if (head->state.transform != wlr_output->transform) {
		wlr_output_state_set_transform(state, head->state.transform);
		changed = true;
	}
	// The one field a backend can refuse outright: a panel that cannot follow a
	// variable refresh rate, asked for one. Set when it changes, and the commit
	// is what says whether this screen can
	if (head->state.adaptive_sync_enabled
			&& wlr_output->adaptive_sync_status != WLR_OUTPUT_ADAPTIVE_SYNC_ENABLED) {
		wlr_output_state_set_adaptive_sync_enabled(state, true);
		changed = true;
	}
	return !changed || state->committed != 0;
}

/* The client's configuration, carried out. The switch-offs and the switch-ons
 * first, because bringing a screen back places it again; then the modes, scales
 * and transforms, one commit each; then the places, which need every screen to
 * be in the layout already. */
static bool output_management_apply(struct wm *wm,
		struct wlr_output_configuration_v1 *config) {
	const struct wlr_output_configuration_head_v1 *head;
	bool ok = true;

	wl_list_for_each(head, &config->heads, link) {
		struct output *output = output_from(wm, head->state.output);
		if (output == NULL || output->off == !head->state.enabled) {
			continue;
		}
		// The last screen may not go dark here either: the person who asked
		// would have a compositor that cannot show anything and no key that
		// brings it back
		if (!output_set_off(wm, output, !head->state.enabled)) {
			ok = false;
		}
	}
	if (!ok) {
		return false;
	}

	wl_list_for_each(head, &config->heads, link) {
		struct output *output = output_from(wm, head->state.output);
		if (output == NULL || output->off) {
			continue;
		}
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		if (!head_state_build(output, head, &state)) {
			wlr_log(WLR_ERROR, "wet: %s cannot be set that way",
				output->wlr_output->name);
			ok = false;
		} else if (state.committed != 0
				&& !wlr_output_commit_state(output->wlr_output, &state)) {
			wlr_log(WLR_ERROR, "wet: cannot apply the configuration to %s",
				output->wlr_output->name);
			ok = false;
		}
		wlr_output_state_finish(&state);
	}

	wl_list_for_each(head, &config->heads, link) {
		struct output *output = output_from(wm, head->state.output);
		if (output == NULL || output->off) {
			continue;
		}
		struct wlr_box box;
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output,
			&box);
		if (head->state.x == box.x && head->state.y == box.y) {
			continue;
		}
		// A place the client chose: from here the order places the other
		// screens around this one instead of moving it
		output->placed = true;
		output->placed_x = head->state.x;
		output->placed_y = head->state.y;
		wlr_output_layout_add(wm->output_layout, output->wlr_output,
			head->state.x, head->state.y);
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output,
			&box);
		output->box = box;
		output_effects_resized(wm, output);
		arrange_layers(wm, output->wlr_output);
	}
	arrange(wm);
	return ok;
}

/* A configuration a client sent: answer it, and say what happened. The
 * configuration is ours from here on, whether it worked or not. */
static void handle_apply(struct wl_listener *listener, void *data) {
	struct output_management *management =
		wl_container_of(listener, management, apply);
	struct wlr_output_configuration_v1 *config = data;
	// Nothing is committed twice: the switch-offs and the modes are separate
	// commits, and a configuration that only half applies is a session the
	// person did not ask for — so the whole thing is tested first
	bool ok = keeps_a_screen(management->wm, config)
		&& output_management_apply(management->wm, config);

	if (ok) {
		wlr_output_configuration_v1_send_succeeded(config);
	} else {
		wlr_output_configuration_v1_send_failed(config);
	}
	wlr_output_configuration_v1_destroy(config);
	output_management_publish(management->wm);
}

/* `test`: the same question without the commit, which is what a client asks
 * before it asks for the change. */
static void handle_test(struct wl_listener *listener, void *data) {
	struct output_management *management =
		wl_container_of(listener, management, test);
	struct wlr_output_configuration_v1 *config = data;

	bool ok = keeps_a_screen(management->wm, config);

	const struct wlr_output_configuration_head_v1 *head;
	wl_list_for_each(head, &config->heads, link) {
		struct output *output = output_from(management->wm, head->state.output);
		if (!ok || output == NULL || output->off) {
			continue;
		}
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		ok = head_state_build(output, head, &state)
			&& (state.committed == 0
			|| wlr_output_test_state(output->wlr_output, &state));
		wlr_output_state_finish(&state);
	}

	if (ok) {
		wlr_output_configuration_v1_send_succeeded(config);
	} else {
		wlr_output_configuration_v1_send_failed(config);
	}
	wlr_output_configuration_v1_destroy(config);
}

bool output_management_init(struct wm *wm) {
	wm->output_management.wm = wm;
	wm->output_management.manager = wlr_output_manager_v1_create(wm->display);
	if (wm->output_management.manager == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create wlr-output-management");
		return false;
	}
	wm->output_management.apply.notify = handle_apply;
	wl_signal_add(&wm->output_management.manager->events.apply,
		&wm->output_management.apply);
	wm->output_management.test.notify = handle_test;
	wl_signal_add(&wm->output_management.manager->events.test,
		&wm->output_management.test);
	// The screens that are already there: `add_output()` came before this
	// global, and a client that binds it now has to be told what it has
	output_management_publish(wm);
	return true;
}

void output_management_fini(struct wm *wm) {
	if (wm->output_management.manager == NULL) {
		return;
	}
	// The manager asserts on the way out that nobody listens any more
	wl_list_remove(&wm->output_management.apply.link);
	wl_list_remove(&wm->output_management.test.link);
	wm->output_management.manager = NULL;
}
