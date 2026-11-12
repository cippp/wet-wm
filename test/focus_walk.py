#!/usr/bin/env python3
"""`Super+Tab`: a swap with the window used before this one, and a walk when held.

The focus order is a list and its head is the window in front, so "the window
used before this one" is the second entry — that is dwl's `swap`, and one press
has to stay exactly that. Pressed again it walks: every press moves one further
along the order, so a held key goes round the ring of windows on screen and the
last press comes back to the window it started on. The anchor is what makes it a
ring instead of a toggle: focusing moves the window to the head, so "the one
after the focused one" would bounce between two windows for ever.

Four windows in monocle, four colours, so the focused one is the whole frame:

* the white one is newest and in front;
* press, press, press, press — yellow, blue, red, and white again: the ring
  closes where it began, and no press moves the tiling order;
* let go, and press again — red: the walk is over, so this press is a swap with
  the window used before white, not another step of the ring;
* let go, `focus 2`, press — blue's walk starts where the focus is, and the next
  window is red. A walk that was still open from before would take the yellow
  one, which is what the stale anchor would give, and the assertion says so.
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
WIN_W, WIN_H = 300, 200

RED = (255, 0, 0)
BLUE = (0, 0, 255)
YELLOW = (255, 255, 0)
WHITE = (255, 255, 255)


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def shows(compositor, colour, what):
    """Monocle: the focused window is the whole frame, at both ends of it."""
    picture = frame(compositor)
    check_pixel(picture, 100, 100, what, want=colour)
    check_pixel(picture, WIDTH - 20, HEIGHT - 20, what, want=colour)


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = os.path.join(directory, "config")
    with open(os.environ["NEW_WM_CONFIG"], "w") as file:
        file.write("# the defaults\n")

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for colour in ("ff0000", "0000ff", "ffff00", "ffffff"):
            compositor.spawn_client("%s --size %dx%d --color %s"
                                    % (CLIENT, WIN_W, WIN_H, colour))
        compositor.ok("layout monocle")

        shows(compositor, WHITE, "the newest window is in front")

        # The ring: one press is the swap, the next three walk round it
        for colour, what in ((YELLOW, "the window used before white"),
                             (BLUE, "the one after it"),
                             (RED, "the one after that"),
                             (WHITE, "and back to the one the walk began on")):
            compositor.ok("key_press tab")
            shows(compositor, colour, what)

        # Let go: the next press is a swap again, not a step of the ring
        compositor.ok("key_release tab")
        compositor.ok("key_press tab")
        shows(compositor, RED, "a swap after the walk ended")

        # A walk that something else interrupted starts where the focus is
        compositor.ok("key_release tab")
        compositor.ok("focus 2")
        compositor.ok("key_press tab")
        shows(compositor, RED, "a walk from blue, not the old ring's yellow")

        if compositor.process.poll() is not None:
            raise fx.ScenarioError("the compositor exited: %s"
                                   % compositor.log_tail())

    print("focus walk: Super+Tab swaps once and walks while it is held")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("focus_walk", main))
