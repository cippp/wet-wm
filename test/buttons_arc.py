#!/usr/bin/env python3
"""The bar's buttons are the bar's shape: round, and inside its corner.

A bar with a radius is a rounded rect; its buttons were squares flush with the
bar's right end, so the last of them sat on the bar's rounded corner — a square
outline in a shape that has none, and the part of it past the arc was the arc's
to cut away. Two things come out of that: the buttons take the bar's own
rounding (up to a pill, since a button is shorter than the bar is tall), and the
row comes in from the edge by the width the arc takes away at the button's top,
so the close button is inside the corner rather than under it.

The check is the button's own bounding box:
* its corner pixel is not the button's colour — a circle misses the corner of
  the square it is written in, and a square does not;
* the row stops short of the bar's right edge — flush was the whole problem.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 400, 300
RADIUS = 20
BAR_HEIGHT = 32

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
BAR = (0, 84, 120)

CONFIG = """\
radius = %d
squircle = 1
titlebar = always
titlebar_height = %d
border = 0
shadow = 0
rule = umbrella-toplevel "*" float
titlebar_close_color = #ff0000
titlebar_max_color = #ffffff
titlebar_minimize_color = #0000ff
""" % (RADIUS, BAR_HEIGHT)


def reddish(px):
    """The button's colour at rest: the bar's own colour mixed into it, since a
    button the pointer is not on shows a fraction of its colour (see
    TITLEBAR_BUTTON_REST)"""
    return px[0] > 100 and px[1] < 60 and px[2] < 60


def box_of(frame, wanted):
    xs = [x for y in range(HEIGHT) for x in range(WIDTH)
          if wanted(pixel(frame, x, y))]
    if not xs:
        return None
    ys = [y for y in range(HEIGHT) for x in range(WIDTH)
          if wanted(pixel(frame, x, y))]
    return min(xs), min(ys), max(xs), max(ys)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.wait_mapped(1)
        compositor.ok("settle")
        # A float at 0,0 has its bar above the output, where nothing of it can
        # be read: the window is moved down first
        compositor.ok("pointer_press 100 75 left super")
        compositor.ok("pointer_motion 300 250")
        compositor.ok("pointer_release left")
        compositor.ok("settle")

        frame = compositor.dump("-")
        close = box_of(frame, reddish)
        if close is None:
            raise fx.ScenarioError("the close button is not drawn")
        left, top, right, bottom = close

        # A circle misses the corners of the square it is drawn in
        corner = pixel(frame, left, top)
        if reddish(corner):
            raise fx.ScenarioError("the close button is a square: its corner "
                                   "(%d,%d) is the button's colour" %
                                   (left, top))

        # ...and the row keeps clear of the bar's rounded end
        rows = range(top, bottom + 1)
        bar_right = max(x for y in rows for x in range(WIDTH)
                        if pixel(frame, x, y) == BAR)
        if right > bar_right - 2:
            raise fx.ScenarioError("the close button is flush with the bar's "
                                   "end: it ends at %d, the bar at %d" %
                                   (right, bar_right))

        # The bar itself is still the window's, so a button is inside it
        if left <= bar_right - WIDTH:
            raise fx.ScenarioError("the close button is not on the bar")

    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except fx.ScenarioError as error:
        print("buttons_arc: %s" % error, file=sys.stderr)
        sys.exit(1)
