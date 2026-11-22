#!/usr/bin/env python3
"""The two modes: the window in use is the lit one.

`theater` and `transparency` are two ways of drawing the windows without the
focus, and they are not the same effect. In the theater they are drawn at
`theater_focus` percent *over black* — quieter, and nothing behind them shows —
and in transparency they are drawn at `opacity_unfocused` and blended with what
is under the scene, so the green backdrop here is what a see-through window looks
like. One field, one mode: turning either on turns the other off, and the file's
last line is the one that wrote it.

The move to the new strength is a ramp as long as `animations`, and the card
under a theater window does not move with it: a step to the new strength is still
a step, and the clock is pinned in the first halves so the picture is named.

What the scenario asserts, one property each:

* with no mode, both windows are as opaque as their file says;
* `theater 1` draws the unfocused window at 40% over black and leaves the
  focused one alone, and `theater 0` puts it back;
* the key bound to `theater` is the same toggle;
* `transparency = 1` shows the backdrop through it instead;
* `theater 1` after that is the theater: one mode at a time;
* the ramp: half of a 1000 ms move from 100% to 40% is 70%;
* `theater = 1` in the file starts the session in the mode;
* with `opacity_effects = 1`, the ring of a quiet window is quiet too, while the
  focused one's stays opaque.

Mutations caught: the mode on every window and not only the quiet ones (the
focused window dims too); the target read once and never again (the toggle does
nothing); the ramp applied at the end instead of walked (the halfway frame is
the last one); the file's `theater` ignored (the session starts opaque); the card
not drawn (a theater window is then a see-through one, which is the green
backdrop in its pixel); transparency drawing a card too.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
BLUE = (0, 0, 255)
# 40% of red over the green backdrop, and 70%: (0.4, 0.6, 0) and (0.7, 0.3, 0)
TRANSPARENT = (102, 153, 0)
# ...and the same strengths over the card the theater draws: black
QUIET = (102, 0, 0)
MIDWAY = (178, 0, 0)

WIN_W, WIN_H = 300, 200
ONE_X, ONE_Y = 100, 100
TWO_X, TWO_Y = 450, 100

CONFIG = """\
layout = float
rule = umbrella-toplevel * float
border = 0
titlebar = none
gaps = 0
out_gaps = 0
blur = 0 0
shadow = 0
radius = 0
background = #00ff00
animations = %d
theater = %d
theater_focus = 40
opacity_unfocused = 40
bind alt+t = theater
bind alt+o = transparency
"""
DURATION = 1000


def write_config(path, animations, theater):
    with open(path, "w") as file:
        file.write(CONFIG % (animations, theater))
    os.environ["WET_CONFIG"] = path


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def spawn_two(compositor):
    compositor.spawn_client("%s --size %dx%d --color ff0000"
                            % (CLIENT, WIN_W, WIN_H), control=True)
    compositor.ok("wait_mapped 1")
    compositor.ok("move 1 %d %d" % (ONE_X, ONE_Y))
    compositor.spawn_client("%s --size %dx%d --color 0000ff"
                            % (CLIENT, WIN_W, WIN_H), control=True)
    compositor.ok("wait_mapped 2")
    compositor.ok("move 2 %d %d" % (TWO_X, TWO_Y))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")

    # A step: no `animations`, so the toggle is the picture it asked for
    write_config(path, 0, 0)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        spawn_two(compositor)
        image = frame(compositor)
        check_pixel(image, ONE_X + 150, ONE_Y + 100,
                    "both windows are opaque with the mode off", want=RED)
        check_pixel(image, TWO_X + 150, TWO_Y + 100,
                    "the focused window is opaque", want=BLUE)

        compositor.ok("theater 1")
        image = frame(compositor)
        check_pixel(image, ONE_X + 150, ONE_Y + 100,
                    "the unfocused window is quiet", want=QUIET)
        check_pixel(image, TWO_X + 150, TWO_Y + 100,
                    "the focused window stays loud", want=BLUE)

        compositor.ok("theater 0")
        image = frame(compositor)
        check_pixel(image, ONE_X + 150, ONE_Y + 100,
                    "the mode off puts the window back", want=RED)

        # The key the file binds is the same toggle
        compositor.ok("key alt+t")
        image = frame(compositor)
        check_pixel(image, ONE_X + 150, ONE_Y + 100,
                    "the bound key turns the mode on", want=QUIET)
        compositor.ok("key alt+t")
        image = frame(compositor)
        check_pixel(image, ONE_X + 150, ONE_Y + 100,
                    "and again turns it off", want=RED)

        # The other mode is not the same picture: the backdrop shows through
        compositor.ok("key alt+o")
        image = frame(compositor)
        check_pixel(image, ONE_X + 150, ONE_Y + 100,
                    "transparency is the backdrop through the window",
                    want=TRANSPARENT)
        check_pixel(image, TWO_X + 150, TWO_Y + 100,
                    "and the focused window is still whole", want=BLUE)

        # One mode: the theater replaces it, rather than adding to it
        compositor.ok("theater 1")
        image = frame(compositor)
        check_pixel(image, ONE_X + 150, ONE_Y + 100,
                    "the theater after transparency is over black", want=QUIET)

    # `opacity_effects = 1`: the frame goes down with the window, so the ring
    # of a quiet window is the resting grey at 40% over the backdrop — the same
    # strength the window's buffers are drawn at, not the file's `opacity`
    with open(path, "w") as file:
        file.write((CONFIG % (0, 0)).replace("border = 0", "border = 4")
                   + "opacity_effects = 1\n")
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        spawn_two(compositor)
        compositor.ok("theater 1")
        image = frame(compositor)
        check_pixel(image, ONE_X + 150, ONE_Y + 100,
                    "the quiet window", want=QUIET)
        check_pixel(image, ONE_X - 2, ONE_Y + 100,
                    "its ring goes down with it, over the card", want=(27, 27, 27))
        check_pixel(image, TWO_X - 2, TWO_Y + 100,
                    "the focused ring stays opaque", want=(0, 84, 120))

    # The ramp: the clock is pinned before the windows map, so the open
    # animation (the same `animations`) is over by the time the mode is turned
    # on, and the move is the only thing animating
    write_config(path, DURATION, 0)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        spawn_two(compositor)
        compositor.ok("animation_clock %d" % DURATION)
        image = frame(compositor)
        check_pixel(image, ONE_X + 150, ONE_Y + 100,
                    "the open animation is over", want=RED)

        compositor.ok("theater 1")
        compositor.ok("animation_clock %d" % (DURATION + DURATION // 2))
        image = frame(compositor)
        check_pixel(image, ONE_X + 150, ONE_Y + 100,
                    "half of the move is three quarters of the window",
                    want=MIDWAY)

        compositor.ok("animation_clock %d" % (DURATION * 2))
        image = frame(compositor)
        check_pixel(image, ONE_X + 150, ONE_Y + 100,
                    "the move ends at the unfocused strength", want=QUIET)

    # The file's `theater = 1`: the session starts in the mode
    write_config(path, 0, 1)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        spawn_two(compositor)
        image = frame(compositor)
        check_pixel(image, ONE_X + 150, ONE_Y + 100,
                    "the file starts the session in the mode", want=QUIET)

    print("theater: the unfocused window is quiet, the focused one stays loud, "
          "the key and the channel are the same toggle, and the move ramps")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("theater", main))
