#!/usr/bin/env python3
"""The blurred backdrop under a rounded window is the scene, not black.

A window with `corner_radii` gets a blur node with the same corners, and on
Vulkan that node is drawn with the texture shader — whose last per-instance vec4
is a texture's colour filter, where a rect's is its vignette. Filling it as a
vignette (`FX_VIGNETTE_NONE`, three zeroes) made the filter multiply the picture
to black: a zero contrast and brightness is black, not "no filter". The corners
still cut the node, so what showed was a sharp wallpaper outside the arc and a
black window inside it — a blur that disappeared exactly when the window was
rounded, and only on Vulkan.

The probe is a translucent window over a checker: the checks average to one
colour under a blur (`std` near 0), and a missing or black blur is not that
colour at all. `layout = tile` with one window gives it the whole output, so the
region below is the window's interior, clear of the border and the arc.

Both renderers, because the divergence is Vulkan's: GLES2 draws the same node
through the rounded shader and has always been black-free.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_region_stats

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

# Inside the window, clear of the 8 px arc and of the screen's own edge
REGION = (200, 150, 400, 300)

CONFIG = """\
layout = tile
gaps = 0
border = 0
titlebar = none
smart_border = 0
blur = 3 5
blur_cache = 0
corner_radii = 8 8 8 8
squircle = 1
"""


def run(renderer):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer=renderer) as compositor:
        compositor.ok("set_wallpaper checker 16 #00ff00 #ffffff")
        compositor.ok("animation_clock 0")
        # Half of 0x101010, so the window is a window and not a lid
        compositor.spawn_client("%s --color 10101080 --size 300x200" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")

        frame = compositor.dump("-")
        # The same bands blur_resample uses for this checker: the blur's mean
        # is the average of the two checks under half of 0x101010, and the
        # spread is what a blur of a checker is (a black node has std 0 and a
        # mean of 16, the window's own colour)
        check_region_stats(frame, REGION,
                           "the backdrop under the rounded window on %s"
                           % renderer,
                           mean_min=[60, 120, 60], mean_max=[100, 170, 100],
                           std_max=[2, 2, 2], range_max=[4, 4, 4])


def main():
    run("gles2")
    run("vulkan")
    print("blur_round_tile: the blur under a rounded window is the backdrop, "
          "on both renderers")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("blur_round_tile", main))
