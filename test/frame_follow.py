#!/usr/bin/env python3
"""The frame follows a sliding window: the ring, the bar and the shadow are moved
and resized, not built again.

A slide changes the box on every frame, and the frame is built around the box:
rebuilt on each frame that is eight scene nodes destroyed and made anew per
window per frame, for a set that comes out the same, one box further on. So they
are moved instead (`client_frame_follow()`), and this is what says the moved
frame is the built frame.

The clock is pinned, so half a slide is a known box: `eased = 1 - (1 - 0.5)^3`
puts the window 87.5% of the way, and the pixels below are chosen to be well
inside the boxes at that point rather than on their edges.

* the ring of the tile the window left is not on screen any more: at the screen's
  edge it used to be, a window the size of the screen with no gaps;
* the bar *is* above the window where the slide has it — the window has one only
  because it floats now (`titlebar = float`), so its first frame hangs above the
  top of the screen and it is only on screen if it followed the box;
* and the window is where the slide has it.

Two runs, because the ring has two shapes: four strips, and one rounded rect with
the window cut out of it (`radius = 8`). A frame that only moves one of them is
half a frame.

What it cannot say is *who* put the frame where the slide is: a rebuild draws the
same frame a move does, which is the point of moving it, and a commit during the
slide rebuilds anyway. So this is the guard on the frame being the right one at
the box the slide is at — the one thing a half-done move gets wrong — and the
cost of the move rather than the rebuild is what `docs/wet-wm.md` measured.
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
BORDER = 4
DURATION = 200
# The master's tile with two windows (mfact 55%): the frame box is the screen
# minus the border, and the box a 300x200 float gets with `placement = center`
TILE = (BORDER, BORDER, WIDTH // 2 - BORDER, HEIGHT - 2 * BORDER)
FLOAT_BOX = ((WIDTH - WIN_W) // 2, (HEIGHT - WIN_H) // 2, WIN_W, WIN_H)
def frame_top(frame, x):
    """The top row of the sliding window's content in column `x`."""
    for y in range(120, 400):
        if pixel(frame, x, y) == BLUE:
            return y
    raise fx.ScenarioError("no window in column %d: %r"
                           % (x, [pixel(frame, x, y) for y in range(120, 400, 20)]))

GREEN = (0, 255, 0)
BLUE = (0, 0, 255)
# BORDER_FOCUSED, which is also the bar's background
RING = (0, 84, 120)

CONFIG = """\
layout = tile
gaps = 0
border = %d
titlebar = float
radius = %d
shadow = 12
placement = center
animations = %d
"""


def check(frame, x, y, want, what):
    got = pixel(frame, x, y)
    if any(abs(a - b) > 8 for a, b in zip(got, want)):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def run(radii):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG % (BORDER, radii, DURATION))
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        try:
            compositor.ok("animation_clock 0")
        except fx.ScenarioError as error:
            if "no animation pass" not in str(error) and \
                    "cannot" not in str(error):
                raise
            print("frame_follow: the renderer has no animation pass, the "
                  "frame is not checked")
            return 0

        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        compositor.ok("animation_clock %d" % (DURATION * 10))
        compositor.ok("settle")

        frame = compositor.dump("-")
        check(frame, 1, HEIGHT // 2, RING,
              "the master's ring at rest (radii %d)" % radii)

        # The focused window is the master (blue): it leaves the tile for a float
        compositor.ok("key f")
        compositor.ok("animation_clock %d" % (DURATION * 10 + DURATION // 2))
        frame = compositor.dump("-")

        want = ["sliding %d %d" % (id, DURATION) for id in (1, 2)]
        running = sorted(line for line in compositor.ok("animate")
                         if line.startswith("sliding "))
        if running != want:
            raise fx.ScenarioError("the slides are not running half way "
                                   "(radii %d): %r" % (radii, running))

        # At the screen's edge, where the ring of the tile was, and where the
        # float has not reached: the backdrop, because that ring went with the
        # window
        check(frame, 1, HEIGHT // 2, GREEN,
              "the ring of the tile the window left, radii %d" % radii)
        half = frame_top(frame, 480)
        # Its bar, above the window's top: the bar is 14 rows and the ring is 4,
        # so eight rows up is the bar and not the border
        check(frame, 480, half - 8, RING,
              "the float's bar, half way, radii %d" % radii)

        # The frame the clock above was dumped at is the one a commit rebuilt
        # (the float's configure came back), so it says what the frame should be
        # and not who moved it there. A frame further on has had no commit to
        # rebuild it: only the slide moved the window since, and the bar is where
        # no rebuild put it
        compositor.ok("animation_clock %d" % (DURATION * 10 + DURATION * 3 // 5))
        frame = compositor.dump("-")
        later = frame_top(frame, 480)
        if later <= half:
            raise fx.ScenarioError("the window did not move on (radii %d): %d "
                                   "then %d" % (radii, half, later))
        check(frame, 480, later - 8, RING,
              "the float's bar a frame further on, radii %d" % radii)

    return 0


def main():
    for radii in (0, 8):
        status = run(radii)
        if status != 0:
            return status
    print("frame_follow: a sliding window's ring and bar follow it, round "
          "corners or square")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("frame_follow", main))
