/*
 * The plate a session with no config file shows: what the default keys do, that
 * the launcher has a search behind a key, and the lines a file would need.
 *
 * Not a wizard and not a client: a plate of the WM's own, like the error
 * plate — one copy per enabled output, sticky — with a few lines of text. A
 * click on any copy takes all of them off (`welcome_click()`), and a config
 * read takes them off for good (`config_apply()`). While the session has no
 * config at all, the launcher opens by itself once, with no key to press: a
 * new session has no terminal and no window, and the menu is the only way to a
 * program.
 */
#pragma once

#include <stdbool.h>

struct wm;
struct output;

/* The list of plates, before anything can show or clear one */
void welcome_init(struct wm *wm);

/* Put the signpost on every enabled output, if the session has no config at
 * all and the build has a font, and open the launcher for the session on its
 * own the first time. Called from `output_configure()` when an output is there
 * to put it on. A no-op once the session has a config or the signpost was up */
void welcome_show(struct wm *wm);

/* Off every screen now: a click on the plate, a config read, the reload path.
 * The signpost does not come back in the session */
void welcome_close(struct wm *wm);

/* Put the plates where the outputs are now: a new output, a mode change, a
 * monitor switched off or on, a layout move. A no-op while no signpost is up */
void welcome_refresh(struct wm *wm);

/* An output went away: its plate goes with it */
void welcome_output_gone(struct wm *wm, struct output *output);

/* A press at layout coordinates, while the plate may be up: true when the
 * press was on a plate (and all of them are gone). The plate answers no press
 * with anything but going away; a press elsewhere is not its own and goes on
 * to the menu or the window under it */
bool welcome_click(struct wm *wm, double x, double y);
