#!/usr/bin/env python3
"""A workspace slide is one screen wide, and two screens are not one width.

The slide is the one animation that is not a window given a box but a screen
given another one: the incoming windows start where they would be if the screen
had slid over, and the outgoing ones end there. With a second output beside the
first, "over" is a different number of pixels for the windows of each screen — the
focused window's screen is not the screen every window is on.

Two runs:

* the slide's distance: the first screen is 800 and the second 640, the focus is
  on the second one, and 40 ms into a 200 ms ease-out cubic the slide is 48.8% of
  the way — 390 px of 800 and 312 of 640. The point that is inside the first
  screen's window and outside the strip it left is at 350; at 450 it is the
  wallpaper, and would still be the window if the slide had gone the second
  screen's width;
* the fast turn: a switch out and back within one slide, so the windows are still
  on their way off when the arrange of the way back decides which screen they are
  on. They have to end up where they started, one window on each screen.

What it catches: the slide reading one width for every window (`workspace_width()`
is the focused window's screen), and the way back handing the windows to the
screen they were sliding towards, because the arrange reads the node's corner and
that corner is mid-slide.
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
SECOND = (640, 480)
DURATION = 200
# The clock the measured switch happens on, and the one 40 ms into its slide
SWITCH_CLOCK = 4000
SLIDE_MS = 40

MAGENTA = (255, 0, 255)
BLUE = (0, 0, 255)
# The backdrop with nothing set: what is left where no window is
GREEN = (0, 255, 0)

# No `animations` here: a window the open animation is placing is not yet under
# the pointer, and `place` reads where the window is. The lengths are set once the
# two screens have their windows, below
BASE = """\
layout = tile
gaps = 0
border = 0
titlebar = none
"""


def check(frame, x, y, want, what):
    got = pixel(frame, x, y)
    if any(abs(a - b) > 8 for a, b in zip(got, want)):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def run(body):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(BASE)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        try:
            compositor.ok("animation_clock 1000")
        except fx.ScenarioError as error:
            if "no animation pass" not in str(error) and \
                    "cannot" not in str(error):
                raise
            print("slide_width: the renderer has no animation pass, the slide "
                  "is not checked")
            return 0
        body(compositor)
    return 0


def setup(compositor):
    """One window on each screen, the focus on the second one's.

    The clock is pinned, so every slide the setup's own steps start is moved past
    by hand: a window that is still coming in is a window that is not in its box
    when the measurement starts.
    """
    compositor.ok("spawn_client %s --size 300x200 --color ff00ff" % CLIENT)
    compositor.ok("wait_mapped 1")
    reply = compositor.ok("add_output %d %d" % SECOND)
    second = [line for line in reply if line.startswith("output ")][0].split()[1]

    # The pointer is over the second screen, so the window maps there and the
    # focus goes with it: the focused window's screen is this one
    compositor.ok("pointer %d %d" % (WIDTH + 100, 100))
    compositor.ok("settle")
    compositor.ok("spawn_client %s --size 200x150 --color 0000ff" % CLIENT)
    compositor.ok("wait_mapped 2")
    compositor.ok("place 2")
    compositor.ok("animations %d" % DURATION)
    compositor.ok("settle")
    compositor.ok("animation_clock 2000")
    compositor.ok("settle")
    first_frame = compositor.dump(first := "HEADLESS-1")
    check(first_frame, WIDTH // 2, HEIGHT // 2, MAGENTA,
          "the first screen's window before the switch")
    check(compositor.dump(second), SECOND[0] - 4, SECOND[1] - 4, BLUE,
          "the second screen's window before the switch")
    if compositor.ok("focused")[-1].strip() != "focused 2":
        raise fx.ScenarioError("the focus is not on the second screen's window: "
                               "%r" % compositor.ok("focused"))
    return first, second


def own_width(compositor):
    """The window on the first screen slides by the first screen's width."""
    first, second = setup(compositor)
    del second

    compositor.ok("animation_clock %d" % SWITCH_CLOCK)
    compositor.ok("workspace 3")
    compositor.ok("animation_clock %d" % (SWITCH_CLOCK + SLIDE_MS))
    compositor.ok("settle")
    frame = compositor.dump(first)
    # 390 of the 800 slid out: the window's right edge is at 410 and the strip
    # left behind is the wallpaper — with the second screen's 640 it would be at
    # 488, and 450 would still be the window
    check(frame, 350, HEIGHT - 50, MAGENTA,
          "the first screen's window sliding its own width")
    check(frame, 450, HEIGHT - 50, GREEN,
          "the strip it left behind, its own width wide")


def fast_turn(compositor):
    """Out and back within one slide: the windows are back on their screens."""
    first, second = setup(compositor)

    compositor.ok("animation_clock %d" % SWITCH_CLOCK)
    compositor.ok("workspace 3")
    compositor.ok("animation_clock %d" % (SWITCH_CLOCK + SLIDE_MS))
    compositor.ok("settle")
    # ...and now back, while the two are still on their way out: the arrange the
    # way back runs happens with both nodes a screen to the side of their own
    compositor.ok("workspace 1")
    compositor.ok("animation_clock %d" % (SWITCH_CLOCK + SLIDE_MS + DURATION))
    compositor.ok("settle")

    frame = compositor.dump(first)
    check(frame, WIDTH // 2, HEIGHT // 2, MAGENTA,
          "the first screen's window, back on its own screen")
    # One window per screen: the first screen's is one window, so nothing of the
    # other screen is tiled beside it
    check(frame, WIDTH - 4, HEIGHT // 2, MAGENTA,
          "the first screen's window filling its tile")
    frame = compositor.dump(second)
    check(frame, SECOND[0] // 2, SECOND[1] // 2, BLUE,
          "the second screen's window, back on its own screen")
    check(frame, SECOND[0] - 4, SECOND[1] - 4, BLUE,
          "the second screen's window filling its own tile")
    if compositor.ok("animate"):
        raise fx.ScenarioError("a slide is still running: %r"
                               % (compositor.ok("animate"),))


def main():
    for body, what in ((own_width, "the slide's own width"),
                       (fast_turn, "the way back")):
        status = run(body)
        if status != 0:
            return status
    print("slide_width: a workspace slide is each window's own screen wide, and "
          "a switch out and back leaves the windows on their screens")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("slide_width", main))
