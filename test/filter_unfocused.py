#!/usr/bin/env python3
"""`filter_unfocused = <saturation> <brightness> <contrast>`: the colour of the
window the keys are not going into.

It is wlrain's colour filter (`fx_color_filter`) on every buffer of the window's
tree: saturation 0 is the grey version of it, brightness is a multiplier, and
contrast pivots around the middle grey. All three at 1 is the identity — the
default, and a session that does not write the line draws the window it always
did.

The two windows are red and tiled side by side, so the picture says which one is
filtered: the focused tile stays (255, 0, 0), and the other one is its luma
(0.2126 of the red channel, i.e. 54) on all three channels.

What it catches: a key that parses and does nothing, a filter on both windows (the
focused one has to be untouched, or the picture says nothing about the focus), a
filter that only reaches the windows mapped after it, and a default that moved.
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

RED = (255, 0, 0)
# The luma of pure red, which is what a saturation of 0 leaves of it
GREY = (54, 54, 54)

CONFIG = """\
layout = tile
gaps = 0
border = 0
titlebar = none
"""

# The two tiles, sampled away from their edges
LEFT = (100, HEIGHT // 2)
RIGHT = (WIDTH - 100, HEIGHT // 2)


def near(got, want, tolerance=2):
    return all(abs(a - b) <= tolerance for a, b in zip(got, want))


def pump(compositor, left, right, what, timeout=10):
    deadline = time.monotonic() + timeout
    frame = None
    while time.monotonic() < deadline:
        compositor.ok("settle")
        frame = compositor.dump("-")
        a, b = pixel(frame, *LEFT), pixel(frame, *RIGHT)
        if (near(a, left) and near(b, right)) or (near(a, right)
                                                  and near(b, left)):
            return frame
    raise fx.ScenarioError("%s: the tiles are %r and %r"
                           % (what, pixel(frame, *LEFT), pixel(frame, *RIGHT)))


def focused(compositor):
    return int(compositor.ok("focused")[0].split()[1])


def run(text, body):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(text)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for size in ("300x200", "200x150"):
            compositor.spawn_client("%s --size %s --color ff0000"
                                    % (CLIENT, size), control=True)
        compositor.ok("wait_mapped 2")
        body(compositor)
    return 0


def main():
    # The line: one tile keeps the focus and its colour, the other is grey
    def filtered(compositor):
        pump(compositor, RED, GREY, "one tile grey and one untouched")
        # ...and it is the window without the focus that is grey whatever the
        # order they were mapped in
        first = focused(compositor)
        if first not in (1, 2):
            raise fx.ScenarioError("the two windows are 1 and 2, and the "
                                   "focus says %r" % (first,))
        other = 2 if first == 1 else 1
        compositor.ok("focus %d" % other)
        if focused(compositor) != other:
            raise fx.ScenarioError("the focus did not move")
        pump(compositor, RED, GREY, "the filter followed the focus")

    status = run(CONFIG + "filter_unfocused = 0 1 1\n", filtered)
    if status != 0:
        return status

    # No line at all: both tiles are the colour the client drew
    def plain(compositor):
        pump(compositor, RED, RED, "both tiles untouched by default")

    status = run(CONFIG, plain)
    if status != 0:
        return status

    # ...and the same line with all three at 1 is the default, byte for byte
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for size in ("300x200", "200x150"):
            compositor.spawn_client("%s --size %s --color ff0000"
                                    % (CLIENT, size), control=True)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        plain_frame = compositor.dump("-")

    path = os.path.join(directory, "config-one")
    with open(path, "w") as file:
        file.write(CONFIG + "filter_unfocused = 1 1 1\n")
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for size in ("300x200", "200x150"):
            compositor.spawn_client("%s --size %s --color ff0000"
                                    % (CLIENT, size), control=True)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        one_frame = compositor.dump("-")
    if plain_frame["pixels"] != one_frame["pixels"]:
        raise fx.ScenarioError("`filter_unfocused = 1 1 1` changed the frame")

    print("filter_unfocused: the quiet window goes grey, 1 1 1 is the frame "
          "without it")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("filter_unfocused", main))
