#!/usr/bin/env python3
"""A window dragged out of the layout is dragged with its bar.

`start_drag()` makes the pressed window a float, the same tell as Super+f — but
the two paths ended differently: the float key calls `client_apply_effects()`, so
the decorations follow what the window became, while the press only called
`arrange()`. A window with `titlebar = float` therefore left the layout without
the bar a float has, and kept nothing above it until something resized it (the
resize band under the pointer, or a commit) rebuilt the frame. On the screen it
read as a window dragged by an edge it did not have a bar on.

Two tiled windows side by side, `titlebar = float`, and the master is pressed with
the modifier and moved down, so its bar has room above it. The frame is read
*before the release*: the drag is where the bar was missing.

Mutation caught: the `client_apply_effects()` on the press taken out — the strip
above the dragged window is the backdrop, not the bar.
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

RED = (255, 0, 0)
BLUE = (0, 0, 255)
# The focused border's colour, which is also the focused bar's (effects.c)
FOCUSED = (0, 84, 120)

BAR = 30
# Where the drag puts the master's box, and so where its bar lands
DRAGGED_Y = 100

CONFIG = """\
layout = tile
gaps = 0
out_gaps = 0
border = 0
titlebar = float
titlebar_height = %d
shadow = 0
radius = 0
blur = 0 0
snap = 0
background = #00ff00
""" % BAR


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("spawn_client %s --size 200x150 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("spawn_client %s --size 200x150 --color 0000ff" % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check_pixel(frame, 200, 300, "the master's half", want=BLUE)

        # The press takes the master out of the layout, and the motion drags it
        # down: the bar is above the box the drag gives it
        compositor.ok("pointer_press 200 300 left super shift")
        compositor.ok("pointer_motion 200 %d" % (300 + DRAGGED_Y))
        compositor.ok("settle")
        frame = compositor.dump("-")
        check_pixel(frame, 200, DRAGGED_Y - BAR // 2,
                    "the bar of a window dragged out of the layout",
                    want=FOCUSED)
        # The window that stayed tiled took the whole output, and it is what the
        # strip above the bar shows — the drag left it in place behind the float
        check_pixel(frame, 200, DRAGGED_Y - BAR - 5, "above that bar",
                    want=RED)
        check_pixel(frame, 200, DRAGGED_Y + 20, "the dragged window",
                    want=BLUE)

        compositor.ok("pointer_release left")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check_pixel(frame, 200, DRAGGED_Y - BAR // 2, "the bar after the release",
                    want=FOCUSED)

    print("drag_bar: a window dragged out of the layout keeps its bar")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("drag_bar", main))
