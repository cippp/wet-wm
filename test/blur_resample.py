#!/usr/bin/env python3
"""A blur behind a window re-samples the wallpaper when the wallpaper changes.

Ported from dwl's `blur_resamples_on_wallpaper_change`. The window is
translucent and the only thing visible inside it is the blur of the backdrop, so
a blur that keeps the old picture shows the old wallpaper's colours: the check is
on the window's interior, where the checks of a green wallpaper become the checks
of a blue one.

The bands are properties, not a golden image: the mean says *which* wallpaper the
blur sampled (green on the first capture, blue on the second) and the spread says
it is blurred — a stale or missing blur keeps the 16 px checkerboard (std ~63)
and one Kawase pass instead of three leaves a visible wave.

What it catches here: a backdrop change that never reaches the nodes under it,
which is the wallpaper command not replacing the scene node (`set_wallpaper`
without `wallpaper_apply()`). It does not catch a damage bug: the cache is off,
so every frame blurs the scene again, and `dump` full-damages the output anyway —
the narrow-damage path is what `damage_blur` and `damage.py` pin.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_region_differs, check_region_stats

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
WIN_X, WIN_Y, WIN_W, WIN_H = 200, 200, 880, 320

# Where only the blur is visible: inside the window, clear of the border and the
# rounded corners
REGION = (WIN_X + 30, WIN_Y + 30, WIN_W - 60, WIN_H - 60)

GREEN = "set_wallpaper checker 16 #00ff00 #ffffff"
BLUE = "set_wallpaper checker 16 #0000ff #ffffff"


def write_config(directory):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("layout = float\n"
                   # The region is the window's own box; a bar above it would
                   # move the window and put the bar's pixels in the region
                   "titlebar = none\n"
                   "blur = 3 5\n"
                   "radius = 12\n"
                   "border = 2\n"
                   "blur_cache = 0\n")
    return path


def capture(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def main():
    directory = tempfile.mkdtemp()
    os.environ["WET_CONFIG"] = write_config(directory)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok(GREEN)
        compositor.spawn_client("%s --color 10101080 --size %dx%d"
                                % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))

        before = capture(compositor)
        compositor.ok(BLUE)
        after = capture(compositor)

    # The blur in the window re-sampled the new backdrop. A stale blur keeps the
    # green and this is 0.0
    check_region_differs(before, after, REGION,
                         "the blur followed the wallpaper change", minimum=10.0)

    # Green wallpaper behind: the blur is smooth and green dominates. Measured
    # 79.5/143.0/79.5, and 79.1/143.0/79.1 on Vulkan; dwl's own bands are wider
    # because its window blends differently (see
    # docs/design-decisions/renderer-divergences.md), so these are the fork's
    # numbers with margin on both sides and the separation green↔blue is what
    # the assertion uses
    check_region_stats(before, REGION, "the blur samples the green wallpaper",
                       mean_min=[60, 120, 60], mean_max=[100, 170, 100],
                       std_max=[2, 2, 2], range_max=[4, 4, 4])

    # ...and blue after the change, with the same spread
    check_region_stats(after, REGION, "the blur samples the blue wallpaper",
                       mean_min=[60, 60, 120], mean_max=[100, 100, 170],
                       std_max=[2, 2, 2], range_max=[4, 4, 4])

    print("blur_resample: the blur behind the window is the new wallpaper's")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("blur_resample", main))
