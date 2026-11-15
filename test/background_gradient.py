#!/usr/bin/env python3
"""A gradient backdrop is a ramp along the axis its angle names.

The backdrop's fourth kind is the cheap one: a scene rect with the fork's gradient
fill — the same API the focused window's border uses — so nothing is generated and
no buffer exists. What a scenario can check about it is exactly what a gradient is:

* the two ends are the two colours the command gave (black at the start, white at
  the end), a few pixels in from the edges;
* the middle is halfway between them, which is what says the ramp is linear and
  not two halves;
* the ramp runs along the axis the angle names: at 90° (CSS: clockwise, 0 pointing
  up) it changes with x and is constant with y, at 0° the other way round;
* and the direction reverses when the stops do, so the picture is a function of the
  two colours and not a texture that happens to look like a gradient.

What it catches: an angle that is ignored (the ramp then runs the wrong way), the
stops swapped, and a "gradient" drawn as a solid colour — every one of those
leaves the ends right on one axis and wrong on the other.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600

BLACK = (0, 0, 0)
WHITE = (255, 255, 255)

# A few pixels in from the edge: the ends of a ramp are where the first and last
# column live, and a sample right on the boundary can land on either colour
INSET = 8
# The tolerance of the ends: the stops are 0 and 255, and the rect is sampled at
# the middle of a pixel, so the last column is not exactly 255
END_TOLERANCE = 12
# What the middle is allowed to be off by: a linear ramp across 784 px is exact,
# and the scene's own linear sampling is what moves it
MIDDLE_TOLERANCE = 10


def brightness(pixel_value):
    return pixel_value[0]


def steady(compositor, what):
    """A frame after the change has been drawn twice, so the node exists."""
    compositor.ok("settle")
    compositor.ok("settle")
    frame = compositor.dump("-")
    if (frame["width"], frame["height"]) != (WIDTH, HEIGHT):
        raise fx.ScenarioError("%s: the capture is %dx%d" % (
            what, frame["width"], frame["height"]))
    return frame


def check_ends(frame, axis, what):
    """The two ends are the two colours, and each is on the side it starts on.

    The angle is CSS's, and CSS's 0 points up: the first stop of a 0 degree
    gradient is at the bottom of the box, not at the top.
    """
    if axis == "x":
        start = pixel(frame, INSET, HEIGHT // 2)
        end = pixel(frame, WIDTH - INSET, HEIGHT // 2)
    else:
        start = pixel(frame, WIDTH // 2, HEIGHT - INSET)
        end = pixel(frame, WIDTH // 2, INSET)
    for name, got, want in (("start", start, BLACK), ("end", end, WHITE)):
        if abs(got[0] - want[0]) > END_TOLERANCE or \
                abs(got[1] - want[1]) > END_TOLERANCE or \
                abs(got[2] - want[2]) > END_TOLERANCE:
            raise fx.ScenarioError("%s: the %s of the ramp is %r, not %r"
                                   % (what, name, got, want))


def check_middle(frame, axis, what):
    if axis == "x":
        got = pixel(frame, WIDTH // 2, HEIGHT // 2)
    else:
        got = pixel(frame, WIDTH // 2, HEIGHT // 2)
    if abs(got[0] - 128) > MIDDLE_TOLERANCE:
        raise fx.ScenarioError("%s: the middle of the ramp is %r, not half way "
                               "between the stops" % (what, got))


def check_constant_across(frame, axis, what):
    """The ramp is one colour along the other axis: it runs the way the angle says."""
    if axis == "x":
        pairs = [((WIDTH // 4, 40), (WIDTH // 4, HEIGHT - 40)),
                 ((3 * WIDTH // 4, 40), (3 * WIDTH // 4, HEIGHT - 40))]
    else:
        pairs = [((40, HEIGHT // 4), (WIDTH - 40, HEIGHT // 4)),
                 ((40, 3 * HEIGHT // 4), (WIDTH - 40, 3 * HEIGHT // 4))]
    for a, b in pairs:
        first, second = pixel(frame, *a), pixel(frame, *b)
        if abs(first[0] - second[0]) > 3:
            raise fx.ScenarioError(
                "%s: %r and %r differ along the axis the ramp is not on: the "
                "gradient is not the angle it was given" % (what, first, second))


def write_config(directory):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("background = gradient 90 #000000 #ffffff\n")
    return path


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = write_config(directory)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # 90 degrees: CSS counts clockwise from up, so the ramp runs left to right
        frame = steady(compositor, "the gradient from the config")
        check_ends(frame, "x", "the config's 90 degree gradient")
        check_middle(frame, "x", "the config's 90 degree gradient")
        check_constant_across(frame, "x", "the config's 90 degree gradient")

        # 0 degrees: up, so the same two colours run bottom to top
        compositor.ok("set_wallpaper gradient 0 #000000 #ffffff")
        frame = steady(compositor, "the gradient up the screen")
        check_ends(frame, "y", "the 0 degree gradient")
        check_constant_across(frame, "y", "the 0 degree gradient")

        # The stops the other way round: the same ramp, reversed
        compositor.ok("set_wallpaper gradient 90 #ffffff #000000")
        frame = steady(compositor, "the reversed gradient")
        start = pixel(frame, INSET, HEIGHT // 2)
        end = pixel(frame, WIDTH - INSET, HEIGHT // 2)
        if not (start[0] > 240 and end[0] < 16):
            raise fx.ScenarioError(
                "the reversed gradient is %r at the start and %r at the end: the "
                "stops are not the ones the command gave" % (start, end))

        # ...and the backdrop is still one node under everything: killing it is
        # black, which is what every other kind does too
        compositor.ok("kill_wallpaper")
        compositor.ok("settle")
        frame = compositor.dump("-")
        gone = pixel(frame, WIDTH // 2, HEIGHT // 2)
        if gone[0] > 8:
            raise fx.ScenarioError("the backdrop is still drawn after "
                                   "`kill_wallpaper`: %r" % (gone,))

    print("background_gradient: the ramp runs along the axis its angle names, "
          "and the stops are the colours it was given")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("background_gradient", main))
