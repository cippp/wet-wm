#!/usr/bin/env python3
"""A drag takes the window out of the layout, and the layout lets go of it.

`start_drag()` makes the window a float on the press — the same tell as Super+f,
or the next arrange would tile it again — but it used to stop there: the
neighbours kept the boxes they had around it, so the gap it left stayed a gap,
and the window kept the frame of a tiled one (no bar and no shadow, which are what
a float has). On the screen it read as a window dragged out of a hole that
followed it.

Two tiled windows side by side, each half the output. One is dragged away:

    before                  after the drag
    +--------+--------+     +--------+  +--+
    |  red   |  blue  |     |        |  |r |   the blue one is the whole output
    +--------+--------+     |  blue  |  +--+   and the red one floats over it

What the scenario reads:

* before the drag the left half is red and the right half is blue — the layout
  is two halves, so the pixels after the drag mean what they say;
* after the press and the motion the left half is blue: the window that stayed
  tiled took the room the float left (a compositor that never rearranged keeps
  red there, or backdrop, which is the hole);
* the float is where the pointer put it, half over the blue one.

Mutation caught: the `arrange()` on the press taken out — the left half is red
under the dragged window's old box and backdrop next to it.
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

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
BLUE = (0, 0, 255)

CONFIG = """\
layout = tile
gaps = 0
out_gaps = 0
border = 0
titlebar = none
shadow = 0
radius = 0
snap = 0
background = #00ff00
"""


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
        check_pixel(frame, 600, 300, "the other half", want=RED)
        check_pixel(frame, 200, 50, "the top of the master's half", want=BLUE)

        # A drag of the master to the right: a press with the modifier and the
        # float one (`drag_float_mod`, shift by default) takes it out of the
        # layout, and the motion is the drag. Without the second modifier the
        # same press reorders the tiles and the window stays one
        compositor.ok("pointer_press 200 300 left super shift")
        compositor.ok("pointer_motion 600 300")
        compositor.ok("pointer_release left")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check_pixel(frame, 200, 300,
                    "the tiled window took the room the float left",
                    want=RED)
        check_pixel(frame, 200, 50, "and its whole height", want=RED)
        check_pixel(frame, 500, 300, "the float is where the pointer left it",
                    want=BLUE)

    print("drag_tiling: a dragged window leaves the layout and the layout "
          "rearranges around it")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("drag_tiling", main))
