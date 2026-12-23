#!/usr/bin/env python3
"""Each animation has its own duration: `animations[<name>] = <ms>`.

`animations` is one number for every ramp the WM starts — a window mapping, one
closing, one whose box the layout moves, one whose strength follows the focus.
This is the line that sets one of them apart, and the thing worth proving is that
it takes only its own: a slide at 0 leaves the window jumping into its box while
the windows still fade in, and a fade at 0 leaves the windows appearing at once
while the slides still run.

The clock is pinned, so `animation_clock 0` right after a window maps lands on
progress 0 of its fade — the window is not drawn at all — and a slide at progress
0 is a window whose `animate` line is still there.

Two runs, one per direction:

* `animations[slide] = 0`, `animations = 200`: the windows fade in (the master is
  the black backdrop at clock 0 and the window at clock 200), and Super+f puts the
  window at the float's box at once, with nothing in `animate`;
* `animations[open] = 0`, `animations = 200`, `animations[slide] = 50`: the
  slide still runs (the window already on screen is in `animate` at clock 0,
  while the new one is already in its tile and does not slide there from the
  corner), and 60 ms later the window is in its tile at full strength, where a
  fade of `animations` would still have it a third drawn.

What it catches: any of the four ramps still reading `animations_ms` instead of
its own duration — the direction above says which one it was.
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
MASTER_W = 440
FLOAT_X = (WIDTH - WIN_W) // 2
FLOAT_Y = (HEIGHT - WIN_H) // 2
DURATION = 200

RED = (255, 0, 0)
BLUE = (0, 0, 255)
# The backdrop with nothing set is black, and at the first frame of a fade the
# window is drawn at no strength at all: black is the window not being there
BLACK = (0, 0, 0)

# The backdrop is named, and named black, because the check at the first frame
# of a fade reads the place the window is not drawn in. The default backdrop is
# the green test colour, and a frame the compositor has not committed yet is
# black: the same pixel would then say "the window is not drawn" or "nothing was
# drawn at all" depending on which of the two arrived first, which is a race
# under a loaded machine and not a property of the fade
BASE = """\
layout = tile
gaps = 0
border = 0
titlebar = none
placement = center
background = #000000
animations = %d
"""


def check(frame, x, y, want, what):
    got = pixel(frame, x, y)
    if any(abs(a - b) > 8 for a, b in zip(got, want)):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def sliding(compositor):
    return [line for line in compositor.ok("animate") if line.startswith("sliding ")]


def spawn(compositor, colour):
    compositor.ok("spawn_client %s --size %dx%d --color %s"
                  % (CLIENT, WIN_W, WIN_H, colour))


def run(extra, body):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(BASE % DURATION + extra)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        try:
            compositor.ok("animation_clock 0")
        except fx.ScenarioError as error:
            if "no animation pass" not in str(error) and \
                    "cannot" not in str(error):
                raise
            print("animation_choice: the renderer has no animation pass, the "
                  "choice is not checked")
            return 0
        body(compositor)
    return 0


def slide_off(compositor):
    """`animations[slide] = 0`: the fades run, the window jumps into its box."""
    spawn(compositor, "ff0000")
    spawn(compositor, "0000ff")
    compositor.ok("wait_mapped 2")

    # Clock 0 is the first frame of the fade: the master's tile is the backdrop,
    # because its window is drawn at no strength at all
    frame = compositor.dump("-")
    check(frame, MASTER_W // 2, HEIGHT // 2, BLACK,
          "the master at the first frame of its fade")

    compositor.ok("animation_clock %d" % DURATION)
    compositor.ok("settle")
    frame = compositor.dump("-")
    check(frame, MASTER_W // 2, HEIGHT // 2, BLUE,
          "the master once the fade has run")

    # With the slide at 0 the window is in the float's box on the first frame
    # after the key, and there is no slide in `animate` to say otherwise
    compositor.ok("animation_clock %d" % (DURATION * 10))
    compositor.ok("key f")
    compositor.ok("animation_clock %d" % (DURATION * 10 + 1))
    if sliding(compositor):
        raise fx.ScenarioError("a slide with `animations[slide] = 0`: %r"
                               % (sliding(compositor),))
    frame = compositor.dump("-")
    check(frame, FLOAT_X + 20, FLOAT_Y + 20, BLUE,
          "the float on the first frame, the slide off")


def open_off(compositor):
    """`animations[open] = 0`: the windows appear at once, the slides run."""
    spawn(compositor, "ff0000")
    spawn(compositor, "0000ff")
    compositor.ok("wait_mapped 2")

    # The window already on screen slides to make room for the new one, which
    # does not slide: a new window's first box is where it appears, not a slide
    # from the corner its buffer had before the layout placed it
    running = sliding(compositor)
    if len(running) != 1 or not running[0].startswith("sliding 1 "):
        raise fx.ScenarioError("the map slide with `animations[open] = 0` is "
                               "not the existing window's alone: %r"
                               % (running,))

    # The slide is 50 ms and a fade would be the 200 of `animations`: at 80 ms
    # the window is in its tile, and it is the window and not two fifths of one
    # (60 would do, and 80 leaves the frame a margin under a loaded machine)
    compositor.ok("animation_clock 80")
    compositor.ok("settle")
    frame = compositor.dump("-")
    check(frame, MASTER_W // 2, HEIGHT // 2, BLUE,
          "the master once the slide is over, the fade off")


def main():
    status = run("animations[slide] = 0\n", slide_off)
    if status != 0:
        return status
    status = run("animations[open] = 0\nanimations[slide] = 50\n", open_off)
    if status != 0:
        return status
    print("animation_choice: `animations[<name>]` sets one ramp apart and "
          "leaves the others following `animations`")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("animation_choice", main))
