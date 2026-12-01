#!/usr/bin/env python3
"""A popup's content is rounded like a window's: `radius`, from the config.

The report this comes from: a browser's tab preview and a menu came out square
while the window they hung over was rounded — a popup was the one surface on
screen that did not follow `radius`, so the only rounding a menu had was the one
its own toolkit drew (and a client that draws none left a square sheet of
blurred backdrop under it).

The radii belong to the scene, which is what lays the popup out and knows the box
the positioner gave it (`wlr_scene_set_popup_corner_radii()`): a menu may draw its
whole content in a subsurface — Firefox does — and rounding the popup's own empty
placeholder would leave the menu square. The scene gives the radii to the buffers
that reach the popup's edges, which is the same rule a window's content gets, so
the scenario runs twice: the menu in the popup's own surface, and the menu in a
subsurface with a transparent placeholder in the popup.

The probe is the corner of the menu: nothing is drawn outside the arc, so the
corner pixel is what is under the menu — the window, which it is over — while the
middle of the arc and the inside are the menu's colour. Without the radii the
corner is the menu itself, which is the mutation this scenario is for (drop the
call in `effects_refresh()`).
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_X, WIN_Y, WIN_W, WIN_H = 250, 200, 300, 200
MENU_W, MENU_H = 200, 100
RADIUS = 12

WINDOW = (0x00, 0x00, 0xff)
MENU = (0xff, 0x00, 0x00)

# The menu sits on the window's top-left corner, so its corners are over the
# window and not over the wallpaper
MENU_RIGHT = WIN_X + MENU_W
MENU_BOTTOM = WIN_Y + MENU_H

CASES = [
    ("the menu in the popup's own surface", ""),
    ("the menu in a subsurface", " --popup-subsurface"),
]


def capture(extra):
    """One compositor, one menu over a window, and the frame it draws."""
    directory = tempfile.mkdtemp()
    os.environ["WET_CONFIG"] = os.path.join(directory, "config")
    with open(os.environ["WET_CONFIG"], "w") as file:
        # A window's radius and a menu's are the same number: it is one setting
        file.write("radius = %d\n" % RADIUS)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("set_wallpaper solid ffffff")
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff --popup"
                      " --popup-color ff0000 --popup-size %dx%d%s"
                      % ((CLIENT, WIN_W, WIN_H, MENU_W, MENU_H) + (extra,)))
        compositor.ok("wait_popups 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")
        return compositor.dump("-")


def main():
    for label, extra in CASES:
        frame = capture(extra)

        # The menu is where the positioner asked for it, over the window's corner
        check_pixel(frame, WIN_X + MENU_W // 2, WIN_Y + MENU_H // 2,
                    "%s: its middle" % label, want=MENU)
        # Its corner: the arc cuts the menu away, and the window behind is what
        # is left ... for all four corners, which says the radii are the whole
        # popup's and not one corner of it
        check_pixel(frame, WIN_X, WIN_Y, "%s: its own corner" % label,
                    want=WINDOW)
        check_pixel(frame, WIN_X + 2, WIN_Y + 2,
                    "%s: the corner just past its edge" % label, want=WINDOW)
        check_pixel(frame, MENU_RIGHT - 1, WIN_Y,
                    "%s: the top-right corner" % label, want=WINDOW)
        check_pixel(frame, WIN_X, MENU_BOTTOM - 1,
                    "%s: the bottom-left corner" % label, want=WINDOW)
        check_pixel(frame, MENU_RIGHT - 1, MENU_BOTTOM - 1,
                    "%s: the bottom-right corner" % label, want=WINDOW)
        # ...and the radius is a rounded corner, not a corner that ate the menu
        check_pixel(frame, WIN_X + RADIUS, WIN_Y + RADIUS,
                    "%s: the middle of the arc" % label, want=MENU)
        check_pixel(frame, WIN_X + 40, WIN_Y + 2,
                    "%s: the menu along its top edge" % label, want=MENU)

    print("popup corner: a menu follows radius = %d, all four corners, in a"
          " surface and in a subsurface" % RADIUS)


if __name__ == "__main__":
    main()
