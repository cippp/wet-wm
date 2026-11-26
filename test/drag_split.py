#!/usr/bin/env python3
"""`alt` and the right button on a tiled window moves the split, not the window.

A tiled window has no edges of its own: the layout gives it a box on every
arrange, so a resize of one is a resize the next arrange would take back — which
is why this compositor used to float the window on that press, the surprise the
line is about. What a person dragging there asks for is the line between the
master column and the stack, dwl's `mfact`: the window stays in its tile and the
column grows or shrinks under the pointer.

Two tiled windows, the master at 55% (dwl's start), and one drag of the split
from the middle to 600 of the 800 px:

    before                     after
    +-----+-------+            +-----------+---+
    |blue | red   |            |   blue    |red|
    +-----+-------+            +-----------+---+

What it reads: `mfact` in the state after the release, that both windows are
still `tile` and none of them is a float, and the pixels — the master covers the
place the stack had, and the stack is where the master used to be.

What it catches: the press that floats the window (the state says `float` and
the tiling becomes one window over the whole output), and `mfact` written
without an arrange (the state moves, the pixels do not).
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

SPLIT = 600

CONFIG = """\
layout = tile
gaps = 0
out_gaps = 0
border = 0
titlebar = none
shadow = 0
radius = 0
snap = 0
animations = 0
background = #00ff00
"""


def lines(compositor):
    with open(os.path.join(compositor.runtime, "wet", "state")) as file:
        return file.read().splitlines()


def mfact(compositor):
    for line in lines(compositor):
        words = line.split()
        if words[:2] == ["workspace", "1"]:
            return int(words[words.index("mfact") + 1])
    raise fx.ScenarioError("the state has no workspace 1")


def tiled(compositor):
    """Every window as `client <id> <tile|float>`, in the order of the state."""
    return ["client %s %s" % (line.split()[1], line.split()[6])
            for line in lines(compositor) if line.startswith("client ")]


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        compositor.ok("spawn_client %s --size 200x150 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("spawn_client %s --size 200x150 --color 0000ff" % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check_pixel(frame, 200, 300, "the master's side", want=BLUE)
        check_pixel(frame, 600, 300, "the stack's side", want=RED)

        # The right button with the modifier, on the master: the split is what
        # moves, and the drag takes it to 600 px
        compositor.ok("pointer_press 200 300 right super")
        compositor.ok("pointer_motion %d 300" % SPLIT)
        compositor.ok("pointer_release right")
        compositor.ok("settle")

        if sorted(tiled(compositor)) != ["client 1 tile", "client 2 tile"]:
            raise fx.ScenarioError("the drag took a window out of the tiling: %r"
                                   % (tiled(compositor),))
        if mfact(compositor) != 75:
            raise fx.ScenarioError("mfact after the drag is %d, not 75"
                                   % mfact(compositor))

        frame = compositor.dump("-")
        check_pixel(frame, 500, 300,
                    "the master grew over the place the stack had", want=BLUE)
        check_pixel(frame, 200, 300, "the master is still the master",
                    want=BLUE)
        check_pixel(frame, 700, 300, "the stack moved to the right",
                    want=RED)

    os.environ.pop("WET_CONFIG", None)
    print("drag_split: `alt` and the right button on a tile moves the split, "
          "and the window stays tiled")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("drag_split", main))
