#!/usr/bin/env python3
"""A drag across the seam snaps against the screen the pointer ends on.

A floating window released near an edge covers that half (or quarter) of the
screen — that is the snap. A drag that goes from one screen to the next ends
with the pointer on the second one, and the window's corner is still on the
first for most of the way: the snap read the screen of the *corner*, so the
half it computed was the far half of the screen the window came from, and the
window jumped back there instead of staying where it was being dragged.

The scene: two screens side by side, one window tiled on the first. It is
dragged with the modifier (which makes it a float) onto the second screen and
released near that screen's left edge. The snap gives it the left half of the
second screen, drawn there, and leaves the first one empty.

What it catches: the snap asking the window's corner which screen it is on —
the window ends up covering the right half of the screen it came from, a screen
away from the pointer.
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
SECOND = (640, 480)
SNAP = 24

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)

CONFIG = """\
layout = tile
gaps = 0
out_gaps = 0
border = 0
titlebar = none
shadow = 0
radius = 0
snap = %d
background = #00ff00
""" % SNAP


def state(compositor):
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        lines = file.read().splitlines()
    for line in lines:
        fields = line.split()
        if fields[0] != "client":
            continue
        at = fields.index("geom")
        x, y = (int(v) for v in fields[at + 1].split(","))
        width, height = (int(v) for v in fields[at + 2].split("x"))
        return {"output": fields[5], "x": x, "y": y,
                "width": width, "height": height}
    raise fx.ScenarioError("no client in the state: %r" % lines)


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    first = "HEADLESS-1"

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("add_output %d %d" % SECOND)

        compositor.spawn_client("%s --size 300x200 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        check_pixel(compositor.dump(first), WIDTH // 2, HEIGHT // 2,
                    "the window on the first screen", want=RED)

        # Dragged onto the second screen and let go next to its left edge
        compositor.ok("pointer_press %d %d left super shift" % (WIDTH // 2,
                                                              HEIGHT // 2))
        compositor.ok("pointer_motion %d 300" % (WIDTH // 2 + 100))
        compositor.ok("pointer_motion %d 300" % (WIDTH + SNAP // 2))
        compositor.ok("pointer_release left")
        # `state` is written by an arrange, and the snap is not one
        compositor.ok("layout tile")
        compositor.ok("settle")

        window = state(compositor)
        expect(window["output"] == "HEADLESS-2",
               "the window is not on the screen the pointer was on: %r"
               % window)
        expect(window["x"] == WIDTH and window["y"] == 0,
               "the snap did not give the left half of the second screen: %r"
               % window)
        expect(window["width"] == SECOND[0] // 2
               and window["height"] == SECOND[1],
               "the snap did not fill the left half of the second screen: %r"
               % window)

        frame = compositor.dump("HEADLESS-2")
        check_pixel(frame, 4, SECOND[1] // 2, "the left half of the second "
                    "screen", want=RED)
        check_pixel(frame, SECOND[0] - 4, SECOND[1] // 2, "the right half of "
                    "the second screen", want=BACKGROUND)
        frame = compositor.dump(first)
        check_pixel(frame, WIDTH // 2, HEIGHT // 2, "the screen it left",
                    want=BACKGROUND)

    print("drag_snap_output: a drag across the seam snaps against the screen "
          "the pointer ends on")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("drag_snap_output", main))
