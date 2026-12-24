#!/usr/bin/env python3
"""The session's first moments do not fade in: `startup_inhibit`.

The batch of windows a session starts maps together, and with `animations` on
each one would fade in over the whole screen. A window that maps while the
session is younger than `startup_inhibit` ms (400 by default) appears at once;
after that the open fade is as usual.

* Immediately after the compositor starts, with `animations = 200` and
  `startup_inhibit = 2000`, a window is at full strength on the first frame
  looked at — the inhibit is what keeps the fade from running, not a fade that
  happened to finish.
* The clock is then pinned past the inhibit window: a window that maps now
  starts its fade at progress 0 (black: the fade is from black, not from
  transparent, which is what the half-way colour says too), is half way at
  100 ms and whole at 200 ms.

The mutation with the inhibit check removed fails the first check (the window
is dark at the first frame, the fade running); one that inhibits every map
fails the second (the tile is blue at progress 0).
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
MASTER_W = 440

GREEN = (0, 255, 0)
BLACK = (0, 0, 0)
RED = (255, 0, 0)
BLUE = (0, 0, 255)
HALF_BLUE = (0, 0, 128)
INHIBIT = 2000
DURATION = 200

CONFIG = """\
layout = tile
gaps = 0
border = 0
titlebar = none
animations = %d
startup_inhibit = %d
""" % (DURATION, INHIBIT)


def check(frame, x, y, want, what, tol=8):
    got = pixel(frame, x, y)
    if any(abs(a - b) > tol for a, b in zip(got, want)):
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
            # A probe for the animation pass: it is not pinned on purpose, the
            # first window is measured on the real clock
            compositor.ok("animate")
        except fx.ScenarioError as error:
            if "no animation pass" not in str(error) and \
                    "cannot" not in str(error):
                raise
            print("startup_inhibit: the renderer has no animation pass, the "
                  "inhibit is not checked")
            return 0

        # In the inhibit window: the window is whole at once, the fade does
        # not run. Do not pin the clock before this map.
        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, WIDTH // 2, HEIGHT // 2, RED,
              "a window mapped during the inhibit appears at once")

        # Past the inhibit window: pin the clock beyond the startup stamp.
        # The first window closes on that clock (the close fade runs its
        # duration), and the next window, alone on the screen, fades in on the
        # pinned clock
        beyond = int(time.monotonic() * 1000) + INHIBIT * 2
        compositor.ok("animation_clock %d" % beyond)
        compositor.ok("signal_client 1 TERM")
        compositor.ok("settle")
        compositor.ok("animation_clock %d" % (beyond + DURATION))
        compositor.ok("settle")
        start = beyond + DURATION * 2
        compositor.ok("animation_clock %d" % start)
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, MASTER_W // 2, HEIGHT // 2, BLACK,
              "after the inhibit the fade starts at black, the colour it "
              "fades in from")
        compositor.ok("animation_clock %d" % (start + DURATION // 2))
        frame = compositor.dump("-")
        check(frame, MASTER_W // 2, HEIGHT // 2, HALF_BLUE,
              "the open fade half way")
        compositor.ok("animation_clock %d" % (start + DURATION))
        frame = compositor.dump("-")
        check(frame, MASTER_W // 2, HEIGHT // 2, BLUE,
              "the open fade over")

    print("startup_inhibit: the first windows appear at once, and after the "
          "inhibit the open fade runs")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("startup_inhibit", main))
