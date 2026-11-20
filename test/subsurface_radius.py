#!/usr/bin/env python3
"""The corner radius belongs to the window's box, not to every buffer in it.

umbriel's `render/subsurface_corner_radius.sh` and `offset_main_surface_radius.sh`,
ported. The fork used to give all four radii to every buffer of a window's tree,
which is invisible for a window made of one buffer and wrong for a window made of
several: an inset subsurface — a video, a toolbar — came out with its own rounded
corners, a notch of the parent at a corner the client never rounded.

So the radius is applied where a buffer reaches both edges of the window's corner,
and the two cases that matters in are the two phases here:

* **a subsurface inside the window** is square at its top left, while the window's
  own corner is still rounded — the arc shows the backdrop, the inset corner does
  not show the parent;
* **a client whose title bar is a subsurface above its buffer** (the shape a
  toolkit draws with `--geometry 0,-40,400x340`) has the window's top corners in
  that subsurface: they are rounded, and the main surface's top left, which is now
  interior, is square. Rounding every buffer gets this one right by accident and
  the first phase wrong; rounding only the main surface gets the first right and
  this one wrong.

The radius is 20 px and the window is blue with a red subsurface (or red with a
green one), so a pixel 10 px into a corner is inside the arc or not without
depending on antialiasing: the probe reads the exact corner and a point inside
the arc's radius.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_X, WIN_Y = 200, 150
WIN_W, WIN_H = 400, 300

RADIUS = 20
INSIDE = RADIUS // 2

BACKGROUND = (0, 255, 0)
BLUE = (0, 0, 255)
RED = (255, 0, 0)
# The title bar's own colour, and not the backdrop's: a bar drawn in the
# background colour would make "the arc" and "no window here" one pixel
BAR = (255, 0, 255)

CONFIG = """\
layout = float
rule = umbrella-toplevel * float
border = 0
gaps = 0
out_gaps = 0
radius = %d
titlebar = none
""" % RADIUS


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    # A subsurface inside the window: a video, not a corner
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client(
            "%s --size %dx%d --color 0000ff --subsurface 100x100@150,100:ff0000"
            % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")
        image = compositor.dump("-")

        # The window's own corner: the arc, and the window inside it
        check_pixel(image, WIN_X, WIN_Y, "the window's rounded top left corner",
                    want=BACKGROUND)
        check_pixel(image, WIN_X + INSIDE, WIN_Y + INSIDE,
                    "the window just inside its arc", want=BLUE)

        # The inset one: square, so the pixel at its corner is the subsurface
        # itself and not a notch of the parent under it
        corner_x, corner_y = WIN_X + 150, WIN_Y + 100
        check_pixel(image, corner_x, corner_y,
                    "the inset subsurface's own top left corner", want=RED)
        check_pixel(image, corner_x + INSIDE, corner_y + INSIDE,
                    "inside the inset subsurface", want=RED)

    # A title bar in a subsurface above the buffer: the window's top corners are
    # the subsurface's, and the main surface is interior under it
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client(
            "%s --size %dx%d --color ff0000 --subsurface 400x40@0,-40:ff00ff"
            " --geometry 0,-40,400x340" % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")
        image = compositor.dump("-")

        # The window's box starts with the subsurface, 40 px above the surface
        top = WIN_Y
        check_pixel(image, WIN_X, top,
                    "the window's rounded corner, in the title bar's subsurface",
                    want=BACKGROUND)
        check_pixel(image, WIN_X + INSIDE, top + INSIDE,
                    "the title bar just inside its arc", want=BAR)
        check_pixel(image, WIN_X + INSIDE, top + 40 + INSIDE,
                    "the surface under the title bar", want=RED)
        # The main surface's top left is interior now, so it is square: the pixel
        # at its corner is the surface, not the bar behind it
        check_pixel(image, WIN_X, top + 40,
                    "the main surface's top left corner, which is interior",
                    want=RED)

    print("subsurface_radius: the radius rounds the window's box, not every "
          "buffer in it")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("subsurface_radius", main))
