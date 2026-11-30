/*
 * `ext-idle-notify-v1`, and the one switch that keeps it quiet.
 *
 * The protocol is the compositor's to feed: a client asks for an idle
 * notification after N ms and this side calls
 * `wlr_idle_notifier_v1_notify_activity()` whenever somebody touches something.
 * Nothing here sends idle notifications *to* anybody — a notification object is
 * the client's, and what the screen does when it arrives (lock, blank, suspend)
 * is a daemon's business: `swayidle` and the lockers talk to this global rather
 * than to a compositor that grew its own screensaver.
 *
 * The inhibitor is the switch `inhibit_idle` and the infobar's dot move. It is
 * `wlr_idle_notifier_v1_set_inhibited()`, which is every notification quiet and
 * not one client's object: the person said "not now", and that is the session's
 * answer, not a program's. A screen kept awake is also a screen somebody forgets,
 * so `idle_inhibit` ms later the timer puts it out — the log says so, and the
 * dot goes back to dim.
 */

#include <stdlib.h>
#include <time.h>

#include <wayland-server-core.h>
#include <wayland-util.h>
#include <wlr/types/wlr_idle_notify_v1.h>

#include "infobar.h"
#include "wm.h"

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

bool idle_init(struct wm *wm) {
	wm->idle_notifier = wlr_idle_notifier_v1_create(wm->display);
	if (wm->idle_notifier == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot create the idle notifier");
		return false;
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
	wlr_idle_notifier_v1_set_inhibited(wm->idle_notifier, on);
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
