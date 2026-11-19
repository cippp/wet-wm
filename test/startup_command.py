#!/usr/bin/env python3
"""`-s`: a program started with the session, once the socket is there.

dwl's `-s` is the same line the config's `exec` is, from the command line: a
window on screen before anyone presses a key. What the check needs is a client
that has to connect to this compositor — a program started before the socket
exists fails, and the window is what says it did not.

Mutations caught: `-s` parsed and never run (the output stays the backdrop); the
command run through `execvp` instead of a shell (the argument's own spaces are
one program name); the command started before the socket (the client cannot
connect and no window appears).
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
WIN_W, WIN_H = 200, 150

BACKGROUND = (0, 255, 0)
BLUE = (0, 0, 255)

# Nothing to start: what is on screen is `-s`'s and nobody else's
CONFIG = """\
background = #00ff00
"""


def pump(compositor, x, y, want, what):
    """The frame in which the pixel is what the scenario means."""
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        compositor.ok("settle")
        frame = compositor.dump("-")
        if pixel(frame, x, y) == tuple(want):
            return frame
        time.sleep(0.05)
    raise fx.ScenarioError("%s: (%d, %d) never became %r" % (what, x, y, want))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    # The line is a command line, not one program and its arguments: the spaces
    # are the shell's to split, which is why it goes through /bin/sh
    command = "%s --size %dx%d --color 0000ff" % (CLIENT, WIN_W, WIN_H)
    with fx.Compositor(EXE, WIDTH, HEIGHT,
                       args=["--test", "-s", command]) as compositor:
        frame = pump(compositor, 100, 75, BLUE,
                     "the window the -s command started")
        check_pixel(frame, 100, 75, "the -s command's window", want=BLUE)
        check_pixel(frame, WIN_W + 10, 75, "past the -s command's window",
                    want=BACKGROUND)

    print("startup command: -s starts a program with the session")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("startup_command", main))
