/*
 * `ext-idle-notify-v1`, `idle-inhibit-unstable-v1`, the session's own clock,
 * and the one switch that keeps all of it quiet.
 *
 * The protocol is the compositor's to feed: a client asks for an idle
 * notification after N ms and this side calls
 * `wlr_idle_notifier_v1_notify_activity()` whenever somebody touches something.
 * Nothing here sends idle notifications *to* anybody — a notification object is
 * the client's, and what the screen does when it arrives (lock, blank, suspend)
 * is a daemon's business: `swayidle` and the lockers talk to this global rather
 * than to a compositor that grew its own screensaver.
 *
 * The clock in the config is the other half, and it is why this file is longer
 * than a global and a callback. `idle = <ms> <command>` is a line that runs a
 * program once, after that much quiet — a locker, a notification, anything —
 * and `idle_dpms = <ms>` puts the panels out. Both are the *session's* answer,
 * not a daemon's, so there is no second program with its own idea of what
 * counts as activity: every keystroke, click and pointer move here is
 * `idle_activity()`, and it restarts the clock and brings the panels back.
 *
 * What quiets the clock is `idle-inhibit-unstable-v1` — a client that says it
 * must not go idle (a video player, a browser tab) — and the switch below,
 * `inhibit_idle`, which is the person's own answer. Only a *visible* inhibitor
 * counts: a minimized window is nobody's. The switch is
 * `wlr_idle_notifier_v1_set_inhibited()`, which is every notification quiet and
 * not one client's object; a screen kept awake is also a screen somebody
 * forgets, so `idle_inhibit` ms later the timer puts it out — the log says so,
 * and the bar's dot goes back to dim.
 *
 * Between the two is the client that asks for nothing: mpv under another
 * window, a game, a `<video>` in a tab. `rule = <app_id> "<title>" inhibit_idle
 * <visible|focus|always>` is the file's answer for it, and unlike every other
 * rule it is not applied once at map — see `rule_inhibits()`: which window is
 * drawn, focused or fullscreen is what makes it true, and that changes without
 * the window doing anything. The three answers are OR-ed; the switch is a
 * fourth and still the person's, adding `idle_inhibit` ms on top of them.
 *
 * Not here, and on purpose: nothing watches PipeWire. `mwc` asked the sound
 * server whether anything was playing and held the panel on that answer; the
 * rule above is the same wish said as intent instead of deduced, so the TODO
 * that argued about audio (`TODO.md`, §6) was closed by the rule and not by a
 * listener. The one case left over is audio with no window of the app at all —
 * a player sent to another workspace and minimized — and `sway-audio-idle-
 * inhibit` in `exec` is the small answer for it.
 */

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <wayland-server-core.h>
#include <wayland-util.h>
#include <wlr/config.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_xdg_shell.h>

#include "infobar.h"
#include "wm.h"

/* One line of the config: the timeout, and either the command it runs or the
 * note that it is the panels going out */
struct idle_timer {
	struct wl_list link;
	struct wm *wm;
	struct wl_event_source *source;
	int timeout;
	char command[BINDING_COMMAND];
	bool dpms;
};

/* A client's inhibitor, kept so that the timers can ask whether any of them is
 * still on a surface that is drawn */
struct idle_inhibitor {
	struct wl_list link;
	struct wlr_idle_inhibitor_v1 *inhibitor;
	// Who took it, as the log says it: the surface can be gone by the time the
	// inhibitor is let go, and a line that names nobody is a line that says
	// nothing
	char who[64];
	struct wl_listener destroy;
};

/* The timer: nothing to look at on the screen, only the switch it puts out */
static int handle_idle_expiry(void *data) {
	struct wm *wm = data;
	if (!wm->idle_inhibited) {
		return 0;
	}
	wlr_log(WLR_INFO, "wet: the idle inhibitor went out after %d ms",
		wm->config.idle_inhibit);
	idle_inhibit_set(wm, false);
	return 0;
}

/* A window's name for the log: the app_id, or what is there to say when a client
 * gives none (an X11 window with no class, a surface of nobody's) */
static const char *idle_window_name(struct client *client) {
	const char *name = client_app_id(client);
	return name != NULL && name[0] != '\0' ? name : "(no app_id)";
}

/* The name a line for the log says: `who` may be NULL when the caller wants only
 * the answer and not the sentence */
static void idle_say(char *who, size_t length, const char *text) {
	if (who != NULL) {
		snprintf(who, length, "%s", text);
	}
}

/* The one answer `idle_quiet()` gives, as a line for the log, said when it
 * *changes* and not every time it is asked: the shrink of a window, a focus, a
 * workspace switch all ask again, and a log that repeated the same sentence on
 * each of them is a log nobody reads. An empty `why` is the answer "nothing
 * holds it", which is the transition worth seeing too. */
static void idle_say_quiet(struct wm *wm, const char *why) {
	if (strcmp(why, wm->idle_quiet) == 0) {
		return;
	}
	snprintf(wm->idle_quiet, sizeof(wm->idle_quiet), "%s", why);
	if (why[0] == '\0') {
		wlr_log(WLR_INFO, "wet: idle: nothing holds the session awake any "
			"more");
	} else {
		wlr_log(WLR_INFO, "wet: idle: %s keeps the session awake", why);
	}
}

/* Whether a surface an inhibitor was made on is on screen: its window is mapped,
 * on the workspace on screen and not minimized, or it is a panel that is mapped.
 * A surface from another client's tree (a popup's, say) is found by its root.
 * When `who` is given it is handed the window's name, because a log that says "a
 * client holds an inhibitor" is a log that names none of the windows it could
 * be. */
static bool inhibitor_surface_visible(struct wm *wm,
		struct wlr_surface *surface, char *who, size_t length) {
	if (surface == NULL) {
		return false;
	}
	struct wlr_surface *root = wlr_surface_get_root_surface(surface);

	struct wlr_xdg_surface *xdg =
		wlr_xdg_surface_try_from_wlr_surface(root);
	if (xdg != NULL) {
		if (xdg->toplevel == NULL) {
			return false;
		}
		struct client *client;
		wl_list_for_each(client, &wm->clients, link) {
			if (client->toplevel == xdg->toplevel) {
				idle_say(who, length, idle_window_name(client));
				return client_visible(wm, client);
			}
		}
		return false;
	}

	struct wlr_layer_surface_v1 *layer =
		wlr_layer_surface_v1_try_from_wlr_surface(root);
	if (layer != NULL) {
		struct layer_surface *known;
		wl_list_for_each(known, &wm->layer_surfaces, link) {
			if (known->layer_surface == layer) {
				idle_say(who, length, "a panel");
				return known->mapped;
			}
		}
		return false;
	}

	// An X11 window, which has no xdg toplevel to compare
#if WLR_HAS_XWAYLAND
	struct wlr_xwayland_surface *x11 =
		wlr_xwayland_surface_try_from_wlr_surface(root);
	if (x11 != NULL) {
		struct client *client;
		wl_list_for_each(client, &wm->clients, link) {
			if (client->x11 == x11) {
				idle_say(who, length, idle_window_name(client));
				return client_visible(wm, client);
			}
		}
	}
#endif
	return false;
}

static bool idle_inhibitor_visible(struct wm *wm, char *who, size_t length) {
	struct idle_inhibitor *watch;
	wl_list_for_each(watch, &wm->idle_inhibitors, link) {
		if (inhibitor_surface_visible(wm,
				watch->inhibitor->surface, who, length)) {
			return true;
		}
	}
	return false;
}

/* Whether a rule says this window's app is to keep the session awake as the
 * window is now. Unlike `float` and `workspace`, this is not a property written
 * on the client at map: the workspace on screen, the focus and a fullscreen all
 * change the answer, so the lines are read here, at the moment the clock would
 * otherwise make its own. A handful of windows and at most MAX_RULES lines is
 * nothing next to a timer that fires twice an hour. */
static bool rule_inhibits(struct wm *wm, struct client *client) {
	if (!client->mapped) {
		return false;
	}
	const char *app_id = client_app_id(client);
	const char *title = client_title(client);

	for (int i = 0; i < wm->rules_count; i++) {
		const struct rule *rule = &wm->rules[i];
		if (rule->inhibit == RULE_INHIBIT_NONE) {
			continue;
		}
		if (rule->app_id[0] != '\0'
				&& strstr(app_id, rule->app_id) == NULL) {
			continue;
		}
		if (rule->title[0] != '\0'
				&& strstr(title, rule->title) == NULL) {
			continue;
		}
		switch (rule->inhibit) {
		case RULE_INHIBIT_NONE:
			break;
		case RULE_INHIBIT_VISIBLE:
			if (client_visible(wm, client)) {
				return true;
			}
			break;
		case RULE_INHIBIT_FOCUS:
			if (wm->focused == client->id) {
				return true;
			}
			break;
		case RULE_INHIBIT_ALWAYS:
			// Mapped is all it takes: a music player on another workspace
			// and a window minimized into the bar are the case the mode is
			// for, and the only one of the three a person can forget
			return true;
		}
	}
	return false;
}

/* Whether the timers are to stay quiet: the person's switch, a client that is
 * drawn and asked not to go idle, a fullscreen window (somebody watching
 * something, which is what a film is even when its client never asked), or a
 * rule that says so for an app. The rules are OR-ed and not "the last one
 * wins" like `float` and `workspace`: this is a question with more than one
 * answer that can be true at once.
 *
 * `why`, when it is given, comes back as the answer the first true one is — the
 * line the log gets. A screen that would not go out is the report this exists
 * for, and the reader needs to know which of the four said so and which window
 * said it: the switch is the person's own, a fullscreen is what a film looks
 * like, and only the client's inhibitor is the one worth acting on. */
static bool idle_quiet(struct wm *wm, char *why, size_t length) {
	if (why != NULL) {
		why[0] = '\0';
	}
	char who[64] = "";
	if (wm->idle_inhibited) {
		idle_say(why, length, "the inhibitor switch");
		return true;
	}
	if (idle_inhibitor_visible(wm, who, sizeof(who))) {
		if (why != NULL) {
			snprintf(why, length, "the idle inhibitor of %s", who);
		}
		return true;
	}
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (client->state == WINDOW_FULLSCREEN
				&& client_visible(wm, client)) {
			if (why != NULL) {
				snprintf(why, length, "the fullscreen window %s",
					idle_window_name(client));
			}
			return true;
		}
		if (rule_inhibits(wm, client)) {
			if (why != NULL) {
				snprintf(why, length, "an inhibit_idle rule for %s",
					idle_window_name(client));
			}
			return true;
		}
	}
	return false;
}

/* The one answer, for both things that ask it: the session's own timers below
 * and the `ext-idle-notify-v1` clients (a locker, a daemon). `set_inhibited()`
 * is idempotent, so this is safe wherever the answer can change — a window
 * mapping, a workspace switch, a focus, a fullscreen, input — and the reset of
 * the clients' timers happens only on a real change. */
void idle_sync(struct wm *wm) {
	if (wm->idle_notifier == NULL) {
		return;
	}
	char why[96] = "";
	bool quiet = idle_quiet(wm, why, sizeof(why));
	wlr_idle_notifier_v1_set_inhibited(wm->idle_notifier, quiet);
	// The answer is the same one the timers below ask when they fire, so the
	// change is said here: what a lock screen or a window's own inhibitor does
	// to the session's clock is visible at the moment it does it, and not only
	// when the clock next comes round
	idle_say_quiet(wm, why);
}

/* The panels out, or back. A screen the file switched off (`monitor ... off`)
 * is not ours to wake: it has no scene output and no place in the layout, and
 * `monitor on` is what brings it back. */
static void idle_dpms_set(struct wm *wm, bool dark) {
	if (wm->idle_dark == dark) {
		return;
	}
	wm->idle_dark = dark;

	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->off) {
			continue;
		}
		if (dark) {
			struct wlr_output_state state;
			wlr_output_state_init(&state);
			wlr_output_state_set_enabled(&state, false);
			if (!wlr_output_commit_state(output->wlr_output, &state)) {
				wlr_log(WLR_ERROR, "wet: cannot put out the output %s",
					output->wlr_output->name);
			}
			wlr_output_state_finish(&state);
			output->idle_dark = true;
			continue;
		}
		if (!output->idle_dark) {
			continue;
		}
		output->idle_dark = false;
		output_enable(wm, output);
		// What the panel holds is the frame it was put out on: the whole
		// screen is drawn again, or a client that scrolled meanwhile shows
		// what it looked like before
		if (output->scene_output != NULL) {
			pixman_region32_t damage;
			pixman_region32_init_rect(&damage, output->box.x, output->box.y,
				(unsigned)output->box.width, (unsigned)output->box.height);
			wlr_scene_output_damage(output->scene_output, &damage);
			pixman_region32_fini(&damage);
		}
	}

	// A screen that went away while the session was dark was not brought back,
	// because a panel lit in the dark is the compositor lighting the room: it
	// comes here, on the wake, when drawing is what the person asked for

	// A screen that went away while the session was dark was not brought back,
	// because a panel lit in the dark is the compositor lighting the room: it
	// comes here, on the wake, when drawing is what the person asked for
	if (!dark) {
		outputs_revive(wm);
	}

	wlr_log(WLR_INFO, "wet: idle: the screens are %s", dark ? "dark" : "back");
}

static int idle_timer_expire(void *data) {
	struct idle_timer *timer = data;
	struct wm *wm = timer->wm;

	// A locked session has nothing left to lock: the commands (`swaylock` and
	// whatever a file put beside it) wait for the next quiet period instead of
	// running every timeout over a screen that is already locked. The panels
	// still go out — a locked screen that blanks is what a laptop does
	if (wm->lock != NULL && !timer->dpms) {
		wl_event_source_timer_update(timer->source, timer->timeout);
		return 0;
	}

	// Somebody asked for quiet: the clock starts again instead of letting go
	// the moment the inhibitor does, which is what makes a video that ends
	// leave the screens on until the person has been away for the whole
	// timeout
	char why[96] = "";
	if (idle_quiet(wm, why, sizeof(why))) {
		// The answer is logged when it *changes*: a clock that fires every five
		// minutes over the same film has nothing new to say, and a log full of
		// the same line is a log nobody reads
		idle_say_quiet(wm, why);
		wl_event_source_timer_update(timer->source, timer->timeout);
		return 0;
	}
	// Nothing is quiet any more, so the line that said what was is a lie from
	// here on
	idle_say_quiet(wm, "");
	if (timer->dpms) {
		wlr_log(WLR_INFO, "wet: idle: %d ms of quiet, the panels go out",
			timer->timeout);
		idle_dpms_set(wm, true);
		return 0;
	}
	if (timer->command[0] != '\0') {
		spawn_command(timer->command);
	}
	return 0;
}

/* The timers, from the config: one per line, armed as they are made. Called at
 * startup and on a reload, and a reload that takes `idle_dpms` away brings the
 * screens back — the file is the whole answer to what the session does when it
 * is quiet. */
void idle_reload(struct wm *wm) {
	struct idle_timer *timer, *next;
	wl_list_for_each_safe(timer, next, &wm->idle_timers, link) {
		wl_list_remove(&timer->link);
		wl_event_source_remove(timer->source);
		free(timer);
	}
	wl_list_init(&wm->idle_timers);

	for (int i = 0; i < wm->config.idle_count; i++) {
		const struct idle_timer_config *line = &wm->config.idle[i];
		timer = calloc(1, sizeof(*timer));
		if (timer == NULL) {
			continue;
		}
		timer->wm = wm;
		timer->timeout = line->timeout;
		snprintf(timer->command, sizeof(timer->command), "%s", line->command);
		timer->source = wl_event_loop_add_timer(
			wl_display_get_event_loop(wm->display), idle_timer_expire, timer);
		if (timer->source == NULL) {
			free(timer);
			continue;
		}
		wl_list_insert(wm->idle_timers.prev, &timer->link);
		wl_event_source_timer_update(timer->source, timer->timeout);
		wlr_log(WLR_INFO, "wet: idle: \"%s\" runs after %d ms",
			line->command, line->timeout);
	}

	if (wm->config.idle_dpms > 0) {
		timer = calloc(1, sizeof(*timer));
		if (timer != NULL) {
			timer->wm = wm;
			timer->timeout = wm->config.idle_dpms;
			timer->dpms = true;
			timer->source = wl_event_loop_add_timer(
				wl_display_get_event_loop(wm->display), idle_timer_expire,
				timer);
			if (timer->source == NULL) {
				free(timer);
			} else {
				wl_list_insert(wm->idle_timers.prev, &timer->link);
				wl_event_source_timer_update(timer->source, timer->timeout);
				wlr_log(WLR_INFO, "wet: idle: the panels go out after %d ms",
					wm->config.idle_dpms);
			}
		}
	} else {
		// No line, no dark screens: a reload that drops the key gives back the
		// desktop it was hiding
		idle_dpms_set(wm, false);
	}
	// The rules were copied into the WM before this ran, so a file that added
	// or dropped an `inhibit_idle` line is the answer from here on
	idle_sync(wm);
}

static void handle_inhibitor_destroy(struct wl_listener *listener, void *data) {
	struct idle_inhibitor *watch =
		wl_container_of(listener, watch, destroy);
	wlr_log(WLR_INFO, "wet: idle: %s lets its idle inhibitor go", watch->who);
	wl_list_remove(&watch->link);
	wl_list_remove(&watch->destroy.link);
	free(watch);
}

/* The manager goes with the display, and wlroots asserts that nobody is left
 * listening to it: the listener above is taken off here, before the assert */
static void handle_inhibit_destroy(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, idle_inhibit_destroy);
	wl_list_remove(&wm->idle_new_inhibitor.link);
	wl_list_remove(&wm->idle_inhibit_destroy.link);
}

static void handle_new_inhibitor(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, idle_new_inhibitor);
	struct wlr_idle_inhibitor_v1 *inhibitor = data;

	struct idle_inhibitor *watch = calloc(1, sizeof(*watch));
	if (watch == NULL) {
		return;
	}
	watch->inhibitor = inhibitor;
	// Who took it and whether it counts *now*: an inhibitor on a window that
	// is not drawn is kept and asked again when the window is, so this is the
	// first answer and the changes come from `idle_sync()`
	bool drawn = inhibitor_surface_visible(wm, inhibitor->surface,
		watch->who, sizeof(watch->who));
	if (watch->who[0] == '\0') {
		snprintf(watch->who, sizeof(watch->who),
			"a surface with no window");
	}
	wlr_log(WLR_INFO, "wet: idle: %s takes an idle inhibitor (%s)",
		watch->who, drawn ? "the window is drawn"
			: "the window is not drawn, so it does not count yet");
	watch->destroy.notify = handle_inhibitor_destroy;
	wl_signal_add(&inhibitor->events.destroy, &watch->destroy);
	wl_list_insert(&wm->idle_inhibitors, &watch->link);
}

bool idle_init(struct wm *wm) {
	wl_list_init(&wm->idle_timers);
	wl_list_init(&wm->idle_inhibitors);

	wm->idle_notifier = wlr_idle_notifier_v1_create(wm->display);
	if (wm->idle_notifier == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the idle notifier");
		return false;
	}
	wm->idle_inhibit = wlr_idle_inhibit_v1_create(wm->display);
	if (wm->idle_inhibit == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the idle inhibitor");
	} else {
		wm->idle_new_inhibitor.notify = handle_new_inhibitor;
		wl_signal_add(&wm->idle_inhibit->events.new_inhibitor,
			&wm->idle_new_inhibitor);
		wm->idle_inhibit_destroy.notify = handle_inhibit_destroy;
		wl_signal_add(&wm->idle_inhibit->events.destroy,
			&wm->idle_inhibit_destroy);
	}
	wm->idle_timer = wl_event_loop_add_timer(
		wl_display_get_event_loop(wm->display), handle_idle_expiry, wm);
	if (wm->idle_timer == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the idle timer");
		return false;
	}
	return true;
}

void idle_activity(struct wm *wm) {
	if (wm->idle_notifier == NULL || wm->seat == NULL) {
		return;
	}
	wlr_idle_notifier_v1_notify_activity(wm->idle_notifier, wm->seat);

	// The screens come back with the first thing anybody does, and every timer
	// starts over: the same keystroke is what both a locker and the panels wait
	// for
	idle_dpms_set(wm, false);
	struct idle_timer *timer;
	wl_list_for_each(timer, &wm->idle_timers, link) {
		wl_event_source_timer_update(timer->source, timer->timeout);
	}
	idle_sync(wm);
}

void idle_inhibit_toggle(struct wm *wm) {
	idle_inhibit_set(wm, !wm->idle_inhibited);
}

void idle_inhibit_set(struct wm *wm, bool on) {
	if (wm->idle_notifier == NULL) {
		return;
	}
	if (on == wm->idle_inhibited) {
		return;
	}
	wm->idle_inhibited = on;
	// The switch is one of the answers `idle_sync()` OR-s together: the rules
	// and a client's own inhibitor are the others, and the switch does not
	// take them away — it adds `idle_inhibit` ms on top of them
	idle_sync(wm);
	// The clock only runs while the switch is on, and a file that asks for 0 is
	// a switch that stays where it was put
	int timeout = wm->config.idle_inhibit;
	if (wm->idle_timer != NULL) {
		wl_event_source_timer_update(wm->idle_timer,
			on && timeout > 0 ? timeout : 0);
	}
	if (on && timeout > 0) {
		wlr_log(WLR_INFO, "wet: the idle inhibitor is on for %d ms",
			timeout);
	} else {
		wlr_log(WLR_INFO, "wet: the idle inhibitor is %s",
			on ? "on" : "off");
	}
	// The dots on every screen: the bar is where the switch is visible
	infobar_idle(wm);
}
