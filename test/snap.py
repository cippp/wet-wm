#!/usr/bin/env python3
"""Super and a drag released near an edge: the window covers that half.

`snap = 20` in the config says how near the edge the pointer has to be when the
button comes up. The window is 200x150 at (100,100):

    before                  released at x=6, the left edge
    100,100 +------+        0,0 +------------+  the left half, 400x600 with the
            | red  |            |    red     |  frame on the output's edge
            +------+            +------------+

* `pointer_press 200 160 left super`, `pointer_motion 6 160`, release: the left
  half — red at (10,300), where the window was not, and backdrop on the right;
* pressing the half and letting go without moving is a click: the window is
  200x150 again, around the pointer — the pointer is at the same share of the
  window it was, so the window is at the pointer and not at (-94,100), the
  corner the drag went past;
* pressing the half and dragging away gives the window back: the drag starts
  from that box and follows the pointer from there, so moving 600 px to the
  right keeps the pointer on the window. (10,300) is backdrop again, which is
  what a compositor that never gave the box back cannot show;
* a release away from every edge — the middle of the output — leaves the window
  where the drag put it;
* two edges are a quarter: the bottom right one, and its frame on both edges.

The controls are the same points before the snap and after the drag away: a
compositor that ignored the release leaves the window covering (10,300), and one
that snapped but kept the half in place leaves it 400x600. Each step is read in
`state` as well: the box says where the window is, not only whether a pixel is
red.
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

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
FOCUSED = (0, 84, 120)

CONFIG = """\
border = 4
snap = 20
"""


def pump(compositor, x, y, want, what):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        compositor.ok("settle")
        frame = compositor.dump("-")
        if pixel(frame, x, y) == tuple(want):
            return frame
    raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                           % (what, x, y, pixel(frame, x, y), want))


def state_now(compositor):
    """Client 1's box in `state`. The file is written by an arrange and a drag
    is not one, so `layout float` and `settle` are what put the drag's result
    into it."""
    compositor.ok("layout float")
    compositor.ok("settle")
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        lines = file.read().splitlines()
    for line in lines:
        fields = line.split()
        if len(fields) > 2 and fields[0] == "client" and fields[1] == "1":
            at = fields.index("geom")
            x, y = (int(v) for v in fields[at + 1].split(","))
            width, height = (int(v) for v in fields[at + 2].split("x"))
            return x, y, width, height
    raise fx.ScenarioError("snap: client 1 is not in state: %s"
                           % "\n".join(lines))


def expect_box(compositor, want, what):
    box = state_now(compositor)
    if box != want:
        raise fx.ScenarioError("snap: %s: state geom is %r, expected %r"
                               % (what, box, want))
    return box


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("spawn_client %s --size 200x150 --color ff0000"
                      % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 100 100")
        before = compositor.dump("-")
        check_pixel(before, 200, 200, "the window at 100,100", want=RED)
        check_pixel(before, 10, 300, "the backdrop left of it", want=BACKGROUND)
        expect_box(compositor, (100, 100, 200, 119), "the window at 100,100")

        # Released near the left edge: the window takes the left half
        compositor.ok("pointer_press 200 160 left super")
        compositor.ok("pointer_motion 6 160")
        compositor.ok("pointer_release left")
        snapped = pump(compositor, 10, 300, RED, "the left half after the snap")
        check_pixel(snapped, 2, 300, "the snapped window's frame", want=FOCUSED)
        check_pixel(snapped, 700, 300, "the right half, still backdrop",
                    want=BACKGROUND)
        expect_box(compositor, (4, 35, 392, 561), "the left half after the snap")

        # A click on the half, with no motion between the press and the release:
        # the window comes back 200x150 around the pointer, which is at the same
        # share of it — the corner it had before the snap was at (-94,100), and
        # a window handed back there is one the pointer is not on
        compositor.ok("pointer_press 100 300 left super")
        compositor.ok("pointer_release left")
        click = pump(compositor, 100, 300, RED, "the window under the click")
        check_pixel(click, 10, 300, "the half the click emptied",
                    want=BACKGROUND)
        check_pixel(click, 300, 300, "past the window", want=BACKGROUND)
        expect_box(compositor, (51, 243, 200, 119),
                   "the window under the click")

        # Snapped again, then dragged away: it comes back to 200x150, from the
        # box it had before the snap (4,100, the corner pulled onto the output)
        compositor.ok("pointer_press 150 250 left super")
        compositor.ok("pointer_motion 6 250")
        compositor.ok("pointer_release left")
        pump(compositor, 10, 300, RED, "the left half, snapped again")
        expect_box(compositor, (4, 35, 392, 561),
                   "the left half, snapped again")
        compositor.ok("pointer_press 100 300 left super")
        compositor.ok("pointer_motion 700 300")
        compositor.ok("pointer_release left")
        away = pump(compositor, 700, 300, RED, "the window after the drag away")
        check_pixel(away, 10, 300, "the half it left", want=BACKGROUND)
        check_pixel(away, 2, 300, "the frame it left", want=BACKGROUND)
        check_pixel(away, 760, 500, "the output past the window",
                    want=BACKGROUND)
        expect_box(compositor, (651, 243, 200, 119),
                   "the window after the drag away")

        # The middle of the output is no edge: the window stays where it is
        compositor.ok("pointer_press 700 300 left super")
        compositor.ok("pointer_motion 400 300")
        compositor.ok("pointer_release left")
        middle = pump(compositor, 400, 300, RED, "the window in the middle")
        check_pixel(middle, 10, 10, "no snap away from the edges",
                    want=BACKGROUND)
        expect_box(compositor, (351, 243, 200, 119),
                   "the window in the middle")

        # Two edges are a quarter: the bottom right one
        compositor.ok("pointer_press 450 300 left super")
        compositor.ok("pointer_motion 795 595")
        compositor.ok("pointer_release left")
        quarter = pump(compositor, 600, 400, RED, "the bottom right quarter")
        check_pixel(quarter, 10, 10, "the rest of the output", want=BACKGROUND)
        check_pixel(quarter, 798, 598, "the quarter's frame", want=FOCUSED)
        expect_box(compositor, (404, 335, 392, 261),
                   "the bottom right quarter")

    print("snap: a release near an edge takes the half or the quarter, and a drag"
          " gives the floating box back")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("snap", main))
