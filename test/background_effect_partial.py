#!/usr/bin/env python3
"""A layer surface's background effect, across a partial frame.

The bar is a layer surface that asks for a blurred backdrop with
ext-background-effect-v1, and the scene answers with a blur node at the bottom of
the surface's own tree. That path is what the trail on a panel sits on, so it is
worth a case of its own: the blur must still be there after a frame that only
drew its own box, and that frame must be the same pixels as a complete render of
the same state.

`peek` is what makes the second half measurable: it reads the buffer the output
committed, and it damages nothing, so it cannot repair the state it is asked
about. `dump` next to it is the complete render to compare against — if the
partial frame left anything behind, the two differ.

The control is the same steps with the blur turned off: the surface is then a
plain translucent plate, and that has to stay clean even if the blur path does
not.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_region_equals, check_region_stats, read_ppm

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 640, 400
SURF_W, SURF_H, MARGIN = 300, 120, 24
# An overlay anchored to the top right: the compositor's placement, as the
# protocol test for the same surface does
SURF_X = WIDTH - MARGIN - SURF_W
SURF_Y = MARGIN
BOX = (SURF_X, SURF_Y, SURF_W, SURF_H)


def one_round(compositor, directory, name, blur):
    compositor.ok("set_effects blur %d %d" % ((3, 5) if blur else (0, 0)))
    compositor.ok("settle")

    base = os.path.join(directory, "%s-base.ppm" % name)
    compositor.ok("dump - %s" % base)
    base = read_ppm(base)

    # A frame whose only damage is the surface's own box: the blur node lives
    # there, so this is the frame in which it can read a backdrop that was not
    # drawn this time
    compositor.ok("perf_frame %d %d %d %d" % BOX)

    peeked = os.path.join(directory, "%s-peek.ppm" % name)
    compositor.ok("peek - %s" % peeked)
    peeked = read_ppm(peeked)

    full = os.path.join(directory, "%s-dump.ppm" % name)
    compositor.ok("dump - %s" % full)
    full = read_ppm(full)

    check_region_equals(peeked, full, (0, 0, WIDTH, HEIGHT),
                        "%s: the committed frame against a complete render"
                        % name, max_delta=0)

    if blur:
        # And the effect is really there: the surface's box is flat, which a
        # checkerboard under a translucent plate is not
        check_region_stats(full, BOX, "%s: the surface's region" % name,
                           mean_min=[40, 100, 40], mean_max=[230, 255, 235],
                           std_max=[4, 4, 4])
        if base is None:
            raise fx.ScenarioError("%s: no baseline" % name)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("border = 0\n")
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
        compositor.ok("spawn_client %s --size %dx%d --color 80808080"
                      " --layer-shell --anchor top-right --margin %d"
                      " --layer overlay --blur-region %d,%d,%d,%d"
                      % ((CLIENT, SURF_W, SURF_H, MARGIN, 0, 0, SURF_W,
                          SURF_H)))
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")

        one_round(compositor, directory, "with-blur", True)
        one_round(compositor, directory, "without-blur", False)

    print("background_effect_partial: a layer surface's blur across a partial frame")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("background_effect_partial", main))
