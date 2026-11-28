#!/usr/bin/env python3
"""`titlebar_sweep = <ms>`: a band of light runs across a window's bar.

A title bar that appears and a title bar that takes the focus say so in the same
frame their colour changes, and a bar has no way to grow into place without the
window under it being reconfigured. The sweep is the other answer: one rect in
the window's group, white at 30% like the launcher's own, a third of the bar
long, running from one end of it to the other in `titlebar_sweep` ms.

The clock is pinned, so the frames are named ones. At the start the band covers
the bar's left third, half way it covers the middle, and at `titlebar_sweep` it
is gone — the bar is its own colour from end to end again. The rest of the bar
does not change at any of the three frames, and with the line at 0 no frame has
a band at all.

What it catches: a bar that says nothing (the band never made), a band that is
drawn once and left at the bar's edge (the middle sample at half way is plain),
and a key that is ignored in either direction.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 300, 200
WIN_X, WIN_Y = 100, 120
BAR_H = 24
SWEEP = 200
CLOCK = 1000

# The bar sits above the window's box, so its own box is `WIN_Y - BAR_H` to
# `WIN_Y`. The light is read on the bar's last rows: the letters are drawn from
# its top, and a row inside the line of text would read the title's own pixels
BAR_ROW = WIN_Y - 2
LEFT = WIN_X + 30        # inside the band at the start
MIDDLE = WIN_X + WIN_W // 2
RIGHT = WIN_X + WIN_W - 30

BASE = """\
layout = tile
rule = umbrella-toplevel * float
animations = 0
gaps = 0
border = 1
radius = 0
titlebar = float
titlebar_height = %d
placement = center
background = #000000
""" % BAR_H

with_sweep = BASE + "titlebar_sweep = %d\n" % SWEEP
without = BASE + "titlebar_sweep = 0\n"


def sample(compositor, x):
    return pixel(compositor.dump("-"), x, BAR_ROW)


def lightened(got, plain):
    # The band is the bar's colour with white over it at 30%, so the red channel
    # is the one that can only come from the light: the default bar is #0055 78
    return got[0] > plain[0] + 30


def frame(compositor, clock, label):
    compositor.ok("animation_clock %d" % clock)
    compositor.ok("settle")
    left, middle, right = (sample(compositor, x)
                           for x in (LEFT, MIDDLE, RIGHT))
    print("  %-8s left %-16r middle %-16r right %r"
          % (label, left, middle, right))
    return left, middle, right


def map_window(compositor):
    compositor.ok("animation_clock %d" % CLOCK)
    compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("wait_mapped 1")
    compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
    compositor.ok("settle")


def sweep(compositor):
    map_window(compositor)

    start = frame(compositor, CLOCK, "start")
    if not lightened(start[0], start[2]):
        raise fx.ScenarioError("at the map the light is not on the bar's left "
                               "third: %r against %r"
                               % (start[0], start[2]))
    if lightened(start[2], start[0]):
        raise fx.ScenarioError("at the map the bar's right end is lit too: %r "
                               "against %r" % (start[2], start[0]))

    half = frame(compositor, CLOCK + SWEEP // 2, "half")
    if lightened(half[0], half[2]) or lightened(half[2], half[0]):
        raise fx.ScenarioError("half way the band is still at an end: %r and "
                               "%r" % (half[0], half[2]))
    if not lightened(half[1], half[2]):
        raise fx.ScenarioError("half way the light is not in the middle of the "
                               "bar: %r against %r" % (half[1], half[2]))

    end = frame(compositor, CLOCK + SWEEP, "end")
    if end[0] != end[1] or end[1] != end[2]:
        raise fx.ScenarioError("after %d ms the bar is not one colour from end "
                               "to end: %r" % (SWEEP, end))

    # A click on the window that already has the focus is the same focus: the
    # band has no reason to run again, and the bar stays one colour
    compositor.ok("focus 1")
    again = frame(compositor, CLOCK + SWEEP + 100, "again")
    if again[0] != again[1] or again[1] != again[2]:
        raise fx.ScenarioError("focusing the window that already has the focus "
                               "started the band again: %r" % (again,))


def dark(compositor):
    map_window(compositor)
    for clock, label in ((CLOCK, "start"), (CLOCK + SWEEP // 2, "half"),
                         (CLOCK + SWEEP, "end")):
        got = frame(compositor, clock, label)
        if got[0] != got[1] or got[1] != got[2]:
            raise fx.ScenarioError("titlebar_sweep = 0, %s: the bar is %r, not "
                                   "one colour" % (label, got))


def run(text, body):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(text)
    os.environ["WET_CONFIG"] = path
    try:
        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
            body(compositor)
    finally:
        os.environ.pop("WET_CONFIG", None)


def main():
    print(" titlebar_sweep = %d" % SWEEP)
    run(with_sweep, sweep)
    print(" titlebar_sweep = 0")
    run(without, dark)
    print("titlebar_sweep: the light runs across the bar and goes out")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("titlebar_sweep", main))
