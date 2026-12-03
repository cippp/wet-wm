/*
 * The plate a session with no config file shows: what the default keys do, that
 * the launcher has a search behind a key, and the lines a file would need.
 *
 * Not a wizard and not a client: a plate of the WM's own, like the toast, with
 * a few lines of text, put away by the first key or press — because the person
 * who needs to read it is the one about to type. It never comes back in the
 * session: a config read is a config, and a reload that finds one takes the
 * plate down (`config_apply()`).
 */
#pragma once

#include <stdbool.h>

struct wm;

/* Put the plate on the screen of the first output, if the session has no config
 * at all and the build has a font. Called once, when an output is there to put
 * it on */
void welcome_show(struct wm *wm);

/* Off the screen now: a key, a press, a config read, and the reload path */
void welcome_close(struct wm *wm);

/* A press at layout coordinates, while the plate may be up: true when the press
 * was the plate's (and it is gone). The plate answers no press with anything but
 * going away */
bool welcome_click(struct wm *wm, double x, double y);
