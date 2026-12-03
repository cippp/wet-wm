/*
 * The protocols the compositor answers itself: a client asks for the global
 * before it draws anything, and every one of them is a name resolved once at
 * startup. One file per family, because a family has its own policy and its own
 * questions; `wm.h` stays what every file of wet shares, and these need only
 * the display and the seat.
 */
#ifndef WET_PROTOCOLS_H
#define WET_PROTOCOLS_H

#include <stdbool.h>
#include <stddef.h>

struct wm;
struct wlr_surface;

/* The clipboard: wl_data_device_manager (a copy, a paste, a drag) and
 * wp_primary_selection (the middle button's paste). */
bool clipboard_init(struct wm *wm);

/* xdg-activation-v1: a window asks to be brought forward, with a token wlroots
 * has already checked. */
bool activation_init(struct wm *wm);

/* A token for the program a launcher is about to start: made here (no client
 * has had any input to point at), put in the pool of tokens a client may
 * activate with, and given to the child as `XDG_ACTIVATION_TOKEN`. The token is
 * the one this WM holds until it is used or the next launch takes its place, so
 * a window that arrives without the focus having been anywhere near it comes up
 * focused. False when the token could not be made, and the caller then starts
 * the program without one, which is a window like any other. */
bool activation_token_make(struct wm *wm, char *out, size_t outlen);

/* cursor-shape-v1: a client asks for the pointer's shape by name, instead of
 * drawing its own cursors. */
bool cursor_shape_init(struct wm *wm);

/* xdg-toplevel-icon-v1: a window says what it would like to be drawn as. The
 * global is all this compositor has for it (no bar, no switcher), and clients
 * that ask for it do not warn. */
bool toplevel_icon_init(struct wm *wm);

/* text-input-v3: a client's input fields, told which surface the keyboard's
 * focus is on. No input method is connected, so nothing is composed. */
bool text_input_init(struct wm *wm);

/* foreign-toplevel-management-v1: the list of windows a bar, `lswt` or
 * `wlogout` reads, and the activate/close/fullscreen/maximize requests it can
 * send back. */
bool foreign_toplevel_init(struct wm *wm);

/* xdg-system-bell-v1: a window rings the bell; there is nothing here to ring. */
bool system_bell_init(struct wm *wm);

/* ext-image-copy-capture-v1: a screenshot a program asks for, of an output or —
 * through ext-foreign-toplevel-image-capture-source-v1 and the identifiers of
 * ext-foreign-toplevel-list-v1 — of one window (`grim -T`). */
bool capture_init(struct wm *wm);

/* The text input focus, sent to the inputs that own the surface: the window
 * with the focus, or none. Called from wm_set_focus(). */
void text_input_set_focus(struct wm *wm, struct wlr_surface *surface);

#endif
