/*
 * The launcher's menu: the plate a `menu` binding opens — a field, and the
 * desktop's entries in the order `lib/menu` scores them as they are typed.
 *
 * It is the calendar's sibling and not a client: a tree of the WM's own, above
 * everything, and while it is open every key is its own. An entry is a line: the
 * entry's `Icon=` from the session's theme, as tall as the line, and its name
 * after it; what the row's `Exec` says is run the way a `bind` runs its command.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <xkbcommon/xkbcommon.h>

struct wm;
struct wlr_keyboard;

/* Open the menu on the screen of the window with the focus, or put it away when
 * it is up. Nothing happens in a build with no font, which is the same as a
 * bar with no text */
void menu_open(struct wm *wm);

/* Off the screen now: `Escape`, a press outside it, a row that ran, and the
 * reload path, where the entries and the config that named them are read again */
void menu_close(struct wm *wm);

/* One frame of the plate's slide, and whether it has another one to go: called
 * with the bar's and the windows' own frames, from the output's frame handler.*/
bool menu_update(struct wm *wm);

/* The keys the menu answers as symbols — Escape, Return, BackSpace and the two
 * arrows — and false for every other one, which is a letter's business or
 * nobody's. False when the menu is closed, so a caller may ask unconditionally.
 * The keyboard's handler and the control channel's `key` both go through here,
 * so a scenario's key is the key a person presses */
bool menu_press(struct wm *wm, xkb_keysym_t sym);

/* The characters a key made, in the field: the filter runs again and the list is
 * drawn from its first row. Also the control channel's `type`, the one way to put
 * text in the field in a session with no input device */
void menu_type(struct wm *wm, const char *text);

/* A key, while `menu_open()` has it: true when the key was the menu's, which is
 * every key while it is open. `pressed` is the event's state — a release is
 * swallowed and does nothing — and `keycode` is the evdev one plus the
 * protocol's eight, the number the keyboard's xkb state reads */
bool menu_key(struct wm *wm, struct wlr_keyboard *keyboard, uint32_t keycode,
		bool pressed);

/* The pointer moved to layout coordinates, while the menu may be up: the row
 * under it becomes the chosen one, so the band the keyboard moves is the band the
 * pointer moves too, and a plate opened by a click already shows the row the click
 * landed on. True when the chosen row changed (and the plate was drawn again) */
bool menu_hover(struct wm *wm, double x, double y);

/* A left press at layout coordinates, while the menu may be up: true when the
 * press was the menu's. Inside it picks the row under the pointer, outside it
 * takes the plate down — and either way the press is not passed on */
bool menu_click(struct wm *wm, double x, double y);
