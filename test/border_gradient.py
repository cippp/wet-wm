#!/usr/bin/env python3
"""The focused window's border as a gradient, and the solid ring it replaces.

`gradient = <degrees>` in the config file fills the focused window's border with
a gradient between `gradient_from` and `gradient_to`; every other window keeps
the solid grey, because the gradient is what says who has the focus. The stops
are red at the start and blue at the end at 0 degrees, which in CSS's convention
is bottom to top, so the numbers below have a direction: red at the bottom of the
ring, blue at the top, and the two mixed halfway up.

The scenario walks the three ways the ring is drawn:

* a square window, where the ring is four opaque strips. Each strip is given the
  *window's* box as its gradient range, so the pieces line up: the left strip is
  the full ramp (red at its bottom, blue at its top), and the top and bottom
  strips, which lie outside that range, are the one colour their side of the ring
  should be. Four strips each ramped over their own small box would be four
  gradients that meet at the corners in the wrong colours — the top strip would
  go from red to blue across twenty pixels of height, and the check at (400, 10)
  is what fails then.
* a second window, unfocused: its border is solid grey, and the gradient is on
  the focused one.
* a rounded window, where the ring is one rect with the window cut out of it and
  the same box as its range, so the gradient survives the change of shape and the
  outer corner is still the wallpaper.

What it catches: a gradient that is not drawn at all (the border is solid), one
whose stops are swapped (top and bottom trade places), one measured against the
piece instead of the window, and one that leaks to the unfocused window.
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

BACKGROUND = (0, 255, 0)
MAGENTA = (255, 0, 255)
# What the two stops should read as, and the mix in the middle. The ends are a
# pixel or two inside the range, so the far stop is a few LSB off its full value
# and the near one is a near-zero red: 24 is still far from the 128 a flat fill
# would be wrong by, and from the 249 a swapped gradient is wrong by.
RED = (255, 0, 0)
BLUE = (0, 0, 255)
PURPLE = (128, 0, 128)
UNFOCUSED = (68, 68, 68)
END_TOLERANCE = 24
TOLERANCE = 8

BORDER = 20
SQUARE = """\
border = 20
# The border of a lone window is what is being looked at here
smart_border = 0
gradient = 0
gradient_from = ff0000
gradient_to = 0000ff
"""
ROUNDED = SQUARE + "radius = 30\n"


def write_config(path, text):
    with open(path, "w") as file:
        file.write(text)


def near(got, want, tolerance):
    return all(abs(a - b) <= tolerance for a, b in zip(got, want))


def check_near(frame, x, y, want, tolerance, what):
    got = pixel(frame, x, y)
    if not near(got, want, tolerance):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r within %d"
                               % (what, x, y, got, want, tolerance))


def pump_near(compositor, x, y, want, tolerance, what, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        compositor.ok("settle")
        frame = compositor.dump("-")
        if near(pixel(frame, x, y), want, tolerance):
            return frame
    raise fx.ScenarioError("%s: (%d, %d) is %r, not %r within %d"
                           % (what, x, y, pixel(frame, x, y), want, tolerance))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    write_config(path, SQUARE)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # One tiled window: the whole output, less the border on each side, so
        # the four strips of its ring are on screen
        compositor.spawn_client("%s --size 400x300 --color ff00ff" % CLIENT,
                                control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("layout tile")

        # The left strip is the whole ramp: blue at the window's top, red at its
        # bottom, and the average in between
        frame = pump_near(compositor, 10, 30, BLUE, END_TOLERANCE,
                          "the top of the left border")
        check_near(frame, 10, HEIGHT - 30, RED, END_TOLERANCE,
                   "the bottom of the left border")
        check_near(frame, 10, HEIGHT // 2, PURPLE, TOLERANCE,
                   "the middle of the left border")

        # The strips above and below the window are the colours their side of
        # the ring has, not ramps of their own
        check_near(frame, WIDTH // 2, 10, BLUE, END_TOLERANCE,
                   "the top strip")
        check_near(frame, WIDTH // 2, HEIGHT - 10, RED, END_TOLERANCE,
                   "the bottom strip")
        check_near(frame, WIDTH // 2, HEIGHT // 2, MAGENTA, TOLERANCE,
                   "the window itself")

        # A second window takes the master column and the focus: the gradient is
        # on it, and the window that had it keeps the solid grey
        compositor.spawn_client("%s --size 200x150 --color 0000ff" % CLIENT,
                                control=True)
        compositor.ok("wait_mapped 2")
        frame = pump_near(compositor, 10, HEIGHT // 2, PURPLE, TOLERANCE,
                          "the master's gradient")
        check_near(frame, 10, 30, BLUE, END_TOLERANCE,
                   "the master's left border at its top")
        check_near(frame, 220, 10, BLUE, END_TOLERANCE, "the master's top strip")
        check_near(frame, 450, HEIGHT // 2, UNFOCUSED, TOLERANCE,
                   "the unfocused window's border")

        # Rounded: the ring becomes one rect with the window cut out, and the
        # gradient is measured against the same box, so it still runs bottom to
        # top — and the outer corner is a piece of wallpaper, not of the ring.
        # The corner is what waits for the reload: a red bottom is what the
        # square ring already had. The config file is not watched — the live one
        # is $XDG_RUNTIME_DIR/wet/settings — so the save is followed by the key
        write_config(path, ROUNDED)
        compositor.ok("reload")
        frame = pump_near(compositor, 2, 2, BACKGROUND, TOLERANCE,
                          "the rounded outer corner", timeout=15)
        check_near(frame, WIDTH // 2, HEIGHT - 10, RED, END_TOLERANCE,
                   "the bottom of the rounded ring")
        check_near(frame, WIDTH // 2, 10, BLUE, END_TOLERANCE,
                   "the top of the rounded ring")
        check_near(frame, 10, HEIGHT // 2, PURPLE, TOLERANCE,
                   "the middle of the rounded ring")

    print("border gradient: the focused border ramps bottom to top, the pieces "
          "of the ring line up, the unfocused one stays grey, and the rounded "
          "ring keeps the same ramp")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("border_gradient", main))
