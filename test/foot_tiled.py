#!/usr/bin/env python3
"""A tiled foot fills its tile, border to border.

This is the capture from 13 November made into a test. Four foot windows in the
tile layout, all with the border drawn where the layout put it, and a strip of
wallpaper inside every frame: the border was right and the window inside it was
not. The compositor was not constraining anything wrong — foot was rounding
itself down, and the reason is in foot.ini: `resize-by-cells` constrains a
window to multiples of its cell size, and that "only applies to floating
windows. Sizes of maximized, tiled or fullscreen windows will not be
constrained". A window that is never told it is tiled is a floating window to
foot, whatever the compositor thinks.

So the assertion is the box foot was configured to, on a real client:

* the last column of the box, just inside the border, is foot's own background
  (0xff00ff in the config file below, a colour nothing else draws): the surface
  reaches the frame on the right;
* the last row of the box, again just inside the border, is the same colour: it
  reaches the frame at the bottom as well;
* the corner where the two meet is the colour too, which is the two axes
  together;
* and the frame itself is where the tile is — the border's own column and row —
  so a window that fills the wrong box cannot pass by drawing further out.

With the tiled state not sent, the surface stops before those edges (measured:
of a 786x586 box, 784x578 drawn, so 2px of wallpaper at the right and 8px at the
bottom) and the first two assertions read the backdrop instead. That is the
mutation.

foot is given its own config file, so neither the font nor the colours of a
person's foot.ini can change what the pixels are, and `sleep` keeps the terminal
empty — the assertions are away from the cursor and the text anyway.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
FOOT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

BORDER = 7
# The tile is the whole output (one window), so the box is the output less the
# border on each side
BOX_X, BOX_Y = BORDER, BORDER
BOX_W, BOX_H = WIDTH - 2 * BORDER, HEIGHT - 2 * BORDER

BACKGROUND = (0, 255, 0)
FOOT_BACKGROUND = (255, 0, 255)
FOCUSED = (0, 84, 120)

# The border is where the capture stops: a single foot is the only tiled window
# here, and the frame has to be drawn for that edge to mean anything
CONFIG = """\
border = %d
gaps = 0
shadow = 0
smart_border = 0
layout = tile
""" % BORDER

FOOT_INI = """\
[main]
font=monospace:size=10
pad=0x0
[colors-dark]
background=ff00ff
foreground=ffff00
"""


def pump(compositor, x, y, want, what):
    """The frame in which one pixel is what the scenario means.

    foot has a window of its own to draw before it is the size the layout asks
    for, so the capture is taken when the pixel says it is done rather than a
    fixed time after the map.
    """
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


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["NEW_WM_CONFIG"] = path

    foot_ini = os.path.join(directory, "foot.ini")
    with open(foot_ini, "w") as file:
        file.write(FOOT_INI)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s -c %s sleep 60" % (FOOT, foot_ini))
        compositor.ok("wait_mapped 1")

        # The pixel that only turns when foot has filled the tile: the last
        # column of its box, one pixel inside the border
        image = pump(compositor, BOX_X + BOX_W - 1, BOX_Y + BOX_H // 2,
                     FOOT_BACKGROUND, "foot at the right edge of its box")

        # The other axis, and the corner the two share
        check_pixel(image, BOX_X + BOX_W // 2, BOX_Y + BOX_H - 1,
                    "foot at the bottom edge of its box", want=FOOT_BACKGROUND)
        check_pixel(image, BOX_X + BOX_W - 1, BOX_Y + BOX_H - 1,
                    "foot in the box's bottom right corner",
                    want=FOOT_BACKGROUND)

        # ...and the frame is where the layout put it: a window that drew past
        # the tile would fail these
        check_pixel(image, BOX_X + BOX_W, BOX_Y + BOX_H // 2,
                    "the right border on the tile's edge", want=FOCUSED)
        check_pixel(image, BOX_X + BOX_W // 2, BOX_Y + BOX_H,
                    "the bottom border on the tile's edge", want=FOCUSED)
        check_pixel(image, WIDTH - 1, HEIGHT // 2, "the output's last column",
                    want=FOCUSED)

    print("foot_tiled: a tiled foot fills its tile, border to border")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("foot_tiled", main))
