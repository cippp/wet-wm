#!/usr/bin/env python3
"""With `drag_opaque = 1`, a dragged window is opaque while its blur is hidden.

The blur under a window is painted away while it is dragged (see drag_fade). A
translucent client then shows the sharp backdrop through its own alpha, so with
`drag_opaque = 1` the dragged window's alpha is lifted toward opaque on the same
fade: pixels at least half opaque become solid, while transparent corners and
faint pixels (a client-side shadow) keep their alpha. `0`, the default, leaves
the window translucent over the sharp backdrop as before.

The tests pin the clock:
* a half-translucent window over a checkerboard has the sharp spread at rest,
  keeps it on the press and a 2 px motion, becomes uniform when the motion
  lands with `drag_fade = 0`, and comes back to the translucent checker on
  release;
* with `drag_fade = 200` the window is half-way opaque at 100 ms and solid at
  200 ms, and the same on the way back;
* `drag_opaque = 0` leaves the window translucent while dragged;
* with a normal blur and with a protocol blur (ext-background-effect-v1) the
  window is blurred at rest, solid while dragged and blurred again on release.

What it catches: an option that is parsed but does nothing, an opacity that
snaps back or stays stuck after the release, a fade that does not follow
drag_fade, a protocol blur path that is not covered, and a default that makes
windows opaque.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_region_stats, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_X, WIN_Y, WIN_W, WIN_H = 200, 200, 300, 200
WALLPAPER = "set_wallpaper checker 16 #00ff00 #ffffff"
REGION = (WIN_X + 30, WIN_Y + 30, WIN_W - 60, WIN_H - 60)
CENTER = (WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2)

BASE = """\
layout = float
placement = center
border = 0
titlebar = none
radius = 0
shadow = 0
blur_cache = 0
warp = 24
animations = 0
background = #00ff00
"""


def spread_between(frame, what, low, high):
    stats = fx.region_stats(frame, REGION)
    for channel, name in ((0, "r"), (2, "b")):
        value = stats["std"][channel]
        if not low <= value <= high:
            raise fx.ScenarioError("%s: inside %s: std %s %.1f not in %d..%d"
                                   % (what, REGION, name, value, low, high))


def translucent(frame, what):
    # The sharp checkerboard through a half-translucent window: red and blue
    # vary between 0 and 127, so the spread is about 63.
    spread_between(frame, what, 55, 70)


def half_opaque(frame, what):
    # Half the sharp spread is hidden: the spread is roughly halved.
    spread_between(frame, what, 15, 45)


def uniform(frame, what):
    check_region_stats(frame, REGION, what, std_max=[1, 1, 1],
                       range_max=[1, 1, 1])


def blurred(frame, what):
    check_region_stats(frame, REGION, what, std_max=[3, 3, 3],
                       range_max=[6, 6, 6])


class Drag:
    def __init__(self, compositor, client_args=""):
        self.compositor = compositor
        compositor.ok(WALLPAPER)
        compositor.ok("animation_clock 1000")
        compositor.ok("spawn_client %s --size %dx%d --color 10101080 %s"
                      % (CLIENT, WIN_W, WIN_H, client_args))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")
        compositor.ok("focus 1")
        self.x = WIN_X + 10
        self.y = WIN_Y + 10

    def clock(self, ms):
        self.compositor.ok("animation_clock %d" % ms)
        self.compositor.ok("settle")
        return self.compositor.dump("-")

    def press(self):
        self.compositor.ok("pointer_press %d %d left super" % (self.x, self.y))

    def move(self, dx, dy):
        self.compositor.ok("pointer_motion %d %d"
                           % (self.x + dx, self.y + dy))

    def release(self):
        self.compositor.ok("pointer_release left")


def fades(compositor):
    drag = Drag(compositor)
    translucent(drag.clock(1000), "the window at rest is translucent")

    drag.press()
    translucent(drag.clock(1100), "a press with no motion stays translucent")

    drag.move(2, 2)
    translucent(drag.clock(1200), "2 px of motion stays translucent")

    drag.move(6, 6)
    translucent(drag.clock(1200), "the motion's own frame is still the old look")
    half_opaque(drag.clock(1300), "half way through the fade the window is half opaque")
    uniform(drag.clock(1400), "when the fade is over the window is opaque")

    drag.release()
    half_opaque(drag.clock(1500), "half way back the window is half translucent")
    translucent(drag.clock(1600), "the window is translucent again at rest")


def still_translucent(compositor):
    drag = Drag(compositor)
    translucent(drag.clock(1000), "with drag_opaque = 0 the window at rest is translucent")
    drag.press()
    drag.move(6, 6)
    translucent(drag.clock(1200), "with drag_opaque = 0 the dragged window stays translucent")
    drag.release()
    translucent(drag.clock(1300), "with drag_opaque = 0 the release stays translucent")


def blurred_drag(compositor, client_args, what):
    drag = Drag(compositor, client_args)
    rest = drag.clock(1000)
    blurred(rest, "the window at rest has its %s" % what)
    if pixel(rest, CENTER[0], CENTER[1])[1] < 100:
        raise fx.ScenarioError("the %s at rest is not over the checkerboard" % what)

    drag.press()
    blurred(drag.clock(1100), "a press with no motion keeps the %s" % what)
    drag.move(6, 6)
    moved = drag.clock(1200)
    uniform(moved, "the dragged window is opaque over the %s" % what)
    if pixel(moved, CENTER[0], CENTER[1])[1] >= 100:
        raise fx.ScenarioError("the dragged window is still translucent over the %s"
                               % what)
    drag.release()
    blurred(drag.clock(1400), "the %s is back on the released window" % what)


def run(extra, body, renderer=None):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(BASE + extra)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer=renderer) as compositor:
        if renderer is not None:
            with open(compositor.log_path, errors="replace") as file:
                log = file.read()
            if "Loading WLR_RENDERER option: %s" % renderer not in log:
                print("drag_opaque: skipped the %s run, this compositor did not "
                      "open that renderer on this machine" % renderer)
                return 0
        body(compositor)
    return 0


BLUR = "blur = 3 5\n"
NO_BLUR = "blur = 0 0\n"
PROTOCOL = "--blur-region 0,0,%d,%d" % (WIN_W, WIN_H)


def main():
    for renderer in (None, "vulkan"):
        if run(NO_BLUR + "drag_fade = 200\ndrag_opaque = 1\n", fades,
               renderer=renderer) != 0:
            return 1
        if run(NO_BLUR + "drag_fade = 0\ndrag_opaque = 0\n", still_translucent,
               renderer=renderer) != 0:
            return 1
        if run(BLUR + "drag_fade = 0\ndrag_opaque = 1\n",
               lambda c: blurred_drag(c, "", "blur"), renderer=renderer) != 0:
            return 1
        if run(BLUR + "drag_fade = 0\ndrag_opaque = 1\n",
               lambda c: blurred_drag(c, PROTOCOL, "protocol blur"),
               renderer=renderer) != 0:
            return 1
    print("drag_opaque: a dragged window is opaque while its blur is hidden, "
          "fades with drag_fade and returns on release")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("drag_opaque", main))
