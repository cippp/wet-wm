/*
 * The bar's modules: a command and a clock, and its last line on the bar.
 *
 * `module = <name> <ms> <command>` runs the command every `ms` through
 * `/bin/sh -c`, takes the last line it printed, and hands it to the bar, which
 * draws it in the slot after the icons. The compositor keeps no state about what
 * the command means: the line it printed is the whole of what it knows, which is
 * why a clock, a battery and a VPN status are lines of config and not code.
 *
 * A run is a child of the compositor with its own pipe. A command still running
 * when its next tick comes is killed and the slot keeps what it last showed; a
 * command that cannot be started or prints nothing leaves an empty slot, and
 * the bar is drawn either way. Nothing here blocks the event loop: the read is
 * an fd source and the reap is a SIGCHLD source, and only the module's own pids
 * are waited for.
 */
#pragma once

#include <stdbool.h>

struct wm;

/* Start the clocks the config names and a bar can draw: a new bar is a new set
 * of runs, so this is also the reload path. Nothing is started for a session
 * with no bar, or with one at a left or right edge — a line of text does not fit
 * across a plate `icon_size` thick, and a command whose output nobody sees is a
 * fork the session pays for nothing. */
void modules_start(struct wm *wm);

/* Kill what is running and drop the clocks, without drawing anything */
void modules_finish(struct wm *wm);

/* The last line module `index` printed, empty when it has none */
const char *modules_text(struct wm *wm, int index);
