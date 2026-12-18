#!/usr/bin/env python3
"""`snap_anim = weld`: the seam between two windows that stick together burns.

A dragged floating window that sticks to another window draws a hot front along
the edge they share. The front jumps from segment to segment, leaves a cooling
trail behind it, and the tree is gone after `animations[snap] + weld_trail`.
`border = 0` still has the seam: it follows the frame boxes of the two windows,
not a border ring.

What this checks:

* with `snap_anim = weld` and `animations[snap] = 300`, after the motion that
  sticks and at half the clock, the start of the seam is burnt and the part
  ahead of the front is untouched (the red window at the seam);
* the front is stepped, not linear: with 5 segments at half the clock it is at
  2/5 of the seam, so a point just past 2/5 is still untouched;
* the trail outlives the front: after the duration the far end is still not
  clean, and after `duration + weld_trail` the seam is the red window again;
* with `snap_anim = off` the same motion leaves the seam untouched;
* the weld starts at the motion, not at the release: the clock is advanced
  before the button is released and the frame already shows the front.

What it catches: the option ignored, a linear front, a weld started on release,
a trail that disappears with the front (or never goes away), and `off` drawing
anything.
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
RED = (255, 0, 0)
BLUE = (0, 0, 255)
BASE = """\
layout = float
border = 0
titlebar = none
shadow = 0
radius = 0
snap = 0
snap_window = 8
animations = 0
background = #00ff00
"""

WELD = BASE + """\
snap_anim = weld
animations[snap] = 300
weld_segments = 5
weld_flicker = 0
weld_trail = 350
weld_sparks = 4
"""

OFF = BASE + "snap_anim = off\n"

# The windows: the red one is at 350..550 x 100..300, the blue one is dragged
# until its right edge sticks to the red one's left edge at x = 350. The seam
# then runs from y = 100 to y = 300.
SEAM_X = 350


def write_config(text):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(text)
    os.environ["WET_CONFIG"] = path
    return path


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def setup(compositor):
    compositor.spawn_client(
        "%s --size 200x200 --color ff0000" % CLIENT)
    compositor.spawn_client(
        "%s --size 150x250 --color 0000ff" % CLIENT)
    compositor.ok("wait_mapped 2")
    compositor.ok("move 1 350 100")
    compositor.ok("move 2 100 100")
    compositor.ok("settle")


def drag_to_seam(compositor):
    # Press inside the blue window, move it right so its right edge reaches
    # x = 350 (the red window's left edge).
    compositor.ok("pointer_press 120 120 left super")
    compositor.ok("pointer_motion 220 120")


def seam(frame, y):
    return pixel(frame, SEAM_X, y)


def is_red(colour):
    return colour == RED


def check_seam(frame, what):
    # The start of the seam is behind the front: it carries the weld, not the
    # plain red of the window at the seam.
    start = seam(frame, 130)
    expect(not is_red(start),
           "%s: the burnt part of the seam is still red: %r" % (what, start))
    # Just past 2/5 of a 200 px seam: the stepped front at half the clock is at
    # 180, so y = 195 is ahead of it and untouched (a linear front would be at
    # 200 and would have lit it).
    ahead = seam(frame, 195)
    expect(is_red(ahead),
           "%s: the seam ahead of the front is not red: %r" % (what, ahead))
    far = seam(frame, 290)
    expect(is_red(far),
           "%s: the far end of the seam is not untouched: %r" % (what, far))


def main():
    # 1. The weld runs from the motion, and its front is stepped.
    write_config(WELD)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        try:
            compositor.ok("animation_clock 1000")
        except fx.ScenarioError as error:
            if "no animation pass" not in str(error) and \
                    "cannot" not in str(error):
                raise
            print("weld: the renderer has no animation pass, skipped")
            return 0
        setup(compositor)
        drag_to_seam(compositor)
        # Advance the clock before the release: a weld started in
        # `snap_finish()` would still be at progress 0 here.
        compositor.ok("animation_clock 1150")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check_seam(frame, "at half the clock")

        # The trail stays behind the front after the duration has passed.
        compositor.ok("pointer_release left")
        compositor.ok("animation_clock 1400")
        compositor.ok("settle")
        frame = compositor.dump("-")
        expect(not is_red(seam(frame, 250)),
               "the trail behind the finished front is already gone: %r"
               % (seam(frame, 250),))

        # ...and is clean once `duration + weld_trail` has passed.
        compositor.ok("animation_clock 1660")
        compositor.ok("settle")
        frame = compositor.dump("-")
        for y in (110, 130, 195, 250, 290):
            expect(is_red(seam(frame, y)),
                   "the seam is not clean after duration + trail at y=%d: %r"
                   % (y, seam(frame, y)))

    # 2. `snap_anim = off`: the same drag leaves the seam untouched.
    write_config(OFF)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 1000")
        setup(compositor)
        drag_to_seam(compositor)
        compositor.ok("animation_clock 1150")
        compositor.ok("settle")
        frame = compositor.dump("-")
        for y in (110, 130, 195, 250, 290):
            expect(is_red(seam(frame, y)),
                   "snap_anim = off drew on the seam at y=%d: %r"
                   % (y, seam(frame, y)))
        compositor.ok("pointer_release left")
        compositor.ok("animation_clock 1660")
        compositor.ok("settle")
        frame = compositor.dump("-")
        for y in (110, 130, 195, 250, 290):
            expect(is_red(seam(frame, y)),
                   "snap_anim = off left a pixel after the animation at y=%d: "
                   "%r" % (y, seam(frame, y)))

    print("weld: the seam burns in steps from the motion and is clean after "
          "duration + trail, and off draws nothing")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("weld", main))
