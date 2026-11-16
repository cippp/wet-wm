#!/usr/bin/env python3
"""A layer surface that touches no edge rounds all four of its corners.

dwl's `layer_shell_notification.yaml`, the complement of `layer_corners.py`: a
notification (dunst's shape) is a layer surface anchored to a corner with a
margin, so it is not glued to any screen edge and every corner of it is free.
dwl's `layer_corner_radii()` rounds a corner only when it is not on the output's
edge, and here that is all four — a rule that went by the anchor instead of the
box would leave the top corners square on a toast with a margin, which is the
regression this scenario is for.

A 300x120 surface anchored to the top-right corner with a 24 px margin, a 20 px
radius and a green wallpaper, so the box is (476,24)-(776,144):

* (626, 84), inside it: the surface's colour;
* the four corners (477,25), (774,25), (477,142), (774,143): the wallpaper,
  because each arc cuts them — all four, unlike a panel on an edge;
* (486, 34), inside the top-left arc: the surface's colour, so the corners are
  rounded rather than the whole corner eaten;
* (477, 84) and (774, 84), the middle of the left and right edges: the surface's
  colour, so the rounding is the corners and not a clipped surface.

Then `set_effects radius 0`: the corners come back as a change for a surface that
is already on screen, and back again with the radius.

Mutations caught: the free edges taken from the anchor (`ANCHOR_TOP` means "not
at the top" regardless of the margin) leaves the top two corners square, which
the two top probes see; and a surface that rounds nothing keeps the corners in
the surface's colour at all four.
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
SURFACE_W, SURFACE_H = 300, 120
MARGIN = 24
RADIUS = 20

# Where the compositor put it: anchored to the top-right corner of an 800x600
# output with a 24 px margin
LEFT = WIDTH - MARGIN - SURFACE_W
TOP = MARGIN

BLUE = (0, 0, 255)
GREEN = (0, 255, 0)

# A point inside the arc of a 20 px radius, near the top-left corner
INSIDE_ARC = (LEFT + 10, TOP + 10)


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = os.path.join(directory, "config")
    with open(os.environ["NEW_WM_CONFIG"], "w") as file:
        file.write("radius = %d\n" % RADIUS)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("set_wallpaper solid 00ff00")
        # The id comes back in spawn_client's OK line: a layer surface is not a
        # client, but it is waited for the same way
        reply = compositor.channel.line(
            "spawn_client %s --size %dx%d --color 0000ff --layer-shell"
            " --anchor top-right --margin %d --layer overlay"
            % (CLIENT, SURFACE_W, SURFACE_H, MARGIN))
        compositor.ok("wait_mapped %s" % reply.split()[-1])

        picture = frame(compositor)
        check_pixel(picture, LEFT + SURFACE_W // 2, TOP + SURFACE_H // 2,
                    "the notification itself", want=BLUE)
        # All four corners are off the screen's edges: every one is rounded
        for name, x, y in (("top-left", LEFT + 1, TOP + 1),
                           ("top-right", LEFT + SURFACE_W - 2, TOP + 1),
                           ("bottom-left", LEFT + 1, TOP + SURFACE_H - 2),
                           ("bottom-right", LEFT + SURFACE_W - 2,
                            TOP + SURFACE_H - 2)):
            check_pixel(picture, x, y, "the %s corner is rounded away" % name,
                        want=GREEN)
        check_pixel(picture, INSIDE_ARC[0], INSIDE_ARC[1],
                    "inside the top-left arc is the surface", want=BLUE)
        check_pixel(picture, LEFT + 1, TOP + SURFACE_H // 2,
                    "the middle of the left edge", want=BLUE)
        check_pixel(picture, LEFT + SURFACE_W - 2, TOP + SURFACE_H // 2,
                    "the middle of the right edge", want=BLUE)

        # The radius is a change for a surface that is already there
        compositor.ok("set_effects radius 0")
        picture = frame(compositor)
        check_pixel(picture, LEFT + 1, TOP + 1,
                    "radius 0 leaves the top-left corner square", want=BLUE)

        compositor.ok("set_effects radius %d" % RADIUS)
        picture = frame(compositor)
        check_pixel(picture, LEFT + 1, TOP + 1, "and the radius comes back",
                    want=GREEN)

        if compositor.process.poll() is not None:
            raise fx.ScenarioError("the compositor exited: %s"
                                   % compositor.log_tail())

    print("layer_notification: a notification with a margin rounds all four "
          "corner(s)")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("layer_notification", main))
