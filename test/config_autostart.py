#!/usr/bin/env python3
"""`exec` lines: programs that start with the compositor, once.

An exec line is the config asking for a window before anyone presses a key, so
the assertion is the same one a spawn has: a window that is on screen without a
scenario having started it. Two lines, in file order, and the second one's window
is the one on top — the order is part of what the file says.

`reload` reads the file again and must not run them again: the line the second
file has would put a white window over the blue one if it did. The check is that
the blue window is still what the corner shows.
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
BIG_W, BIG_H = 200, 150
SMALL_W, SMALL_H = 120, 100

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
BLUE = (0, 0, 255)
WHITE = (255, 255, 255)

# The second line waits a moment: the lines are started in order, but two
# clients started at the same time map in whichever order the machine gives them,
# and the one on top would be the last to map rather than the last in the file
FIRST = """\
exec = %s --size %dx%d --color ff0000
exec = sh -c 'sleep 1; exec %s --size %dx%d --color 0000ff'
""" % (CLIENT, BIG_W, BIG_H, CLIENT, SMALL_W, SMALL_H)

# The line a reload would run if exec lines were applied again
SECOND = """\
exec = %s --size %dx%d --color ffffff
""" % (CLIENT, BIG_W, BIG_H)


def pump(compositor, x, y, want, what):
    """The frame in which the pixel is what the scenario means."""
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        compositor.ok("settle")
        frame = compositor.dump("-")
        if pixel(frame, x, y) == tuple(want):
            return frame
    raise fx.ScenarioError("%s: (%d, %d) never became %r" % (what, x, y, want))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(FIRST)
    os.environ["NEW_WM_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # Both windows land at the output's corner, so the second line's window
        # is the one on screen, and the first one's red is past its edge. The
        # window's colour is not the wallpaper's: a pump that waited for the
        # backdrop would pass without anything having run
        first = pump(compositor, 100, 75, RED,
                     "the window the first exec line started")
        check_pixel(first, 100, 75, "the first exec line's window", want=RED)
        frame = pump(compositor, 100, 75, BLUE,
                     "the window the second exec line started")
        check_pixel(frame, SMALL_W + 10, 50,
                    "the first exec line's window below the second",
                    want=RED)

        # The same file with one line: if a reload ran it, a 200x150 white window
        # would cover the blue one
        with open(path, "w") as file:
            file.write(SECOND)
        compositor.ok("reload")
        compositor.ok("settle")
        settled = compositor.dump("-")
        check_pixel(settled, 100, 75, "the corner after the reload", want=BLUE)

    print("config autostart: exec lines start with the compositor, and only then")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("config_autostart", main))
