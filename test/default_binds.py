#!/usr/bin/env python3
"""`default_binds = 0`: the keys are the file's lines, and nothing else.

The compiled table is what a file that says nothing about keys gets. A file that
writes its own table says so, and then a key nobody wrote is a key that does
nothing — which is what the person who wrote `bind ctrl+shift+space = float` and
kept pressing `alt+f` was asking for.

What it catches: an option that is read and ignored (the compiled keys are still
there), a table with no keys at all (the line the file does write stops working),
and a float that is reported as handled without a window changing anything.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

CONFIG = """layout = tile
gaps = 0
smart_border = 0
mod = alt
default_binds = 0
bind ctrl+shift+space = float
"""

MAGENTA = (255, 0, 255)

# Where the tiled window covers once the other one has floated out of the layout
OVER = (500, 300)


def refused(compositor, line):
    try:
        compositor.ok(line)
    except fx.ScenarioError as error:
        if "not handled" in str(error):
            return
        raise
    raise fx.ScenarioError("%r was handled, and the file does not bind it"
                           % line)


def pump(compositor, want, what, timeout=15):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        compositor.ok("settle")
        got = pixel(compositor.dump("-"), *OVER)
        if got == want:
            return
    raise fx.ScenarioError("%s: %r is %r, not %r"
                           % (what, OVER, got, want))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["NEW_WM_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff00ff" % CLIENT,
                                control=True)
        compositor.ok("wait_mapped 1")
        compositor.spawn_client("%s --size 200x150 --color 0000ff" % CLIENT,
                                control=True)
        compositor.ok("wait_mapped 2")

        # The compiled keys: float, which the file now gives another key, and the
        # layout, which nobody bound
        refused(compositor, "key f")
        refused(compositor, "key space")

        # The file's key is the one that works, and the window really floats:
        # the tiled one takes the whole output, and the floating one is under it
        # when the focus moves to the tiling (float_ontop is off by default)
        compositor.ok("key ctrl+shift+space")
        compositor.ok("move 2 400 200")
        compositor.ok("focus 1")
        pump(compositor, MAGENTA, "the tiled window over the floating one")

    print("default_binds: with the option off, a key the file does not write "
          "does nothing and the ones it does work")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("default_binds", main))
