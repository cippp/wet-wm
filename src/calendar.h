/*
 * The calendar: a month of days, drawn by the WM, opened by a press on the
 * infobar module `infobar_calendar` names.
 *
 * It is the notification plate's sibling and not a client: a tree of the WM's
 * own, above the bar and the windows, put away when a press lands outside it.
 * The month is the one the clock is in when it is opened — the days come from
 * the machine's own local time, so this is a calendar and not another command
 * whose output a person has to phrase.
 */
#pragma once

#include <stdbool.h>

struct wm;
struct output;
struct wlr_box;

/* Open the calendar over `anchor` — the module's slot — or put it away when it
 * is already up. `output` is the screen the press was on: the popup is above or
 * below the bar and kept inside that screen. Nothing happens in a build with no
 * font, which is the same as a bar with no text */
void calendar_toggle(struct wm *wm, struct output *output,
		const struct wlr_box *anchor);

/* A left press at layout coordinates, while the calendar may be up: true when
 * the press was the popup's. Inside it does nothing, outside it takes the popup
 * down — and either way the press is not passed on, because a menu that leaves a
 * press to the window under it is a press the person did not mean */
bool calendar_click(struct wm *wm, double x, double y);

/* Off the screen now: the reload path, where the bar the popup hangs from is
 * built again */
void calendar_close(struct wm *wm);
