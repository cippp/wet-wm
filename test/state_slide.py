#!/usr/bin/env python3
"""Fullscreen and maximize are a box too: the window slides into them.

The two states were the exception the slide left out, because a window entering
one is no longer `WINDOW_NORMAL` when its box is asked for — and the slide
refused to start for anything else. What the box is does not change, though:
`state_box()` gives the whole output for fullscreen and the usable area for
maximize, and both go through the same `client_ask_box()` the layout uses.

The clock is pinned, so the frames are known ones:

* going fullscreen the window grows out of its tile — a moment in, the screen's
  right edge is still the window behind it, while `animate` already reports the
  slide — and at the end it covers the screen with no ring at all, because the
  screen has no frame around it;
* leaving fullscreen it shrinks back and the ring comes back with it: the box the
  state gives is asked for the same way, so the slide out is the slide in
  backwards;
* maximize is the same move with the ring kept, which is the difference between
  the two states said in pixels.

What it catches: a slide that refuses to start for a state that is not normal
(the window is at the screen's edge on the first frame, and nothing is reported
as sliding), and a frame built for the state the window had rather than the one
it is going to (the ring is still drawn at fullscreen).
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
WIN_W, WIN_H = 300, 200
# The master's tile with two windows at mfact 55%
MASTER_W = 440

RED = (255, 0, 0)
BLUE = (0, 0, 255)
# The focused ring's colour in a compositor with no gradient (effects.c,
# BORDER_FOCUSED)
RING = (0, 84, 120)

DURATION = 200
# A fifth of the way in: the ease-out has taken the window most of the way, but
# not to the screen's edge
EARLY = DURATION // 5

CONFIG = """\
layout = tile
gaps = 0
border = 4
titlebar = none
placement = center
animations = %d
""" % DURATION

STILL = CONFIG.replace("animations = %d" % DURATION, "animations = 0")


def sliding(compositor):
    return [line for line in compositor.ok("animate") if line.startswith("sliding ")]


def check(frame, x, y, want, what):
    got = pixel(frame, x, y)
    if any(abs(a - b) > 8 for a, b in zip(got, want)):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def check_settled(compositor, x, y, want, what, timeout=2):
    """The same check, on a frame the window has finished painting.

    The slide runs on the pinned clock, so its own frames are deterministic; the
    *window* is not: a window told it has a new box paints its old buffer in it
    until its own commit arrives, and on a loaded machine that commit is later
    than the next frame a scenario can ask for. The pixels are read until they are
    the wanted ones or the time is out — the assertion is still exact, it just
    waits for the client instead of assuming it was first.
    """
    deadline = time.monotonic() + timeout
    while True:
        frame = compositor.dump("-")
        got = pixel(frame, x, y)
        if not any(abs(a - b) > 8 for a, b in zip(got, want)):
            return frame
        if time.monotonic() > deadline:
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
            if "no animation pass" not in str(error) and "cannot" not in str(error):
                raise
            print("state_slide: the renderer has no animation pass, the slide is "
                  "not checked")
            return 0

        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        compositor.ok("animation_clock %d" % (DURATION * 10))
        compositor.ok("settle")

        # Two windows, so smart_border draws the master's ring: the pixmap that is
        # not the window says where the frame is
        frame = compositor.dump("-")
        check(frame, 1, HEIGHT // 2, RING, "the master's ring before fullscreen")
        check(frame, WIDTH - 10, HEIGHT // 2, RED, "the stack before fullscreen")

        # Fullscreen: out of the tile and over the screen
        compositor.ok("key super+shift+f")
        if not sliding(compositor):
            raise fx.ScenarioError("fullscreen started no slide")
        compositor.ok("animation_clock %d" % (DURATION * 10 + EARLY))
        frame = compositor.dump("-")
        if len(sliding(compositor)) != 1:
            raise fx.ScenarioError("the fullscreen slide is not running half way: "
                                   "%r" % (sliding(compositor),))
        check(frame, WIDTH - 10, HEIGHT // 2, RED,
              "the screen's edge on the way to fullscreen")

        compositor.ok("animation_clock %d" % (DURATION * 10 + DURATION))
        frame = compositor.dump("-")
        if sliding(compositor):
            raise fx.ScenarioError("the fullscreen slide has not ended: %r"
                                   % (sliding(compositor),))
        check(frame, WIDTH - 10, HEIGHT // 2, BLUE, "the fullscreen window")
        check(frame, 1, HEIGHT // 2, BLUE,
              "the ring at fullscreen, which the screen must not have")

        # ...and back: the same box, asked for by the state the window returns to
        compositor.ok("key super+shift+f")
        if not sliding(compositor):
            raise fx.ScenarioError("leaving fullscreen started no slide")
        compositor.ok("animation_clock %d" % (DURATION * 10 + DURATION + DURATION // 2))
        frame = compositor.dump("-")
        check_settled(compositor, WIDTH - 10, HEIGHT // 2, RED,
                      "the stack the window gave back on the way out")
        compositor.ok("animation_clock %d" % (DURATION * 10 + 2 * DURATION))
        frame = compositor.dump("-")
        if sliding(compositor):
            raise fx.ScenarioError("the slide out of fullscreen has not ended: %r"
                                   % (sliding(compositor),))
        check(frame, 1, HEIGHT // 2, RING, "the master's ring back")
        check_settled(compositor, MASTER_W // 2, HEIGHT // 2, BLUE,
                      "the master back in its tile")
        check_settled(compositor, WIDTH - 10, HEIGHT // 2, RED,
                      "the stack back in its tile")

        # Maximize is the same move and keeps the ring, which is what says it is
        # not fullscreen
        compositor.ok("key super+shift+m")
        if not sliding(compositor):
            raise fx.ScenarioError("maximize started no slide")
        compositor.ok("animation_clock %d" % (DURATION * 10 + 3 * DURATION))
        frame = compositor.dump("-")
        if sliding(compositor):
            raise fx.ScenarioError("the maximize slide has not ended: %r"
                                   % (sliding(compositor),))
        check_settled(compositor, WIDTH - 10, HEIGHT // 2, BLUE,
                      "the maximized window")
        check(frame, 1, HEIGHT // 2, RING,
              "the ring of a maximized window, which fullscreen does not keep")

        # With no `animations` the same key puts the window at the screen's edge
        # on the frame it is looked at
        with open(path, "w") as file:
            file.write(STILL)
        compositor.ok("reload")
        compositor.ok("settle")
        compositor.ok("key super+shift+m")
        compositor.ok("settle")
        compositor.ok("key super+shift+f")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, WIDTH - 10, HEIGHT // 2, BLUE,
              "the fullscreen window with no animations")
        if sliding(compositor):
            raise fx.ScenarioError("a slide with `animations = 0`: %r"
                                   % (sliding(compositor),))

    print("state_slide: fullscreen and maximize are a box the window slides into, "
          "and the frame is the destination state's")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("state_slide", main))
