/* The table the layouts are looked up in, and the arithmetic they share. */

#include "layout/layout.h"

struct wlr_box layout_box(struct wm *wm, struct output *output) {
	struct wlr_box box = output->usable;
	if (box.width <= 0 || box.height <= 0) {
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &box);
	}
	if (box.width <= 0 || box.height <= 0) {
		return (struct wlr_box){0};
	}
	box.x += wm->out_gaps;
	box.y += wm->out_gaps;
	box.width -= 2 * wm->out_gaps;
	box.height -= 2 * wm->out_gaps;
	if (box.width <= 0 || box.height <= 0) {
		return (struct wlr_box){0};
	}
	return box;
}

int layout_share(int height, int gap, int count, int index) {
	if (count <= 0) {
		return height;
	}
	int available = height - gap * (count - 1);
	if (available < count) {
		available = count;
	}
	int each = available / count;
	int extra = available % count;
	return each + (index < extra ? 1 : 0);
}

/* One row per layout, in the order of `enum layout`. FLOAT has no entry: the
 * callers never ask a layout for boxes it does not give, and a hole here is what
 * makes that a crash instead of a workspace that quietly does nothing. */
static void (*const arrangements[])(struct wm *, struct output *) = {
	[LAYOUT_TILE] = layout_tile,
	[LAYOUT_MONOCLE] = layout_monocle,
	[LAYOUT_GRID] = layout_grid,
	[LAYOUT_DECK] = layout_deck,
};

void layout_apply(enum layout layout, struct wm *wm, struct output *output) {
	if (layout < 0 || (size_t)layout >= sizeof(arrangements) / sizeof(arrangements[0])) {
		return;
	}
	void (*arrange)(struct wm *, struct output *) = arrangements[layout];
	if (arrange != NULL) {
		arrange(wm, output);
	}
}
