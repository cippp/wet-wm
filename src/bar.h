/*
 * The launcher bar: the names the config file lists, drawn as icons at one edge
 * of every output, with a click on an icon starting it.
 *
 * It is the WM's own, like the title bar and the plate a message is drawn on: a
 * scene rect for the plate and one `wlr_scene_buffer` per icon, in a tree of the
 * output's own. No layer-shell client, no protocol, no bar program.
 *
 * The names are `.desktop` ids, resolved once when the file is applied: the
 * entry's `Name` is what a tooltip would say, its `Icon` is the picture, and its
 * `Exec` is the command a click runs. A name with no file is an error that names
 * the line, and there is no bar: a bar that is silently missing an icon shows
 * nothing about the program that is not there. A name whose picture the theme
 * does not have keeps its slot as a square of the plate's colour, a shade
 * lighter: the click still starts the program, and a gap that said nothing
 * would read as a name the bar had skipped.
 *
 * The picture is rasterised once, at `icon_size`, and every output's node
 * samples the same buffer — one decoding, N screens. The wave scales the node
 * (`wlr_scene_buffer_set_dest_size()`), so no size ever means new pixels.
 */

#ifndef WET_BAR_H
#define WET_BAR_H

#include <stdbool.h>

struct wm;
struct output;
struct client;
struct wlr_box;

/* The bar a device pixel of icons asks for, and the padding around them: the
 * plate is `icon_size` plus twice the padding thick along the edge */
int bar_padding(const struct wm *wm);

/* Whether a window is drawn over `zone`: its frame — the box plus the ring and
 * the bar above it, at the box's position on screen — and not the box alone, so
 * a float parked over a plate with its title bar is a window there. The two
 * bars' auto-hide asks this of their own plate (`bar_window_on()`,
 * `infobar_window_on()`), so "a window is on it" means one thing */
bool bar_client_covers(const struct client *client,
		const struct wlr_box *zone);

/* The picture of a running window, for a bar that shows the windows and not
 * only the names the file lists: the `app_id`'s `.desktop` entry, its `Icon=`
 * looked up in the same theme the launcher's pictures come from, rasterised at
 * `icon_size`. NULL when the entry or the picture is missing — the caller draws
 * its own slot, the way the launcher does for a name with no picture. The
 * caller owns the buffer. */
struct wlr_buffer *bar_theme_icon(struct wm *wm, const char *app_id);

/* The square a name with no picture keeps on the plate, in the config's colours:
 * the taskbar's cell for a window with no icon is the same square, so the two
 * bars say "no picture" the same way */
void bar_slot_colour(const struct wm *wm, float out[4]);

/* Resolve the names the file listed and build the bar, on every output that is
 * already on. Called when the config is applied, so a reload that changes the
 * list is the same call. A name with no `.desktop` file is reported with its
 * line and leaves the session with no bar. */
void bar_start(struct wm *wm);

/* The nodes go, the pixels go. The outputs keep theirs: a bar is drawn per
 * output and removed with it. */
void bar_finish(struct wm *wm);

/* The nodes a new output draws: the plate and one node per name. False when
 * there is no bar or nothing could be made, which is a screen without a bar and
 * not an error of the output's. */
bool bar_output_add(struct wm *wm, struct output *output);
void bar_output_remove(struct output *output);

/* Place the plate and the icons again: the output moved, or its box changed */
void bar_output_place(struct wm *wm, struct output *output);

/* One frame of the slide: what the pointer and the windows say the bar should be
 * doing, and how far it has gone. True while it is still moving, which is what
 * asks for the next frame. */
bool bar_update(struct wm *wm);

/* Put the bar above the windows. The trees are made before the first client, and
 * the scene draws in insertion order, so every restack has to say this again. */
void bar_raise(struct wm *wm);

/* The window with the focus changed: send a band of light across the plate, over
 * `bar_focus_sweep` ms. Nothing when that is 0 or there is no bar. */
void bar_focus_sweep(struct wm *wm);

/* A left press at layout coordinates: true when it was on a bar, which means it
 * was on an icon and the program is starting. */
bool bar_click(struct wm *wm, double x, double y);

#endif // WET_BAR_H
