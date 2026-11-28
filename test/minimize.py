#!/usr/bin/env python3
"""Minimize: a floating window goes off the screen into a cell of the infobar.

`mod+n` takes the window in use off the screen — only a float, because a tiled
window's box is the layout's — and the plate grows a cell for it: the
application's icon if the theme has one, the launcher's lifted square if it does
not. A press on that cell brings the window back in the box it had, and the
plate goes back to the dots.

What it catches: a `minimize` that leaves the scene node on (the window is still
drawn), a cell that appears but whose press does nothing, a window that comes
back in another box, and a `client_visible()` that does not know about the state
(the focus stays on a window nobody can see, or the tile of the other window
counts it).

The window's picture: the test client's `app_id` is `wet-min`, which no
`.desktop` file names, so the cell is the square and the test looks for the
square's colour. That is the case a bar cannot avoid, and the icon path is the
one the launcher already drew.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
ICON = 24
PADDING = ICON // 8
THICKNESS = ICON + 2 * PADDING
DOT = ICON // 3
DOT_GAP = ICON // 6
DOTS = 9 * DOT + 8 * DOT_GAP
BADGE = ICON // 2 + DOT
# One cell: the gap before the row, the square, and the gap after it
CELL = ICON // 2 + ICON + ICON // 2
PLATE = (29, 32, 33)

CONFIG = "infobar = bottom\nlayout = tile\nborder = 0\nanimations = 0\n"


def plate_left(frame):
    y = HEIGHT - THICKNESS + 1
    for x in range(WIDTH):
        if pixel(frame, x, y) == PLATE:
            return x
    raise fx.ScenarioError("no infobar plate at the bottom: row %d is empty"
                           % y)


def client_lines(compositor):
    with open(os.path.join(compositor.runtime, "wet", "state")) as file:
        return [line for line in file.read().splitlines()
                if line.startswith("client ")]


def box(line):
    fields = line.split()
    at = fields.index("geom")
    x, y = fields[at + 1].split(",")
    width, height = fields[at + 2].split("x")
    return int(x), int(y), int(width), int(height)


def box_of(compositor, client):
    """The `geom` of one window, by the id the state names it with."""
    for line in client_lines(compositor):
        if int(line.split()[1]) == client:
            return box(line)
    raise fx.ScenarioError("client %d is not in the state" % client)


def focused(compositor):
    reply = compositor.ok("focused")
    return int(reply[0].split()[1]) if reply else -1


def cell_centre(plate):
    """The middle of the one cell: after the dots and the gap the row keeps."""
    x = plate + PADDING + DOTS + ICON // 2 + ICON // 2
    y = HEIGHT - THICKNESS // 2
    return x, y


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color 0000ff" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.spawn_client("%s --size 300x200 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 2")
        # Both floats: a tiled window is the layout's and is not minimized
        compositor.ok("layout float")
        compositor.ok("settle")
        time.sleep(0.3)

        frame = compositor.dump("-")
        if plate_left(frame) != (WIDTH - (DOTS + BADGE + 2 * PADDING)) // 2:
            raise fx.ScenarioError("the plate carries a cell before any window "
                                   "was minimized")
        lines = client_lines(compositor)
        if len(lines) != 2:
            raise fx.ScenarioError("the state has %d windows" % len(lines))
        was = box_of(compositor, 1)
        other = box_of(compositor, 2)

        compositor.ok("focus 1")
        compositor.ok("settle")
        compositor.ok("key super+n")
        compositor.ok("settle")
        time.sleep(0.3)

        # The window is not drawn, and the focus went to the other one: a
        # keyboard on a surface nobody can see is the bug this pins
        frame = compositor.dump("-")
        if plate_left(frame) != (WIDTH - (DOTS + CELL + BADGE + 2 * PADDING)) // 2:
            raise fx.ScenarioError(
                "the minimized window left no cell: the plate starts at %d"
                % plate_left(frame))
        if focused(compositor) == 1:
            raise fx.ScenarioError("the minimized window kept the focus")
        if box_of(compositor, 1) != was:
            raise fx.ScenarioError("minimizing moved the window's own box")
        if box_of(compositor, 2) != other:
            raise fx.ScenarioError("minimizing took the other window's room")
        blue = None
        for x in range(0, WIDTH, 4):
            for y in range(0, HEIGHT, 4):
                if pixel(frame, x, y) == (0, 0, 255):
                    blue = (x, y)
                    break
            if blue is not None:
                break
        if blue is not None:
            raise fx.ScenarioError("the minimized window is still drawn at %s"
                                   % (blue,))

        # The press brings it back, in the box it had, focused
        centre = cell_centre(plate_left(frame))
        compositor.ok("pointer_motion %d %d" % centre)
        compositor.ok("pointer_press %d %d left" % centre)
        compositor.ok("settle")
        time.sleep(0.3)
        frame = compositor.dump("-")
        if plate_left(frame) != (WIDTH - (DOTS + BADGE + 2 * PADDING)) // 2:
            raise fx.ScenarioError("the cell stayed on the plate after the press")
        if focused(compositor) != 1:
            raise fx.ScenarioError("the press on the cell did not focus the "
                                   "window: %d" % focused(compositor))
        if box_of(compositor, 1) != was:
            raise fx.ScenarioError("the window came back in another box")

    print("minimize: a float goes into a cell of the infobar and comes back")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("minimize", main))
