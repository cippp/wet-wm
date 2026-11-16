#!/usr/bin/env python3
"""`new_window`: where a window that maps joins the layout.

The tiling order is the list the layout walks, newest first: its head is the
master column, its tail the last row of the stack. The runtime's `state` file
writes that list in order, so it is what says where a window went — a capture
would say the same thing only after the configure's ack, which is a property of
the layout and not of this option.

Three windows map, and the order they are listed in is the option:

* `master`, the default: the last window is first, in the master column;
* `top`: it is second, after the master column;
* `bottom`: it is last, at the bottom of the stack.

Each setting gets a compositor of its own: the place is decided when a window
maps, so a reload cannot move the ones already there.

What it catches: an option that is read and ignored (every run lists 3, 2, 1),
the master column losing its window (`top` inserting at the head too), and a
window that is not in the list at all because the attach path was dropped.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600


def order(compositor):
    """The ids of the windows on the workspace, in the layout's order."""
    path = os.path.join(compositor.runtime, "new-wm", "state")
    with open(path) as file:
        lines = file.read().splitlines()
    return [int(line.split()[1]) for line in lines
            if line.startswith("client ") and " workspace 1 " in line]


def run(place, want):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("layout = tile\nnew_window = %s\n" % place)
    os.environ["NEW_WM_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for _ in range(3):
            compositor.spawn_client("%s --size 300x200 --color ff00ff" % CLIENT,
                                    control=True)
        compositor.ok("wait_mapped 3")

        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            compositor.ok("settle")
            got = order(compositor)
            if got == want:
                return
        raise fx.ScenarioError("new_window %s: the order is %r, not %r"
                               % (place, got, want))


def main():
    # The windows map 1, 2, 3: the last one is the one the option is about
    run("master", [3, 2, 1])
    run("top", [1, 3, 2])
    run("bottom", [1, 2, 3])

    print("new_window: master, top and bottom put a new window where the file "
          "says")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("new_window", main))
