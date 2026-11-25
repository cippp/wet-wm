#!/usr/bin/env python3
"""A window that comes back from `float` joins at the end of the tiling order.

The list the layout walks is the order the windows arrived in, and a window that
floats is skipped by the layout without leaving that list. So putting it back in
the same place made a window floated out of the master column come back to the
master column — every other tile moved twice, out and back, for a float that was
supposed to leave the rest of the layout alone. The window that leaves `float`
now goes to the end of the order instead: the windows that stayed keep the slots
they had.

The scene: three tiled windows, the newest in the master column and the other two
in the stack. The master is floated with `Super+f` and put back with `Super+f`:
the master that stayed is still the master, the row that was on top is still on
top, and the window that came back is the bottom row — not the column. `zoom` on
it still works, because `client_is_master()` and `zoom()` read the same list.

What it catches: the join left where the window was (`the master after the round
trip` is the window that came back), and a join at the end that does not move the
list — `zoom` then asks the list its question and gets the old answer.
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
MAGENTA = (255, 0, 255)

CONFIG = """\
layout = tile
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
        windows[" ".join(fields[fields.index("title") + 1:])] = {
            "box": (x, y, width, height),
            "floating": fields[6] == "float",
        }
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
                              ("ff00ff", "three")):
            compositor.spawn_client("%s --size 300x200 --color %s --title %s"
                                    % (CLIENT, colour, title))
        compositor.ok("wait_mapped 3")
        compositor.ok("settle")

        frame = compositor.dump("-")
        check_pixel(frame, 200, 150, "the master", want=MAGENTA)
        check_pixel(frame, 600, 150, "the top row", want=BLUE)
        check_pixel(frame, 600, 450, "the bottom row", want=RED)

        # The master floats: its column goes to the window that was on top
        compositor.ok("focus 3")
        compositor.ok("key f")
        compositor.ok("settle")
        frame = compositor.dump("-")
        # ...and the float itself is over the top of the column, so the master
        # is read lower down
        check_pixel(frame, 200, 500, "the master after the float", want=BLUE)
        check_pixel(frame, 600, 300, "the row that widened", want=RED)

        # ...and comes back: at the end of the order, so the master stays put
        compositor.ok("focus 3")
        compositor.ok("key f")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check_pixel(frame, 200, 500, "the master after the round trip",
                    want=BLUE)
        check_pixel(frame, 600, 150, "the row that was on top, still on top",
                    want=RED)
        check_pixel(frame, 600, 450, "the window that came back, at the end",
                    want=MAGENTA)
        boxes = state(compositor)
        expect(boxes["two"]["box"] == (0, 0, 440, 600),
               "state has the master at %r" % (boxes["two"]["box"],))
        expect(boxes["one"]["box"] == (440, 0, 360, 300)
               and boxes["three"]["box"] == (440, 300, 360, 300),
               "state has the rows at %r and %r"
               % (boxes["one"]["box"], boxes["three"]["box"]))
        expect(not boxes["three"]["floating"],
               "the window that came back is still floating")

        # The list moved, so the layout's own question (`is this the master?`)
        # agrees with it: zoom on the window that came back takes the column
        compositor.ok("focus 3")
        compositor.ok("key super+return")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check_pixel(frame, 200, 150, "the master after zoom", want=MAGENTA)
        check_pixel(frame, 600, 150, "the window zoom pushed out", want=BLUE)

        if compositor.process.poll() is not None:
            raise fx.ScenarioError("the compositor exited: %s"
                                   % compositor.log_tail())

    print("tile_from_float: a window that comes back from float joins at the "
          "end of the order")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("tile_from_float", main))
