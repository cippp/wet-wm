/*
 * The protocols the compositor answers itself: a client asks for the global
 * before it draws anything, and every one of them is a name resolved once at
 * startup. One file per family, because a family has its own policy and its own
 * questions; `wm.h` stays what every file of new-wm shares, and these need only
 * the display and the seat.
 */
#ifndef NEW_WM_PROTOCOLS_H
#define NEW_WM_PROTOCOLS_H

#include <stdbool.h>

struct wm;

/* The clipboard: wl_data_device_manager (a copy, a paste, a drag) and
 * wp_primary_selection (the middle button's paste). */
bool clipboard_init(struct wm *wm);

#endif
