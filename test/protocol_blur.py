#!/usr/bin/env python3
"""The blur a client asks for through ext-background-effect-v1, on a window.

The scene builds that node itself (F3), under the surface's own tree, so the
window's effects have to know about it too:

* its corners are the window's corners: a rounded window over a square blur
  sheet shows blurred backdrop through the corners the window cut away;
* an animated clip (a minimize slide shrinks the surface to the box it is drawn
  in) cuts the blur the same way, or the whole-size sheet stays behind the
  shrinking window and slides across the wallpaper.

The clock is pinned, so the half-way frame of minimize and restore is a known
box. The window is opaque and the wallpaper is a checkerboard: the sharp
checker is green or white, the blurred one is neither.

What it catches: the protocol blur node getting no corner radii (the corner is
the blurred checker), and the blur not being cut with the surface (the old
window's area turns blurred during the slide).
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
RADIUS = 40
# The window is placed in the centre of the output
WIN_X = (WIDTH - WIN_W) // 2
WIN_Y = (HEIGHT - WIN_H) // 2
DURATION = 200

GREEN = (0, 255, 0)
WHITE = (255, 255, 255)
WINDOW = (0x20, 0x20, 0x20)

# The infobar is for hidden windows: one taskbar cell, after the nine dots and
# the two end dots. The test presses that cell to bring the window back.
ICON = 24
DOT = ICON // 3
DOT_GAP = ICON // 6
DOTS = 9 * DOT + 8 * DOT_GAP
PADDING = ICON // 8
TASKBAR = ICON // 2 + ICON + ICON // 2
BADGE = ICON // 2 + DOT
IDLE = ICON // 2 + DOT
PLATE_LEN = DOTS + TASKBAR + BADGE + IDLE + 2 * PADDING
CELL_CENTRE = ((WIDTH - PLATE_LEN) // 2 + PADDING + DOTS + ICON // 2,
               (ICON + 2 * PADDING) // 2)

CONFIG = """\
infobar = top
layout = float
placement = center
border = 0
titlebar = none
radius = %d
shadow = 0
blur = 3 5
blur_cache = 0
animations = 0
animations[minimize] = %d
background = #00ff00
smart_border = 0
""" % (RADIUS, DURATION)


def write_config(directory):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    return path


def a_check(px):
    return px == GREEN or px == WHITE


def check(px, what):
    if not a_check(px):
        raise fx.ScenarioError("%s: %r is not the sharp checker"
                               % (what, px))


def window_corner(frame):
    # Outside a 40 px circle, six pixels in from the window's top-left corner:
    # the window's content is cut away there, and the backdrop has to show
    # through both the content and the protocol blur
    check(pixel(frame, WIN_X + 6, WIN_Y + 6),
          "the protocol blur leaks through the window's corner")
    if pixel(frame, WIN_X + RADIUS // 2, WIN_Y + RADIUS // 2) != WINDOW:
        raise fx.ScenarioError("the window's own corner is not drawn")


def run(renderer):
    directory = tempfile.mkdtemp()
    os.environ["WET_CONFIG"] = write_config(directory)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer=renderer) as compositor:
        compositor.ok("set_wallpaper checker 16 #00ff00 #ffffff")
        compositor.ok("animation_clock 1000")
        compositor.ok("spawn_client %s --size %dx%d --color 202020"
                      " --blur-region 0,0,%d,%d"
                      % (CLIENT, WIN_W, WIN_H, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("focus 1")
        compositor.ok("settle")

        window_corner(compositor.dump("-"))

        # Minimize at a pinned clock: half way the window is a small box near
        # its taskbar cell, and a point the full-size blur would cover is
        # wallpaper
        compositor.ok("key super+n")
        compositor.ok("animation_clock %d" % (1000 + DURATION // 2))
        compositor.ok("settle")
        check(pixel(compositor.dump("-"), 500, 150),
              "the minimized window's blur is still at its old size")

        compositor.ok("animation_clock %d" % (1000 + DURATION))
        compositor.ok("settle")

        # Restore from the cell: the same clip grows the blur back with the
        # window, instead of drawing a full-size sheet round the cell. A
        # quarter in, the window is still smaller than the blur sheet would be
        compositor.ok("pointer_press %d %d left" % CELL_CENTRE)
        compositor.ok("animation_clock %d" % (1000 + DURATION + DURATION // 4))
        compositor.ok("settle")
        check(pixel(compositor.dump("-"), 404, 270),
              "the restored window's blur is still at its old size")

        compositor.ok("animation_clock %d" % (1000 + 2 * DURATION))
        compositor.ok("settle")
        window_corner(compositor.dump("-"))


def main():
    run("gles2")
    run("vulkan")
    print("protocol_blur: a window's protocol blur is rounded and clipped with "
          "the window, on both renderers")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except fx.ScenarioError as error:
        print("protocol_blur: %s" % error, file=sys.stderr)
        sys.exit(1)
