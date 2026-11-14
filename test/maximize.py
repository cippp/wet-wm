#!/usr/bin/env python3
"""Maximize, from a keybinding and from the client, and what it does with
fullscreen.

A maximized window fills the output's usable area and keeps its border — the
border is drawn outside the window, so the window's own buffer is inset by it and
the frame sits on the screen's edge. That is what the pixels say: the border's
colour at (1, 300) and (798, 598), the window's red at (400, 300), and a square
corner at (2, 2) — a maximized window has nothing to round, an arc at the screen's
edge would be the desktop showing through.

Then the two states meet: a maximized window that goes fullscreen comes back
maximized, not back to its floating box, because `previous_state` is what
unfullscreening restores. The check is the border in the corner that fullscreen
had taken away.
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
WIN_W, WIN_H = 200, 150

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
FOCUSED = (0, 84, 120)

# The frame is what the maximized window keeps, and it is the only tiled one
CONFIG = """\
border = 4
radius = 24
smart_border = 0
"""


def pump(compositor, x, y, want, what):
    """The settled frame in which one pixel is what the scenario means."""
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
        file.write(CONFIG)
    os.environ["NEW_WM_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff0000"
                                % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 1")

        before = pump(compositor, 100, 75, RED, "the window before maximizing")
        check_pixel(before, 400, 300, "the backdrop before maximizing",
                    want=BACKGROUND)

        # Super+Shift+m: the usable area, border included
        compositor.ok("key super+shift+m")
        full = pump(compositor, 400, 300, RED, "the maximized window")
        check_pixel(full, 1, 300, "the maximized window's left border",
                    want=FOCUSED)
        check_pixel(full, WIDTH - 2, HEIGHT - 2,
                    "the maximized window's far corner", want=FOCUSED)
        check_pixel(full, 2, 2, "the maximized window's square corner",
                    want=FOCUSED)

        # ...and back to the floating box
        compositor.ok("key super+shift+m")
        undone = pump(compositor, 400, 300, BACKGROUND,
                      "the window after unmaximizing")
        check_pixel(undone, 100, 75, "the window back where it was", want=RED)

        # The client's own request, the way a maximize button does
        compositor.client_command("maximize on")
        asked = pump(compositor, 400, 300, RED,
                     "the window the client maximized")
        check_pixel(asked, 1, 300, "its border after the client asked",
                    want=FOCUSED)

        # A maximized window that goes fullscreen comes back maximized: the
        # border is what fullscreen had taken away and what comes back
        compositor.ok("key super+shift+f")
        cover = pump(compositor, 1, 300, RED, "the fullscreen window")
        check_pixel(cover, WIDTH - 2, HEIGHT - 2, "fullscreen's own corner",
                    want=RED)
        compositor.ok("key super+shift+f")
        back = pump(compositor, 400, 300, RED, "the window back from fullscreen")
        check_pixel(back, 1, 300, "maximized again, with its border",
                    want=FOCUSED)
        check_pixel(back, 100, 75, "the floating box was not what came back",
                    want=RED)

        compositor.client_command("maximize off")
        left = pump(compositor, 400, 300, BACKGROUND,
                    "the window after the client unmaximized")
        check_pixel(left, 100, 75, "back where it was again", want=RED)

    print("maximize: the usable area with its border, and fullscreen coming back "
          "to it")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("maximize", main))
