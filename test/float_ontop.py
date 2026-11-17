#!/usr/bin/env python3
"""`float_ontop`: a floating window stays above the tiling without the focus.

Two windows on a tiled workspace, the second one floated: it keeps the box the
layout gave it, the first one takes the whole area. The focus goes back to the
tiled window, and the floating one is still drawn — over the tiling when the
option is on, under it when it is off, which is the stack this WM has always had.

What it catches: a floating window that sinks under the tiling while the option
is on (the raise that follows the focus being the only one), and an option that
does nothing because the stack is only rebuilt when a window maps.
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

CONFIG = """layout = tile
gaps = 0
smart_border = 0
"""

MAGENTA = (255, 0, 255)
BLUE = (0, 0, 255)

# A point inside the box the floating window kept: the second column is where the
# stack goes, and the tiled window takes the whole output once it floats
OVER = (500, 300)


def pump(compositor, want, what, timeout=10):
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
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff00ff" % CLIENT,
                                control=True)
        compositor.ok("wait_mapped 1")
        compositor.spawn_client("%s --size 200x150 --color 0000ff" % CLIENT,
                                control=True)
        compositor.ok("wait_mapped 2")

        # The second window floats where the stack had put it, and the first one
        # is laid out again over the whole output
        compositor.ok("key f")
        # A floating window is placed where nothing else decides (a cascade in
        # the corner); this is the box the stack gave it, which is where the
        # tiled window ends up
        compositor.ok("move 2 400 200")
        compositor.ok("focus 1")
        pump(compositor, MAGENTA, "the focus on the tiled window, the option off")

        # ...and with the option on, the floating window is drawn above it. The
        # config file is read by `reload` and not by a watcher
        with open(path, "w") as file:
            file.write(CONFIG + "float_ontop = 1\n")
        compositor.ok("reload")
        pump(compositor, BLUE,
             "the floating window above the tiled one, the option on", timeout=15)

        # The focus moving away does not change which of the two is above: the
        # tiled window gets the border and the keyboard, and the float keeps the
        # stack it was given
        compositor.ok("focus 2")
        compositor.ok("focus 1")
        pump(compositor, BLUE, "the stack after the focus moves twice")

    print("float_ontop: a floating window is drawn above the tiling while the "
          "focus is on a tiled one")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("float_ontop", main))
