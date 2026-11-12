#!/usr/bin/env python3
"""The two gaps: `out_gaps` against the output's edges, `gaps` between the tiles.

Both are the same number seen from different sides, so the scenario walks them one
at a time. `out_gaps = 20` in the config file insets the tiling area: the master's
border starts at x = 20, the backdrop shows at x = 10, and the stack moves with it.
Then `out_gaps 0` puts the tiles back against the edges, and `gaps 20` opens a
strip of backdrop between the master column and the stack.

The last step is the clamp: an `out_gaps` wider than the area leaves the windows
where they are. Without it the tiles would get a negative box and the windows
would be configured one pixel wide — which the pixels would show at (400, 300).
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

BACKGROUND = (0, 255, 0)
BLUE = (0, 0, 255)
RED = (255, 0, 0)
FOCUSED = (0, 84, 120)

CONFIG = """\
border = 4
out_gaps = 20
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


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["NEW_WM_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # The newest window is the master; the first one ends up in the stack
        compositor.spawn_client("%s --size 200x150 --color 0000ff"
                                % CLIENT, control=True)
        compositor.ok("wait_mapped 1")
        compositor.spawn_client("%s --size 200x150 --color ff0000"
                                % CLIENT, control=True)
        compositor.ok("wait_mapped 2")
        # A window maps floating and cascades; the layout is asked for
        compositor.ok("layout tile")

        inset = pump(compositor, 400, 300, RED, "the master from the config")
        check_pixel(inset, 10, 300, "the backdrop outside out_gaps",
                    want=BACKGROUND)
        check_pixel(inset, 22, 300, "the master's border at out_gaps",
                    want=FOCUSED)
        check_pixel(inset, 700, 300, "the stack moved in with it", want=BLUE)

        # No outer gap: the tiles go back against the edges
        compositor.ok("out_gaps 0")
        flush = pump(compositor, 10, 300, RED, "the master without out_gaps")
        check_pixel(flush, 700, 300, "the stack, still on the right", want=BLUE)

        # ...and a gap between the columns, which is backdrop and not a window
        compositor.ok("gaps 20")
        split = pump(compositor, 430, 300, BACKGROUND,
                     "the gap between the master and the stack")
        check_pixel(split, 418, 300, "the master's right border", want=FOCUSED)
        check_pixel(split, 700, 300, "the stack after the gap", want=BLUE)

        # An inset wider than the area: the windows keep the geometry they have
        compositor.ok("out_gaps 400")
        held = pump(compositor, 418, 300, FOCUSED,
                    "the master, held where it was")
        check_pixel(held, 700, 300, "the stack, still where it was", want=BLUE)

    print("gaps: out_gaps insets the tiles, gaps splits them, an impossible "
          "inset changes nothing")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("gaps", main))
