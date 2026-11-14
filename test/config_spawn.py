#!/usr/bin/env python3
"""`bind super+return = spawn <command>`: a key that runs a program.

A binding that runs a command is the one action whose effect is outside the
compositor entirely, so the assertion is a window that did not exist before the
key was pressed and does after it. The command line is the test client with its
own arguments, which makes the check as exact as a spawn can be: the window's
size and colour are what the config said to run.

Two keys run two different command lines, and both windows land at the output's
corner in the fixture (a floating window is placed by `move` there, not by the
compositor), so the one that ran last is the one on screen. That is the assertion:
red, then green with red still visible past its edge — the green window is 120 px
wide because its own command said so — then red again, which is the third
spawn and not a redraw of the first.
"""

import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
BIG_W, BIG_H = 200, 150
SMALL_W, SMALL_H = 120, 100

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
GREEN = (0, 255, 0)
FOCUSED = (0, 84, 120)


def spawn(compositor, key, x, y, want, what):
    """Presses the key and waits for the window it runs to be drawn there."""
    compositor.ok("key %s" % key)
    for _ in range(100):
        compositor.ok("settle")
        frame = compositor.dump("-")
        if pixel(frame, x, y) == tuple(want):
            return frame
    raise fx.ScenarioError("%s: nothing was drawn at (%d, %d)" % (what, x, y))


def main():
    import tempfile

    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("bind super+return = spawn %s --size %dx%d --color ff0000\n"
                   % (CLIENT, BIG_W, BIG_H))
        file.write("bind super+e = spawn %s --size %dx%d --color 00ff00\n"
                   % (CLIENT, SMALL_W, SMALL_H))
        # The window a key spawns is checked by its border, and it is the only
        # tiled one on its workspace
        file.write("smart_border = 0\n")
    os.environ["NEW_WM_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # Nothing is on screen: neither key has a default binding
        empty = compositor.dump("-")
        check_pixel(empty, 100, 75, "the screen before any key",
                    want=BACKGROUND)

        red = spawn(compositor, "return", 100, 75, RED, "Super+Return")
        check_pixel(red, 100, 75, "the window Super+Return ran", want=RED)
        # The border is drawn outside the window, and this one is at the output's
        # corner: its left and top edges are off-screen, so the focused colour is
        # on its right edge
        check_pixel(red, BIG_W + 1, 75, "the spawned window's border",
                    want=FOCUSED)

        # The other key's command: a smaller window of another colour, on top of
        # the first one, which is still visible past its edge
        green = spawn(compositor, "e", 100, 75, GREEN, "Super+e")
        check_pixel(green, 100, 75, "the window Super+e ran", want=GREEN)
        check_pixel(green, SMALL_W + 10, 50,
                    "the red window past the green one's edge", want=RED)

        # The first key again: a third window, red and on top
        again = spawn(compositor, "return", 100, 75, RED, "Super+Return, again")
        check_pixel(again, 100, 75, "the third spawned window", want=RED)
        check_pixel(again, SMALL_W + 10, 50,
                    "the third window, over the green one", want=RED)

    print("config spawn: a key that runs a command puts its window on screen")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("config_spawn", main))
