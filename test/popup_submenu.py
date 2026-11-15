#!/usr/bin/env python3
"""A menu with a submenu: the second popup hangs off the first, and moves with it.

dwl's `tests/scenarios/popup_submenu.yaml`: a 300x200 menu over a window, and a
submenu anchored to the menu's right edge — a popup whose parent is another popup,
which is a branch of the protocol a window and its own popups never exercise. The
popup's tree is the parent of the submenu's tree, so the submenu moves with the
window for the same reason the menu does.

The second half is the one added here: the nested coordinates. The constraint a
popup is placed against is given in the root surface's space, and wlroots
subtracts each popup's offset along the chain on its own; a window that moves with
a submenu open has to move both, which is what `wlr_xdg_popup_get_toplevel_coords`
in `popup_constrain()` is for. A submenu left behind lands under the screen edge
once the window is near it.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_X, WIN_Y, WIN_W, WIN_H = 250, 200, 300, 200
# The submenu is half the menu, anchored to its top-right corner: x = the menu's
# right edge, y = the menu's top edge
MENU_RIGHT = WIN_X + WIN_W
MENU_BOTTOM = WIN_Y + WIN_H

RED = (255, 0, 0)
GREEN = (0, 255, 0)
WHITE = (255, 255, 255)


def main():
    # The defaults: a floating window, so `move` is where it stays
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = os.path.join(directory, "config")
    with open(os.environ["NEW_WM_CONFIG"], "w") as file:
        file.write("# the defaults: floating windows\n")

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("set_wallpaper solid ffffff")
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff --popup"
                      " --popup-color ff0000 --submenu 00ff00"
                      % (CLIENT, WIN_W, WIN_H))
        # Two popups: the menu and the submenu, and its own configure is a
        # roundtrip, so the count is what says both are there
        compositor.ok("wait_popups 2")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")
        first = compositor.dump("-")

        # Near the top of the output: the menu and its submenu both move, and the
        # submenu's place is computed from a popup whose place just changed
        compositor.ok("move 1 %d 50" % WIN_X)
        compositor.ok("settle")
        second = compositor.dump("-")

    # The menu over the window, and the submenu to its right
    check_pixel(first, WIN_X + 150, WIN_Y + 100, "the menu over the window",
                want=RED)
    check_pixel(first, MENU_RIGHT + 20, WIN_Y + 20, "the submenu attached to "
                "its right edge", want=GREEN)
    check_pixel(first, MENU_RIGHT + 20, MENU_BOTTOM + 100, "the wallpaper "
                "below the submenu", want=WHITE)

    # Both popups followed the window: the old places are wallpaper, the new ones
    # have the menu and the submenu
    check_pixel(second, WIN_X + 150, 100, "the menu where the window moved",
                want=RED)
    check_pixel(second, MENU_RIGHT + 20, 100, "the submenu, moved with it",
                want=GREEN)
    check_pixel(second, MENU_RIGHT + 20, MENU_BOTTOM + 100, "the submenu's old "
                "place, now wallpaper", want=WHITE)

    print("popup_submenu: a submenu hangs off its menu and follows the window")


sys.exit(fx.run("popup_submenu", main))
