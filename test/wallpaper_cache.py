#!/usr/bin/env python3
"""The optimized blur cache follows the backdrop both ways.

Ported from dwl's `wallpaper_cache_invalidation`, through fx-test's
`wallpaper_cache.py`. The window's blur is the cached one (`blur_cache = 1`,
dwl's `blur_layer`): the compositor keeps one blurred picture of the backdrop per
output and every window samples that, instead of blurring the scene again every
frame. A cache is a picture of what was below it, so it has to be invalidated
when what is below changes — and the case that broke in dwl is the backdrop
*disappearing*: the wallpaper's death left its colours behind in every window.

Three captures of the same window: over the green checkerboard, with no
backdrop at all, and over the same checkerboard restored. The first two have to
differ — a cache nobody invalidates keeps the green — and the first and the third
have to be **identical**, byte for byte: a mixture of caches, or a cache that
grew a second picture, would show here.

The first capture is taken after the wallpaper is set a second time, so all three
states are filled the same way: a dirty cache, a fully damaged output, and a blur
of a frame that was drawn in full. The first fill after the window appears is not
comparable to anything — it lands in a frame whose history depends on how many
frames ran before, and `surface_change` takes its captures the same way for the
same reason.

The region is inside the window, clear of the border and of the rounded corners.
The whole screen would not do: the wallpaper disappears there anyway, so a
whole-screen comparison passes with the cache broken.

What it catches: `kill_wallpaper` and `set_wallpaper` without
`mark_blur_caches_dirty()` — the second capture then still shows the blurred
green (mean 94.7/186.2/94.7 against an empty backdrop's ~23) and the first and
second are the same picture, so the first assertion is 0.0.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import (check_region_differs, check_region_stats,
                        check_region_within)

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
WIN_X, WIN_Y, WIN_W, WIN_H = 200, 200, 880, 320

# Inside the window, clear of the border and the rounded corners: where only the
# blur is visible
REGION = (WIN_X + 30, WIN_Y + 30, WIN_W - 60, WIN_H - 60)

CHECKER = "set_wallpaper checker 16 #00ff00 #ffffff"


def write_config(directory):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("layout = float\n"
                   "blur = 3 5\n"
                   "blur_cache = 1\n"
                   "radius = 12\n"
                   "border = 2\n")
    return path


def capture(compositor):
    """The second of two complete frames, in every state.

    The cached backdrop is filled in the frame it is drawn in, so the frame that
    follows a change still shows the cache of the frame before it.
    """
    compositor.ok("settle")
    compositor.dump("-")
    return compositor.dump("-")


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = write_config(directory)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok(CHECKER)
        compositor.spawn_client("%s --color 10101080 --size %dx%d"
                                % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))

        # The reference: a cache filled with everything already on screen
        compositor.ok(CHECKER)
        with_wallpaper = capture(compositor)

        # The backdrop goes away without being replaced: the cache has to show
        # the screen as it is now, not the wallpaper that was there
        compositor.ok("kill_wallpaper")
        without = capture(compositor)

        # And back: the same wallpaper has to give back exactly the first frame,
        # not a mixture of the two caches
        compositor.ok(CHECKER)
        restored = capture(compositor)

    for name, image in (("first", with_wallpaper), ("second", without),
                        ("third", restored)):
        if (image["width"], image["height"]) != (WIDTH, HEIGHT):
            raise fx.ScenarioError("%s is %dx%d, expected %dx%d"
                                   % (name, image["width"], image["height"],
                                      WIDTH, HEIGHT))

    # The cache followed the backdrop. A stale cache is the historical bug: the
    # region keeps the blurred green and this is 0.0
    check_region_differs(with_wallpaper, without, REGION,
                         "the cache followed the wallpaper's disappearance",
                         minimum=10.0)

    # What the window shows with no backdrop at all: the window's own colour over
    # the clear colour, which is flat — nothing of the checkerboard is left
    check_region_stats(without, REGION, "the cache is empty of the wallpaper",
                       mean_max=[40, 40, 40], std_max=[2, 2, 2],
                       range_max=[4, 4, 4])

    # What it shows while the cache is live: the blurred checkerboard, so the
    # mean is between the pattern's colours and the spread is that of a blur —
    # the raw cells would be 128 apart
    check_region_stats(with_wallpaper, REGION, "the cached backdrop is blurred",
                       mean_min=[55, 110, 55], mean_max=[110, 200, 110],
                       std_max=[4, 4, 4], range_max=[12, 8, 12])

    # The same wallpaper, and the same picture again — byte for byte
    check_region_within(with_wallpaper, restored, REGION,
                        "the restored wallpaper is the first picture again",
                        mae=0.0, max_delta=0, frac_over_8=0.0)
    check_region_stats(restored, REGION, "the restored picture is the wallpaper",
                       mean_min=[55, 110, 55], mean_max=[110, 200, 110],
                       std_max=[4, 4, 4], range_max=[12, 8, 12])

    print("wallpaper_cache: the cache followed the wallpaper both ways")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("wallpaper_cache", main))
