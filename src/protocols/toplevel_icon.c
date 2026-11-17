/*
 * xdg-toplevel-icon-v1: a window says what it would like to be drawn as.
 *
 * An icon belongs to a window, not to a surface: the client hands one over for
 * a toplevel and can change or withdraw it at any time, and the compositor keeps
 * it for the places that show a window's face — a taskbar, a switcher, a title
 * bar. This compositor has none of those yet, which is why the manager is here
 * and the icons are not kept: the protocol's own answer, "no preference", is
 * what a client gets from a compositor that does not ask for sizes
 * (`wlr_xdg_toplevel_icon_manager_v1_set_sizes()` is not called), and a window
 * that has no name to show is drawn the way it was before.
 *
 * It still has to exist. foot asks for the global before it draws and warns
 * when it is missing, because the icon is also what a compositor puts in a
 * window's own decoration; a terminal with a warning in its first line is a
 * terminal whose screen the person has to read around.
 */
#include "../wm.h"

#include <wlr/types/wlr_xdg_toplevel_icon_v1.h>

#include "protocols.h"

bool toplevel_icon_init(struct wm *wm) {
	wm->toplevel_icon.manager =
		wlr_xdg_toplevel_icon_manager_v1_create(wm->display, 1);
	if (wm->toplevel_icon.manager == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create xdg-toplevel-icon");
		return false;
	}
	return true;
}
