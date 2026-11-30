#!/usr/bin/env python3
"""A minimized window stays off the screen across a workspace round trip.

The infobar's cell is the window's only picture while it is minimized, and
`workspace_switch()` is what puts the windows of a workspace in the scene. It
used to turn on the group of every window of the workspace being shown, asking
`mapped` and the workspace and nothing else — so a window minimized on the
second workspace was drawn again by leaving it and coming back: a picture of a
window that nothing else knew about, with no bar over it, a cell press that
changed nothing and no input, since the rest of the compositor still read
`client->minimized`. The `!minimized` in that condition is this scenario.

What it does, on a session that floats everything (the bar's minimize button is
only drawn when the press would work) with the infobar at the bottom:

* three windows on the first workspace, then the second workspace's dot;
* a window opens there and is minimized: its place is the backdrop and the bar
  has a cell on it — a square in the slot colour, one per minimized window;
* the third workspace's dot, then the second's again: the place is still the
  backdrop and the cell is still the one, so the round trip changed nothing;
* and a press on the cell brings the window back where it was, which is what
  says the state was kept rather than lost.

The dots and the cell are found from the plate in the frame rather than from
arithmetic on the cell count: the plate grows by a cell when a window is
minimized, so it starts further left and every dot with it.

The mutation is the `!minimized` taken out of `workspace_switch()`: the window
is drawn again after the round trip and the place reads its colour.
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
DOT = ICON // 3
DOT_GAP = ICON // 6
PADDING = ICON // 8
THICKNESS = ICON + 2 * PADDING
DOTS = 9 * DOT + 8 * DOT_GAP
PLATE = (29, 32, 33)
SLOT = (70, 72, 73)

BACKGROUND = (0, 255, 0)
WINDOW = (255, 0, 0)

WIN_X, WIN_Y = 400, 250
WIN_W, WIN_H = 200, 150

CONFIG = """\
layout = float
infobar = bottom
border = 4
animations = 0
background = #00ff00
"""


def plate_left(frame):
    """Where the plate starts, scanned in a row of its own above the dots."""
    y = HEIGHT - THICKNESS + 1
    for x in range(WIDTH):
        if pixel(frame, x, y) == PLATE:
            return x
    raise fx.ScenarioError("no infobar plate at the bottom: row %d is empty"
                           % y)


def dot_centre(frame, index):
    x = plate_left(frame) + PADDING + (index - 1) * (DOT + DOT_GAP) + DOT // 2
    return x, HEIGHT - THICKNESS + (THICKNESS - DOT) // 2 + DOT // 2


def cell_centre(frame):
    """The middle of the only cell: after the dots and the gap the row starts
    with, a square of `icon_size`"""
    return (plate_left(frame) + PADDING + DOTS + ICON // 2 + ICON // 2,
            HEIGHT - THICKNESS + THICKNESS // 2)


def workspace(compositor, index):
    frame = compositor.dump("-")
    at = dot_centre(frame, index)
    compositor.ok("pointer_press %d %d left" % at)
    compositor.ok("pointer_release left")
    time.sleep(0.2)
    compositor.ok("settle")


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
        for index in (1, 2, 3):
            compositor.spawn_client(
                "%s --size 300x200 --color %02x%02x00"
                % (CLIENT, 0x30 * index, 0x30 * index), control=True)
            compositor.ok("wait_mapped %d" % index)
        compositor.ok("settle")

        workspace(compositor, 2)
        compositor.spawn_client("%s --size %dx%d --color ff0000"
                                % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 4")
        compositor.ok("move 4 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("focus 4")
        compositor.ok("key n")
        time.sleep(0.3)
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2, BACKGROUND,
              "the minimized window's place")
        at = cell_centre(frame)
        check(frame, at[0], at[1], SLOT, "the cell the bar grew")

        # The round trip: off to the third workspace and back to the second
        workspace(compositor, 3)
        workspace(compositor, 2)
        frame = compositor.dump("-")
        check(frame, WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2, BACKGROUND,
              "the minimized window's place after the round trip")
        at = cell_centre(frame)
        check(frame, at[0], at[1], SLOT, "the cell after the round trip")

        # And the state was kept, not lost: the cell brings the window back
        compositor.ok("pointer_press %d %d left" % at)
        compositor.ok("pointer_release left")
        time.sleep(0.3)
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2, WINDOW,
              "the window the cell brought back")

    print("minimize_workspace: a minimized window is not drawn again by "
          "leaving and coming back to its workspace")


main()
