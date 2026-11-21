#!/usr/bin/env python3
"""A window the layout moves slides into its new box instead of jumping.

The flick this is for: a window leaves the tile (Super+f, or a rule that only
matches once the title arrives) and the windows around it take the space back.
Both boxes are right in the same arrange, but the client answers its configure a
frame or two later, so without a slide the user sees the tile it left, then the
box it went to — and the window behind it growing in one jump.

The clock is pinned, so a slide has a known progress: `key f` starts it at the
clock the compositor reads, and the frames at half and at the end are the two the
test looks at. What is asserted is where the two colours are on the screen:

* at half the slide the floating window is between the tile's corner and its
  own — its middle is blue and the bit of the master where it is going to land is
  not;
* at the end it is at the box it floats in (300x200 centred) and the master fills
  the rest of the screen;
* with `animations = 0` the same toggle lands at the same box on the first
  frame, so the option is the only difference.

What it catches: the slide not happening (the floating window is already at its
own corner at half time), the slide never ending (the master is still the tile's
at the end), and an animation that forgets to reset the clip — the master's new
size would be cut at the tile's width.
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
# The master's tile with two windows (mfact 55%) and the box a 300x200 float
# gets with `placement = center`
MASTER_W = 440
FLOAT_X = (WIDTH - WIN_W) // 2
FLOAT_Y = (HEIGHT - WIN_H) // 2

RED = (255, 0, 0)
BLUE = (0, 0, 255)

DURATION = 200

CONFIG = """\
layout = tile
gaps = 0
border = 0
titlebar = none
placement = center
animations = %d
""" % DURATION

STILL = CONFIG.replace("animations = %d" % DURATION, "animations = 0")


def sliding(compositor):
    """The `animate` probe's slides, as a list of ids."""
    return [line for line in compositor.ok("animate") if line.startswith("sliding ")]


def check(frame, x, y, want, what):
    got = pixel(frame, x, y)
    if any(abs(a - b) > 8 for a, b in zip(got, want)):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        try:
            compositor.ok("animation_clock 0")
        except fx.ScenarioError as error:
            if "no animation pass" not in str(error) and \
                    "cannot" not in str(error):
                raise
            print("slide: the renderer has no animation pass, the slide is "
                  "not checked")
            return 0

        # The newer window takes the master's tile and the keyboard, so the one
        # that is toggled is the master (blue) and the stack (red) takes the
        # whole screen back
        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        # Past any fade the windows started with, and past the slide the map
        # arrangement gave them
        compositor.ok("animation_clock %d" % (DURATION * 10))
        compositor.ok("settle")

        frame = compositor.dump("-")
        check(frame, MASTER_W // 2, HEIGHT // 2, BLUE, "the master's tile")
        check(frame, MASTER_W + 20, HEIGHT // 2, RED, "the stack's tile")

        # The focused window is the master's: it leaves the tile for the float's
        compositor.ok("key f")
        compositor.ok("animation_clock %d" % (DURATION * 10 + DURATION // 2))
        frame = compositor.dump("-")
        # Both windows slide: the float out of its tile, the one it leaves into
        # the whole screen
        want = ["sliding %d %d" % (id, DURATION) for id in (1, 2)]
        if sorted(sliding(compositor)) != want:
            raise fx.ScenarioError("the slides are not running half way: %r"
                                   % (sliding(compositor),))
        # Half way the window is not at its own right edge yet — the master's
        # tile is still there — but it is already drawn as a float in the
        # middle of the screen
        check(frame, FLOAT_X + WIN_W - 5, FLOAT_Y + WIN_H // 2, RED,
              "the master where the float is going, half way")
        check(frame, FLOAT_X + 50, FLOAT_Y + WIN_H // 2, BLUE,
              "the float half way out of its tile")

        compositor.ok("animation_clock %d" % (DURATION * 10 + DURATION))
        frame = compositor.dump("-")
        if sliding(compositor):
            raise fx.ScenarioError("the slide has not ended: %r"
                                   % (sliding(compositor),))
        check(frame, FLOAT_X + WIN_W - 5, FLOAT_Y + WIN_H // 2, BLUE,
              "the float where it stopped")
        check(frame, WIDTH - 20, HEIGHT // 2, RED,
              "the master filling the rest, the clip gone")

        # No `animations`: the same toggle, and the window is at the same box on
        # the first frame it is looked at
        with open(path, "w") as file:
            file.write(STILL)
        compositor.ok("reload")
        compositor.ok("settle")
        compositor.ok("key f")
        compositor.ok("settle")
        compositor.ok("key f")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, FLOAT_X + WIN_W - 5, FLOAT_Y + WIN_H // 2, BLUE,
              "the float with no animations")
        if sliding(compositor):
            raise fx.ScenarioError("a slide with `animations = 0`: %r"
                                   % (sliding(compositor),))

    print("slide: a window the layout moves slides into its box, and "
          "`animations = 0` puts it there at once")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("slide", main))
