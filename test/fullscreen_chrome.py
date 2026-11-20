#!/usr/bin/env python3
"""Fullscreen is the client's pixels and nothing else.

umbriel's `render/fullscreen_chrome.sh`, ported: a fullscreen window draws no
chrome at all — no border, no corner radius, no title bar. `fullscreen.py` holds
the geometry (the box is the output's); this is the other half, and the bar is
the one piece a frame can leave behind: `titlebar = all` puts a bar on a window
that is not floating, and a fullscreen window is the one place it must not be.

The window floats at (100, 100) with a 30 px bar above it, so the bar is on
screen rather than above the output's top edge: its rows are known, its
background is the focused ring's colour, and it writes the window's name in that
colour's opposite, which is bright.

* before fullscreen: the ring on the window's left edge, the bar's bottom row,
  and bright pixels in the bar's rows (its name);
* fullscreen: all four output corners are the window's red, the rows the bar was
  in are red too, and no bright pixel is left in them — a bar drawn and then
  covered would still show its text somewhere;
* unfullscreen brings the ring and the bar back, which is what says the state
  removed them and the client did not lose them.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_X, WIN_Y = 100, 100
WIN_W, WIN_H = 400, 300
BAR = 30

RED = (255, 0, 0)
FOCUSED = (0, 84, 120)

CONFIG = """\
layout = float
rule = umbrella-toplevel * float
bind super+f = fullscreen
border = 4
gaps = 0
out_gaps = 0
radius = 24
titlebar = all
titlebar_height = %d
""" % BAR

# The rows the bar occupies, with the window's top row left out of it
CHROME_ROWS = (WIN_Y - BAR, WIN_Y - 1)


def pump(compositor, x, y, want, what):
    """The settled frame in which one pixel is what the scenario means."""
    deadline = time.monotonic() + 10
    frame = None
    while time.monotonic() < deadline:
        compositor.ok("settle")
        frame = compositor.dump("-")
        if pixel(frame, x, y) == tuple(want):
            return frame
    seen = pixel(frame, x, y) if frame is not None else None
    raise fx.ScenarioError("%s: (%d, %d) is %r, expected %r"
                           % (what, x, y, seen, want))


def bright(image, rows):
    """The bright pixels in those rows: the bar's name, and nothing else here —
    the window is red and the bar and ring are dark blue."""
    count = 0
    for y in range(rows[0], rows[1]):
        for x in range(0, WIDTH):
            r, g, b = pixel(image, x, y)
            if r > 200 and g > 200 and b > 200:
                count += 1
    return count


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff0000"
                                % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))

        before = pump(compositor, WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2, RED,
                      "the floating window")
        check_pixel(before, WIN_X - 1, WIN_Y + WIN_H // 2,
                    "the ring on its left edge", want=FOCUSED)
        check_pixel(before, WIN_X + WIN_W // 2, WIN_Y - 1, "the bar's bottom row",
                    want=FOCUSED)
        if bright(before, CHROME_ROWS) == 0:
            raise fx.ScenarioError("the bar has no name in it before "
                                   "fullscreen, so its absence would prove "
                                   "nothing")

        compositor.ok("key super+f")
        full = pump(compositor, WIDTH // 2, HEIGHT // 2, RED,
                    "the fullscreen window")
        for x, y, what in ((0, 0, "the output's top left corner"),
                           (WIDTH - 1, 0, "the output's top right corner"),
                           (0, HEIGHT - 1, "the output's bottom left"),
                           (WIDTH - 1, HEIGHT - 1, "the output's far corner"),
                           (WIN_X - 1, WIN_Y + WIN_H // 2,
                            "where the ring was"),
                           (WIN_X + WIN_W // 2, WIN_Y - 1,
                            "where the bar's bottom row was")):
            check_pixel(full, x, y, what, want=RED)
        text = bright(full, CHROME_ROWS)
        if text != 0:
            raise fx.ScenarioError("a fullscreen window still draws chrome: "
                                   "%d bright pixels where the bar was" % text)

        compositor.ok("key super+f")
        back = pump(compositor, WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2, RED,
                    "the window after unfullscreening")
        check_pixel(back, WIN_X - 1, WIN_Y + WIN_H // 2, "the ring is back",
                    want=FOCUSED)
        if bright(back, CHROME_ROWS) == 0:
            raise fx.ScenarioError("the bar did not come back with the window")

    print("fullscreen_chrome: a fullscreen window draws no frame, no corner "
          "and no title bar")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("fullscreen_chrome", main))
