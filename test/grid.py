#!/usr/bin/env python3
"""`grid`: equal cells, and nothing the master column's settings can move.

The layout is the square root of the count, rounded up, filled left to right and
top to bottom. Three properties, each of which is a way this goes wrong:

* four windows are a 2x2 of equal cells, and a fifth makes three columns with the
  last row only as full as it is — the count decides the shape, not the order the
  windows mapped in;
* the cells are shared down to the pixel, so the last column ends on the output's
  edge instead of leaving a line of backdrop (800 in three is 267/267/266);
* `mfact` and `nmaster` are the master column's, and a grid has no master: the two
  keys change nothing here, while on `tile` they are the whole layout.

What it catches: `grid_columns()` one off (four windows in a column of four), the
cell width divided without the remainder (`the last column is short`), and a grid
that reads `mfact` (the `key l` frame differs).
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
YELLOW = (255, 255, 0)
MAGENTA = (255, 0, 255)
WHITE = (255, 255, 255)

CONFIG = """\
layout = grid
gaps = 0
border = 0
titlebar = none
"""


def state(compositor):
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        lines = file.read().splitlines()
    windows = {}
    for line in lines:
        fields = line.split()
        if fields[0] != "client":
            continue
        at = fields.index("geom")
        x, y = (int(v) for v in fields[at + 1].split(","))
        width, height = (int(v) for v in fields[at + 2].split("x"))
        windows[" ".join(fields[fields.index("title") + 1:])] = (x, y, width,
                                                                height)
    return windows


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for colour, title in (("ff0000", "one"), ("0000ff", "two"),
                              ("ffff00", "three"), ("ff00ff", "four")):
            compositor.spawn_client("%s --size 300x200 --color %s --title %s"
                                    % (CLIENT, colour, title))
        compositor.ok("wait_mapped 4")
        # `layout` answers when the arrange it runs has acked, so the frame
        # below is the grid and not the map's first frame
        compositor.ok("layout grid")
        compositor.ok("settle")

        # Four windows: 2x2, the newest in the first cell
        frame = compositor.dump("-")
        check_pixel(frame, 200, 150, "the first cell", want=MAGENTA)
        check_pixel(frame, 600, 150, "the second cell", want=YELLOW)
        check_pixel(frame, 200, 450, "the third cell", want=BLUE)
        check_pixel(frame, 600, 450, "the fourth cell", want=RED)
        boxes = state(compositor)
        expect(set(boxes.values()) == {(0, 0, 400, 300), (400, 0, 400, 300),
                                       (0, 300, 400, 300),
                                       (400, 300, 400, 300)},
               "the four cells are not a 2x2 of 400x300: %r" % (boxes,))

        # The master column's two settings are not this layout's: the boxes are
        # the same after either key
        compositor.ok("key l")
        frame = compositor.dump("-")
        check_pixel(frame, 600, 150, "the second cell after setmfact",
                    want=YELLOW)
        expect(state(compositor) == boxes,
               "setmfact moved the grid: %r" % (state(compositor),))
        compositor.ok("key i")
        compositor.ok("settle")
        expect(state(compositor) == boxes,
               "incnmaster moved the grid: %r" % (state(compositor),))

        # A fifth window: three columns, and 800 in three is 267/267/266
        compositor.spawn_client("%s --size 300x200 --color ffffff --title five"
                                % CLIENT)
        compositor.ok("wait_mapped 5")
        compositor.ok("layout grid")
        frame = compositor.dump("-")
        check_pixel(frame, 100, 100, "the first of three columns", want=WHITE)
        check_pixel(frame, 400, 100, "the second", want=MAGENTA)
        check_pixel(frame, 650, 100, "the third, the narrow one", want=YELLOW)
        check_pixel(frame, 100, 400, "the second row", want=BLUE)
        check_pixel(frame, 400, 400, "and its second cell", want=RED)
        compositor.ok("settle")
        boxes = state(compositor)
        expect(set(boxes.values()) == {(0, 0, 267, 300), (267, 0, 267, 300),
                                       (534, 0, 266, 300), (0, 300, 267, 300),
                                       (267, 300, 267, 300)},
               "the five cells are not 267/267/266 twice: %r" % (boxes,))

        # The whole output of a workspace with one window
        compositor.ok("workspace 2")
        compositor.spawn_client("%s --size 300x200 --color 00ffff --title six"
                                % CLIENT)
        compositor.ok("wait_mapped 6")
        compositor.ok("layout grid")
        frame = compositor.dump("-")
        check_pixel(frame, 400, 300, "one window fills the grid", want=(0, 255,
                                                                       255))

        if compositor.process.poll() is not None:
            raise fx.ScenarioError("the compositor exited: %s"
                                   % compositor.log_tail())

    print("grid: equal cells from the count, and the master column's settings "
          "leave it alone")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("grid", main))
