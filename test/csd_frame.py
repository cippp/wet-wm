#!/usr/bin/env python3
"""Our bar over a window that draws its own: above it, never on it.

A client that keeps its own title bar (foot's subsurfaces, GTK's header bar in
the buffer) declares a window geometry that includes it, and this compositor's
title bar is drawn in the frame *above* that box, like the ring is drawn around
it. The point of the scenery is that the two never share a pixel: the client's
own bar stays exactly what the client painted, and ours is the strip over it.

What this pins down, with the test client wearing foot's shape (`--size
300x300 --geometry 0,-30,300x270 --subsurface 300x30@0,-30:cccccc`):

* our bar is the strip above the box, in the focused border's colour;
* the client's own 30px bar is still the client's colour, untouched — the bar
  that a window draws itself is the window's, and `titlebar = all` gives it one
  more above, not one on top;
* the content under the client's bar is the client's;
* the ring goes around the whole box, so it passes beside the client's bar and
  not through it — the same reason the ring is drawn from the box and not from
  the surface (`frame_geometry.py`).

A compositor that put its bar at the top of the box instead of above it would
cover the first two rows of the client's bar: the mutation is `titlebar_box()`
answering `y = 0` instead of `-height`.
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

FOCUSED = (0, 84, 120)
BACKGROUND = (0, 255, 0)
CSD = (204, 204, 204)
MAGENTA = (255, 0, 255)

# The client's own bar: 30px in a subsurface above a 300px buffer, declared as
# part of the window's geometry — foot's shape
CSD_H = 30
BOX_W, BOX_H = 300, 300
BOX_X, BOX_Y = 200, 150
TITLEBAR = 24
BORDER = 8

CONFIG = """\
layout = float
titlebar = all
titlebar_height = %d
border = %d
background = #00ff00
""" % (TITLEBAR, BORDER)


def check(frame, x, y, want, what):
    got = pixel(frame, x, y)
    if got != want:
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client(
            "%s --size %dx%d --geometry 0,-%d,%dx%d "
            "--subsurface %dx%d@0,-%d:cccccc --color ff00ff"
            % (CLIENT, BOX_W, BOX_H, CSD_H, BOX_W, BOX_H - CSD_H,
               BOX_W, CSD_H, CSD_H), control=True)
        compositor.ok("wait_mapped 1")
        # Out of the tiling, which is what gives it a bar of ours at all
        compositor.ok("key f")
        compositor.ok("move 1 %d %d" % (BOX_X, BOX_Y))
        compositor.ok("settle")
        frame = compositor.dump()

        # Theirs first: the 30px the client painted, from end to end, still its
        # own — this is the assertion the whole scenario exists for
        for x in (BOX_X + 5, BOX_X + BOX_W // 2, BOX_X + BOX_W - 5):
            check(frame, x, BOX_Y + CSD_H // 2, CSD, "the client's own bar")
        # And the client's content under it
        check(frame, BOX_X + BOX_W // 2, BOX_Y + CSD_H + 30, MAGENTA,
              "the client's content")
        # Ours: the strip above the box, the focused border's colour
        check(frame, BOX_X + BOX_W // 2, BOX_Y - TITLEBAR // 2, FOCUSED,
              "our bar above the client's")
        # The ring passes beside the client's bar, not through it: the frame is
        # the box's, so it is outside on this row too
        check(frame, BOX_X - BORDER // 2, BOX_Y + CSD_H // 2, FOCUSED,
              "the ring beside the client's bar")

    print("csd_frame: a window's own bar survives our title bar above it")


main()
