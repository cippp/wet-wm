#!/usr/bin/env python3
"""A floating window that closes takes nobody's place in the tiling.

A window opened from a terminal — `feh`, a file manager, the terminal's own
child — floats, and closes when the person is done with it. The terminal is where
it was: the tiling it left behind is the tiling it found, and a window in the
stack column does not move up to the master column because something that was
never tiled closed.

What it catches: the promotion in `client_destroy()` reading the head of the
client list. Under the default `new_window = master` a new floating window joins
at the head, so `clients.next == client` is true for a window the layout never
draws in the master column, and the previously focused window — the terminal the
float was opened from — is moved there. The stack column then shows the other
window, which is the reordering this scenario is about.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

RED = (255, 0, 0)
GREEN = (0, 255, 0)
BLUE = (0, 0, 255)

# One point in each column: the master is the output's 55% of the width, so 100
# is in it and 600 is in the stack, well away from the border of either
MASTER = (100, 300)
STACK = (600, 300)

# The float rule is by app_id: a window the scenario opens is not a dialog, and
# the rule is the way the fixture asks for one that floats from the start
CONFIG = """\
layout = tile
gaps = 0
smart_border = 0
rule = umbrella-float * float
"""


def expect(condition, message):
    if not condition:
        raise SystemExit("float_close: " + message)


def clients(compositor):
    """The window records of `state`, in the order the layout walks them."""
    with open(os.path.join(compositor.runtime, "wet", "state")) as file:
        return [line for line in file.read().splitlines()
                if line.startswith("client ")]


def ids(compositor):
    return [line.split()[1] for line in clients(compositor)]


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # The terminal first, then a window over it: with `new_window = master`
        # the second one is the master column and the terminal is in the stack
        compositor.spawn_client("%s --size 300x200 --color 00ff00" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        compositor.spawn_client("%s --size 300x200 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        expect(ids(compositor) == ["2", "1"],
               "the tiling order: %s" % ids(compositor))
        frame = compositor.dump("-")
        check_pixel(frame, *MASTER, "the master column", want=RED)
        check_pixel(frame, *STACK, "the terminal in the stack", want=GREEN)

        # The terminal is where the float is opened from, so it is the window the
        # focus came from: without that, the promotion has nothing to move and
        # this scenario would pass whatever `client_destroy()` did
        compositor.ok("focus 1")
        compositor.ok("settle")
        compositor.spawn_client("%s --size 200x150 --color 0000ff"
                                " --app-id umbrella-float" % CLIENT)
        compositor.ok("wait_mapped 3")
        compositor.ok("settle")
        expect(ids(compositor) == ["3", "2", "1"],
               "the order with the float on top: %s" % ids(compositor))
        expect(" float " in clients(compositor)[0],
               "the new window is not floating: %s" % clients(compositor)[0])
        expect(" focused " in clients(compositor)[0],
               "the float does not have the focus: %s"
               % clients(compositor)[0])
        frame = compositor.dump("-")
        check_pixel(frame, *MASTER, "the master column under the float", want=RED)
        check_pixel(frame, *STACK, "the terminal under the float", want=GREEN)

        # The float goes away the way a program does: the client is signalled
        compositor.ok("signal_client 3 TERM")
        time.sleep(0.2)
        compositor.ok("settle")

        expect(ids(compositor) == ["2", "1"],
               "the order after the float closed: %s" % ids(compositor))
        frame = compositor.dump("-")
        check_pixel(frame, *MASTER, "the master column after the float closed",
                    want=RED)
        check_pixel(frame, *STACK, "the terminal after the float closed",
                    want=GREEN)
        expect(" focused " in clients(compositor)[1],
               "the focus did not go back to the terminal: %s"
               % clients(compositor)[1])

    print("float_close: a floating window that closes leaves the tiling where it "
          "was")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("float_close", main))
