/*
 * The notification list the infobar's badge opens: the messages that have left
 * the plate, newest first.
 *
 * The plate shows one notification at a time, so a message the next one replaced
 * is gone before it was read. This keeps the last `NOTIFY_HISTORY` of them in
 * memory — no file: a message on disk is one whose action, icon and sender are
 * already gone, and its body is private — and the popup is the WM's own, like the
 * calendar's: a tree above the bar, put away by a press outside it.
 */
#pragma once

#include <stdbool.h>

struct wm;
struct output;
struct wlr_box;

/* The message that was on the plate, if it was a client's, goes into the list.
 * Called where a message leaves — the clock, a press, a client's
 * `CloseNotification`, a new message replacing it — and once at `notify_show()`
 * when there is no plate for it to leave. A message of the WM's own is not a
 * notification a person missed and is never recorded */
void history_record(struct wm *wm);

/* The badge's press: open the list over `anchor` — the badge's box — or put it
 * away when it is already up. The badge's mark is read: whatever arrived since
 * the last press is seen now. Nothing happens in a build with no font */
void history_toggle(struct wm *wm, struct output *output,
		const struct wlr_box *anchor);

/* A left press at layout coordinates while the list may be up: true when the
 * press was the list's. Inside it belongs to the popup and does nothing (the
 * rows have no action), outside it puts the popup away, and either way the press
 * is not passed on */
bool history_click(struct wm *wm, double x, double y);

/* Off the screen now: the reload path, where the bar the popup hangs from is
 * built again, and the calendar opening */
void history_close(struct wm *wm);
