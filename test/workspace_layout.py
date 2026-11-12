#!/usr/bin/env python3
"""A window on another workspace is in no column.

The layout counts the windows that are on screen and places the windows that are
mapped, and those two sets are not the same: a window sent to another workspace
stays mapped. So the count said one column while the placement walked two
windows — the second one fell into the stack branch with `count - masters` rows
to share, which is zero rows, and the division took the compositor down (the
control channel closed on the `key` that sent the window away, before any pixel
could be compared).

What is asserted is the geometry a window on its own has, on both workspaces: the
whole usable area, with the border inside it. A window in a stack column, or a
hidden window holding the master slot, would leave the right side of the screen
to the backdrop, and the last two checks are that the compositor is still there
to answer for it.

The layout belongs to the workspace (`workspace_settings.py`), so the second one is
put in tile as well: the arrangement under test is a tiled one on both, and what
is being asked is which windows a column counts.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

RED = (255, 0, 0)
BLUE = (0, 0, 255)


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = os.path.join(directory, "config")
    with open(os.environ["NEW_WM_CONFIG"], "w") as file:
        file.write("# the defaults\n")

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff0000" % CLIENT)
        compositor.spawn_client("%s --size 300x200 --color 0000ff" % CLIENT)
        compositor.ok("layout tile")
        compositor.ok("settle")

        # The master (the newest window) goes to workspace 2, which leaves one
        # window on each
        compositor.ok("focus 2")
        compositor.ok("key super+shift+2")

        compositor.ok("workspace 2")
        compositor.ok("layout tile")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check_pixel(frame, 400, 300, "the window on workspace 2", want=BLUE)
        check_pixel(frame, WIDTH - 20, 300, "workspace 2 has no stack column",
                    want=BLUE)

        compositor.ok("workspace 1")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check_pixel(frame, 400, 300, "the window left on workspace 1", want=RED)
        check_pixel(frame, WIDTH - 20, 300, "workspace 1 has no stack column",
                    want=RED)

        if compositor.process.poll() is not None:
            raise fx.ScenarioError("the compositor exited: %s"
                                   % compositor.log_tail())

    print("workspace layout: a window on another workspace takes no column "
          "here, and the compositor keeps running")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("workspace_layout", main))
