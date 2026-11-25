/* The arrangements: one function per layout, and the two pieces of arithmetic
 * they share.
 *
 * `arrange()` in wm.c owns the parts a layout is not: which windows are in the
 * layout at all (the workspace on screen, this output, not floating, not waiting
 * for a title, normal state), the stack, the frames and `state`. A layout here is
 * only "given these windows, these are their boxes" — so a new one is a file and
 * a row in the table, not a branch in the one function.
 *
 * `LAYOUT_FLOAT` is deliberately not one of these: it gives no boxes at all, and
 * `arrange()` keeps what the windows have (see the float box rules in wm.c).
 */

#pragma once

#include <stdbool.h>

#include "config.h"
#include "wm.h"

/* The area a layout works in: the output's usable box less `out_gaps`, or a box
 * of no size when the output has nothing to give. */
struct wlr_box layout_box(struct wm *wm, struct output *output);

/* Share `height` between `count` tiles with `gap` pixels between them, the
 * remainder going to the first ones. The last tile ends at the edge, which is
 * what keeps a stack from leaving a one-pixel line of backdrop at the bottom. */
int layout_share(int height, int gap, int count, int index);

/* Place every window this output has on it, the way `layout` says. */
void layout_apply(enum layout layout, struct wm *wm, struct output *output);

/* `tile`: the master column on the left at `mfact` with `nmaster` windows, the
 * rest in equal rows on the right. dwl's `tile()`. */
void layout_tile(struct wm *wm, struct output *output);

/* `monocle`: every window takes the whole area, so the focused one is the one
 * seen. dwl's `monocle()`. */
void layout_monocle(struct wm *wm, struct output *output);

/* `grid`: the same windows in equal cells, `ceil(sqrt(n))` columns, filled left
 * to right and top to bottom — a tile for a workspace where no window is more
 * important than another. */
void layout_grid(struct wm *wm, struct output *output);

/* `deck`: the master column as `tile` has it, and the rest as a deck of cards in
 * the area beside it — every window the whole area, each one a step further
 * down-right, so the ones behind still show their corner. */
void layout_deck(struct wm *wm, struct output *output);
