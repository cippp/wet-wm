#!/usr/bin/env python3
"""A floating window dragged or resized sticks to another window and to the edge
of the work area while the button is still down.

`snap_window = 8` says how near an edge of the dragged window's frame (the
content, its border and its bar) has to come to another window's frame or to the
work area's edge. `0`, the default, is off. This is not `snap = <px>`, which
fills half the screen on a release near the output's edge: here the size does not
change on a move, and the window stops three pixels short of another window.

* with `snap_window = 0` a float dragged to 3 px from another float stays where
  the pointer put it;
* with `snap_window = 8` the same drag puts its right edge exactly on the other
  window's left edge;
* a drag whose bottom edge lands 3 px above another window's top edge snaps
  vertically too;
* a drag 5 px from the work area's left edge snaps to x = 0;
* a resize from the right edge that comes 3 px from the other window's left edge
  makes the window exactly as wide as the gap.

What it catches: the snap measured on the window's content instead of its frame
(with a bar or a border the edge stops short of the other window's visible edge),
the snap that fires on a release (the window stays moved after the button is up
in the `0` case), and a resize that moves the side the pointer is not dragging.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

RED = (255, 0, 0)
BLUE = (0, 0, 255)

BASE = """\
layout = float
border = 0
titlebar = none
shadow = 0
radius = 0
snap = 0
animations = 0
background = #00ff00
"""

# The same with a ring and a bar, so the edge that sticks is the frame's (the
# content, the border and the bar) and not the content's alone
DECORATED = """\
layout = float
border = 4
titlebar = float
titlebar_height = 20
smart_border = 0
shadow = 0
radius = 0
snap = 0
snap_window = 8
animations = 0
background = #00ff00
"""


def write_config(snap_window):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(BASE + "snap_window = %d\n" % snap_window)
    os.environ["WET_CONFIG"] = path
    return path


def windows(compositor):
    """The box (`geom`) of every client in `state`, by id."""
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        lines = file.read().splitlines()
    found = {}
    for line in lines:
        fields = line.split()
        if fields[0] != "client":
            continue
        at = fields.index("geom")
        x, y = (int(v) for v in fields[at + 1].split(","))
        width, height = (int(v) for v in fields[at + 2].split("x"))
        found[int(fields[1])] = (x, y, width, height)
    return found


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def setup(compositor):
    compositor.spawn_client("%s --size 200x150 --color ff0000" % CLIENT)
    compositor.spawn_client("%s --size 150x100 --color 0000ff" % CLIENT)
    compositor.ok("wait_mapped 2")
    compositor.ok("move 1 300 150")
    compositor.ok("move 2 100 100")
    compositor.ok("settle")


def state_now(compositor):
    # `state` is written by an arrange, and a drag is not one
    compositor.ok("layout float")
    compositor.ok("settle")
    return windows(compositor)


def main():
    # 1. snap_window = 0: the drag ends 3 px from the other float and stays there
    write_config(0)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        setup(compositor)
        compositor.ok("pointer_press 120 120 left super")
        compositor.ok("pointer_motion 167 120")
        compositor.ok("pointer_release left")
        box = state_now(compositor)[2]
        expect(box == (147, 100, 150, 100),
               "with snap_window = 0 the window should stay at 147: %r" % (box,))

    write_config(8)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        setup(compositor)

        # 3 px from the other window's left edge: its right edge goes there
        compositor.ok("pointer_press 120 120 left super")
        compositor.ok("pointer_motion 167 120")
        compositor.ok("pointer_release left")
        box = state_now(compositor)[2]
        expect(box == (150, 100, 150, 100),
               "the drag 3 px from the other float did not snap its right "
               "edge to 300: %r" % (box,))

        # 3 px above the other window's top edge, with the x ranges overlapping
        compositor.ok("move 2 350 10")
        compositor.ok("pointer_press 360 20 left super")
        compositor.ok("pointer_motion 360 57")
        compositor.ok("pointer_release left")
        box = state_now(compositor)[2]
        expect(box == (350, 50, 150, 100),
               "the drag 3 px above the other float did not snap its bottom "
               "edge to 150: %r" % (box,))

        # 5 px from the work area's left edge
        compositor.ok("move 2 200 200")
        compositor.ok("pointer_press 210 210 left super")
        compositor.ok("pointer_motion 15 210")
        compositor.ok("pointer_release left")
        box = state_now(compositor)[2]
        expect(box == (0, 200, 150, 100),
               "the drag 5 px from the work area's left edge did not snap to "
               "x = 0: %r" % (box,))

        # Resize: the right edge dragged to 3 px from the other float's left edge
        compositor.ok("move 1 300 300")
        compositor.ok("move 2 100 300")
        compositor.ok("pointer_press 200 350 right super")
        compositor.ok("pointer_motion 247 350")
        compositor.ok("pointer_release right")
        box = state_now(compositor)[2]
        expect(box == (100, 300, 200, 100),
               "the resize 3 px from the other float did not snap its right "
               "edge to 300: %r" % (box,))

    # Decorated floats: the snap is on the frame's edge (border and bar), not
    # the content's. Window 1's frame starts at 300 - 4 = 296; window 2's frame
    # is 158 px wide, so its content lands at 296 - 158 + 4 = 142. The bar is
    # above the content: the 100 px the client asked for is the frame's height,
    # so the content `state` reports is 100 - 20 = 80.
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(DECORATED)
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        setup(compositor)
        compositor.ok("pointer_press 120 120 left super")
        compositor.ok("pointer_motion 159 120")
        compositor.ok("pointer_release left")
        box = state_now(compositor)[2]
        expect(box == (142, 100, 150, 80),
               "the decorated float did not snap its frame's right edge to the "
               "other frame's left edge at 296: %r" % (box,))

    print("snap_window: a dragged or resized float sticks to another float and "
          "to the work area's edge, and 0 turns it off")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("snap_window", main))
