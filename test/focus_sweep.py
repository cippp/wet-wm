#!/usr/bin/env python3
"""`focus_transition = sweep`: the ring's colours change behind a moving front.

The same walk `animations[focus]` gives the ring (see `focus_fade.py`) can be
drawn two ways. `mix` is the default: the whole frame is one colour, half way
between the two. `sweep` is a front that runs from the left edge of the frame to
the right one: to its left the colour the window is walking to, to its right the
one it is leaving, and a few pixels of lightened colour between them.

The front is a gradient whose range is the band itself — a rect the band does not
reach gets one stop or the other and is a solid colour — so it costs the same as
the mix: a colour written into the rects the ring is made of.

The clock is pinned, so the frames are named ones. At half of the 200 ms the
switch takes, the front is at the middle of each frame: the left of the master's
top strip is its new colour, the right is its old one, and the same for the
stack. The second run has `focus_transition = mix` (the default written out) and
the same clock gives strips that are one colour from end to end.

What it catches: the key ignored in either direction (sweep with the front's
sides being the same colour, mix with a front that should not be there), and the
front not moving with the walk (both halves of a strip still the same colour).

What it does not catch: how the line itself looks — the lightened stop is read by
no pixel, and the band is 8 px, so a test that read one would be reading the
inside of the front rather than the ring.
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
DURATION = 200
REST_CLOCK = 2000

# `border_unfocused` and the focus colour the WM has built in (`effects.c`), and
# the top strip of each window's ring: the master's runs 0..440, the stack's
# 440..800, so each pair brackets the middle of its own frame
UNFOCUSED = (255, 0, 0)
FOCUSED = (0, 84, 120)
MASTER = (200, 400)     # left of the front, right of it
STACK = (600, 780)

BASE = """\
layout = tile
gaps = 0
border = 4
titlebar = none
placement = center
border_unfocused = #ff0000
"""


def strip(compositor, pair):
    frame = compositor.dump("-")
    return (pixel(frame, pair[0], 1), pixel(frame, pair[1], 1))


def near(got, want):
    return all(abs(a - b) <= 8 for a, b in zip(got, want))


def setup(compositor):
    compositor.ok("animation_clock 1000")
    compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("spawn_client %s --size %dx%d --color 00ff00"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("wait_mapped 2")
    compositor.ok("animation_clock %d" % REST_CLOCK)
    compositor.ok("settle")


def rest(compositor):
    """Which of the two strips has the focus, before it moves."""
    master, stack = strip(compositor, MASTER), strip(compositor, STACK)
    return (master[0], stack[0])


def sweep(compositor):
    setup(compositor)
    before = rest(compositor)
    if sorted(before) != sorted((UNFOCUSED, FOCUSED)):
        raise fx.ScenarioError("the rings at rest are %r, not one focused and "
                               "one not" % (before,))
    # Both windows walk at once, so each one's new colour is the other's old one
    want = {}
    for pair, was in ((MASTER, before[0]), (STACK, before[1])):
        want[pair] = (UNFOCUSED, FOCUSED) if was == FOCUSED \
            else (FOCUSED, UNFOCUSED)
    compositor.ok("focus %d" % (3 - int(compositor.ok("focused")[0].split()[1])))

    compositor.ok("animation_clock %d" % (REST_CLOCK + DURATION // 2))
    compositor.ok("settle")
    for pair, (left, right) in want.items():
        got = strip(compositor, pair)
        if not near(got[0], left) or not near(got[1], right):
            raise fx.ScenarioError("the strip at %d half way is %r, not %r "
                                   "with the front in the middle"
                                   % (pair[0], got, (left, right)))

    compositor.ok("animation_clock %d" % (REST_CLOCK + DURATION))
    compositor.ok("settle")
    for pair, (left, _) in want.items():
        got = strip(compositor, pair)
        if not near(got[0], left) or not near(got[1], left):
            raise fx.ScenarioError("the strip at %d at the end is %r, not %r "
                                   "from end to end" % (pair[0], got, left))


def mix(compositor):
    setup(compositor)
    compositor.ok("focus %d" % (3 - int(compositor.ok("focused")[0].split()[1])))
    compositor.ok("animation_clock %d" % (REST_CLOCK + DURATION // 2))
    compositor.ok("settle")
    # The default walks the whole frame together, so each strip is one colour
    # half way — the mean of the two, and the same on its left and its right
    for pair in (MASTER, STACK):
        got = strip(compositor, pair)
        if not near(got[0], got[1]):
            raise fx.ScenarioError("the strip at %d with `focus_transition = "
                                   "mix` is %r half way, not one colour"
                                   % (pair[0], got))
        if near(got[0], UNFOCUSED) or near(got[0], FOCUSED):
            raise fx.ScenarioError("the strip at %d with `focus_transition = "
                                   "mix` is a plain colour half way: %r"
                                   % (pair[0], got))


def run(extra, body):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(BASE + extra)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        body(compositor)
    return 0


def main():
    status = run("focus_transition = sweep\nanimations = 0\n"
                 "animations[focus] = %d\n" % DURATION, sweep)
    if status != 0:
        return status
    status = run("focus_transition = mix\nanimations = 0\n"
                 "animations[focus] = %d\n" % DURATION, mix)
    if status != 0:
        return status
    print("focus_sweep: the front runs across the frame with `sweep`, and "
          "`mix` walks the whole frame at once")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("focus_sweep", main))
