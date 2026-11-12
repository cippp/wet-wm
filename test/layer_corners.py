#!/usr/bin/env python3
"""A layer surface keeps its radius only on the corners off the screen edge.

dwl's `layer_corner_radii()`: rounding a corner that sits on the output's edge
cuts a notch of the backdrop into the screen, so a panel glued to the top gets its
bottom corners rounded and stays square at the top, and a surface covering the
whole output (a wallpaper) keeps no radius at all. This compositor rounded all
four, which is what this scenario was written against: a bar with a radius showed
two notches of wallpaper on the edge it was glued to.

A 300x200 opaque surface anchored to the top-left corner with no margin, a 20 px
radius, four probes and one inside the arc:

* (2, 2), (297, 2) and (2, 197) are the corners on the top and left edges: the
  surface's own colour — rounded they would be 24 px from the arc's centre, so
  the wallpaper, which is what all-four gets;
* (297, 197) is the free corner: the wallpaper, because the arc cuts it;
* (290, 190) is inside that arc: the surface's colour, so the rounding is not
  simply eating both corners.

Then `set_effects radius 0` and back to 20: the radius is a change for what is
already on screen, so the free corner becomes square and rounded again without a
new surface.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
SURFACE_W, SURFACE_H = 300, 200
RADIUS = 20

RED = (255, 0, 0)
GREEN = (0, 255, 0)


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = os.path.join(directory, "config")
    with open(os.environ["NEW_WM_CONFIG"], "w") as file:
        file.write("radius = %d\n" % RADIUS)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # A layer surface is not a client either, but it gets an id all the same:
        # `spawn_client` answers with it in its OK line, so the reply is read
        # whole rather than as the payload before it
        reply = compositor.channel.line(
            "spawn_client %s --size %dx%d --color ff0000 --layer-shell"
            " --anchor top-left --margin 0 --layer overlay"
            % (CLIENT, SURFACE_W, SURFACE_H))
        compositor.ok("wait_mapped %s" % reply.split()[-1])

        picture = frame(compositor)
        check_pixel(picture, 2, 2, "the corner on both edges stays square",
                    want=RED)
        check_pixel(picture, SURFACE_W - 3, 2, "the corner on the top edge",
                    want=RED)
        check_pixel(picture, 2, SURFACE_H - 3, "the corner on the left edge",
                    want=RED)
        check_pixel(picture, SURFACE_W - 3, SURFACE_H - 3,
                    "the free corner is rounded away", want=GREEN)
        check_pixel(picture, SURFACE_W - 10, SURFACE_H - 10,
                    "inside the arc is still the surface", want=RED)

        # A radius is a change for the surface that is already there
        compositor.ok("set_effects radius 0")
        picture = frame(compositor)
        check_pixel(picture, SURFACE_W - 3, SURFACE_H - 3,
                    "radius 0 leaves the free corner square", want=RED)

        compositor.ok("set_effects radius %d" % RADIUS)
        picture = frame(compositor)
        check_pixel(picture, SURFACE_W - 3, SURFACE_H - 3,
                    "and the radius comes back", want=GREEN)

        if compositor.process.poll() is not None:
            raise fx.ScenarioError("the compositor exited: %s"
                                   % compositor.log_tail())

    print("layer corners: a layer surface rounds only the corners that are not "
          "on the screen edge")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("layer_corners", main))
