#!/usr/bin/env python3
"""A popup near the bottom edge is flipped up, and it follows the window.

dwl's `tests/scenarios/popup_unconstrain.yaml`: a menu placed below a window that
sits near the bottom of the output has half of itself off-screen, so the
compositor has to move it up (FLIP_Y) — the whole 300x200 menu is counted, and a
popup that was not flipped shows only the 50 rows that fit.

The second half is the one this port adds, because it is where the two
compositors differ: a popup's place is computed once, from where the window was
at its first commit, and a window that moves afterwards keeps the popup where it
was relative to *it*. A window that moves down with a menu open then has the menu
under the screen edge, because nobody recomputed anything. dwl recomputes the
constraint whenever it applies a window's geometry (its `output_configure_scene`
loop over the popups), with the same box the first commit used: the output's box
moved into the window's coordinates.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, region_pixels

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 300, 200

RED = (255, 0, 0)
BLUE = (0, 0, 255)
GREEN = (0, 255, 0)

# The menu is the size of the window and hangs below it, aligned to its left
# edge, which is what `--popup-outside` asks the positioner for: the whole of it
# is 300x200 pixels on screen
FULL = WIN_W * WIN_H


def count_red(image):
    """Pixels that are the menu: bright red and nothing else."""
    return sum(1 for (_, _, pixel) in region_pixels(image, (0, 0, WIDTH, HEIGHT))
               if pixel[0] >= 150 and pixel[1] <= 90 and pixel[2] <= 90)


def main():
    # The defaults, and the session's own file kept out of the run: the layout
    # is float, so `move` is where the window stays. No bar: the menu's rows
    # and the window's place are read in the window's own box, and a bar would
    # cover part of the menu above it
    directory = tempfile.mkdtemp()
    os.environ["WET_CONFIG"] = os.path.join(directory, "config")
    with open(os.environ["WET_CONFIG"], "w") as file:
        file.write("# the defaults: floating windows, no bar\n"
                   "titlebar = none\n")

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("set_wallpaper solid 00ff00")
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff --popup"
                      " --popup-outside --popup-color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_popups 1")

        # Near the bottom: 350 + 200 leaves 50 rows of the menu on screen, so it
        # has to be flipped up, to 150..350
        compositor.ok("move 1 250 350")
        compositor.ok("settle")
        flipped = compositor.dump("-")

        # ...and near the top the same menu fits below the window, so the flip
        # is the constraint's answer and not a fixed position
        compositor.ok("move 1 250 50")
        compositor.ok("settle")
        below = compositor.dump("-")

    red = count_red(flipped)
    if red < FULL - 500:
        raise fx.ScenarioError(
            "the flipped menu is %d px, expected about %d: the window sits at "
            "y=350 with a 200 px menu below it, so 150 rows of it are off the "
            "screen" % (red, FULL))
    check_pixel(flipped, 400, 250, "the menu above the window, inside the flip",
                want=RED)
    check_pixel(flipped, 400, 450, "the window where it was moved", want=BLUE)
    check_pixel(flipped, 400, 580, "the screen below the window: no menu there",
                want=GREEN)

    red = count_red(below)
    if red < FULL - 500:
        raise fx.ScenarioError(
            "the menu below the window is %d px, expected about %d: at y=50 "
            "there is room for it under the window, so it is not flipped"
            % (red, FULL))
    check_pixel(below, 400, 350, "the menu below the window", want=RED)
    check_pixel(below, 400, 100, "the window above it", want=BLUE)

    print("popup_unconstrain: a menu near the edge is flipped up, and it is "
          "placed again when the window moves")


sys.exit(fx.run("popup_unconstrain", main))
