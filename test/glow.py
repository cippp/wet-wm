#!/usr/bin/env python3
"""`glow`, `glow_range`, `glow_power`, `glow_color`: a light ring around a window.

The window has a dark backdrop, a border and rounded corners, and the glow is red:
a pixel a few pixels outside the frame is brighter than the backdrop, the light
fades with distance, the rounded corner receives less light than the straight
edge (a square ring would light the corner square), and a pixel `glow_range + 2`
pixels out is the backdrop again. Both renderers are checked.

With `glow = 0` the frame has to be byte for byte the one without the line: no
node and no damage, as every other effect at 0.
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
BACKGROUND = (16, 16, 16)
RANGE = 24

BASE = """\
layout = float
placement = center
border = 4
titlebar = none
radius = 8
shadow = 0
blur = 0
background = #101010
animations = 0
smart_border = 0
"""

GLOW = BASE + """\
glow = 100
glow_range = 24
glow_power = 2
glow_color = #ff0000
"""

# The content is 300x200 with border 4: moved to (200, 200), the frame's outer
# box is (196, 196) and the content's box starts at (200, 200).
CONTENT_LEFT, CONTENT_TOP = 200, 200


def write_config(compositor_config):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(compositor_config)
    os.environ["WET_CONFIG"] = path


def setup(compositor):
    compositor.ok("animation_clock 1000")
    compositor.spawn_client("%s --size 300x200 --color 0000ff" % CLIENT,
                            control=True)
    compositor.ok("wait_mapped 1")
    compositor.ok("settle")
    compositor.ok("move 1 %d %d" % (CONTENT_LEFT, CONTENT_TOP))
    compositor.ok("settle")


def run(config, body, renderer=None):
    write_config(config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer=renderer) as compositor:
        setup(compositor)
        compositor.ok("focus 1")
        compositor.ok("settle")
        body(compositor)
    return 0


def check(compositor):
    frame = compositor.dump("-")

    def good(got):
        return (got[0] > BACKGROUND[0] + 25 and got[1] < 60
                and got[2] < 60)

    # A few pixels outside the frame's left edge, at mid-height
    edge_at = (CONTENT_LEFT - 4 - 3, 300)
    edge = pixel(frame, *edge_at)
    if not good(edge):
        raise fx.ScenarioError("the glow just outside the edge is %r, not red "
                               "over the dark backdrop" % (edge,))

    # Half the range out: dimmer than the edge, and still lighter than the room
    midway_at = (CONTENT_LEFT - 4 - 12, 300)
    midway = pixel(frame, *midway_at)
    if not (good(midway) and midway[0] < edge[0]):
        raise fx.ScenarioError("the glow %d px out is %r, not dimmer than the "
                               "edge %r" % (12, midway, edge))

    # Just past the range: clean backdrop
    clean_at = (CONTENT_LEFT - 4 - RANGE - 2, 300)
    clean = pixel(frame, *clean_at)
    if clean != BACKGROUND:
        raise fx.ScenarioError("the glow reaches past glow_range: %r at %r, "
                               "want backdrop %r" % (clean, clean_at, BACKGROUND))

    # Outside the rounded corner, along its diagonal: the arc must cut the
    # light (a square box would light this point about as much as the edge)
    corner_at = (CONTENT_LEFT - 5, CONTENT_TOP - 5)
    corner = pixel(frame, *corner_at)
    if not (good(corner) and corner[0] < edge[0] - 15):
        raise fx.ScenarioError("the corner is as lit as the straight edge: %r "
                               "at %r against edge %r: the glow is a square"
                               % (corner, corner_at, edge))

    # The content itself is untouched
    inside = pixel(frame, CONTENT_LEFT + 150, CONTENT_TOP + 100)
    if inside != (0, 0, 255):
        raise fx.ScenarioError("the window's body is %r, not blue" % (inside,))


def main():
    for renderer in (None, "vulkan"):
        if run(GLOW, check, renderer) != 0:
            return 1

    # `glow = 0` (the default, and with the other keys at 0 too) is the frame
    # without the lines: no glow node and no difference
    write_config(BASE)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        setup(compositor)
        compositor.ok("focus 1")
        compositor.ok("settle")
        plain = compositor.dump("-")

    write_config(GLOW.replace("glow = 100", "glow = 0"))
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        setup(compositor)
        compositor.ok("focus 1")
        compositor.ok("settle")
        zero = compositor.dump("-")

    if plain["pixels"] != zero["pixels"]:
        raise fx.ScenarioError("`glow = 0` changed the frame")

    print("glow: a red ring outside the window, gone at glow_range, rounded "
          "at the corners, 0 is the frame without it")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("glow", main))
