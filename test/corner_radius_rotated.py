#!/usr/bin/env python3
"""A rounded layer surface stays rounded on the same corner when the screen turns.

dwl's `corner_radius_rotated`: the radii are set in scene coordinates, and the
renderer maps them into the buffer that is actually drawn — and dumped. A mapping
rotated the wrong way puts the radius on a corner that sits on the screen's edge
(a notch of wallpaper cut into it) and leaves the interior corner square. The
fork had exactly that bug once: `scene_fx_options()` applied the inverse of the
output transform to the radii, so 90 and 270 were off.

The probe is a layer surface anchored to the top-left with no margin, opaque, and
dwl's `layer_corner_radii()` rounds only the corner that does not sit on the
output's edge: a corner on the edge would be a notch of wallpaper in the screen.
So of the surface's four corners exactly one is rounded, and it is the only one
that does not touch a buffer edge. In a capture that says:

* the three corners lying on the buffer's edge show the surface's own colour,
  which a radius would have cut away;
* the fourth, the interior one, shows the wallpaper — the arc;
* a little inside that arc is the surface again, so the radius is a rounded
  corner and not a corner that ate the surface.

Every transform is asked of the same surface — upright, 90, 180, 270, mirrored,
mirrored and 90 — because the mapping is the thing under test, and a radius that
is right upright and wrong at 90 is the bug this scenario exists for.

The panel's box is found in the capture rather than assumed: a rotated output
puts the surface at another place in the buffer, and the assertion is about the
corners of the surface, not about where a transform happens to place it.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
SURFACE_W, SURFACE_H = 400, 300
RADIUS = 20

BLUE = (0, 0, 255)
WALLPAPER = (0, 255, 0)

TRANSFORMS = ["normal", "90", "180", "270", "flipped", "flipped-90"]


def near(got, want, tolerance=2):
    return all(abs(a - b) <= tolerance for a, b in zip(got, want))


def surface_box(frame, what):
    """The box the blue panel covers, in the capture's pixels."""
    width, height = frame["width"], frame["height"]
    pixels = frame["pixels"]
    min_x, min_y, max_x, max_y = width, height, -1, -1
    for y in range(height):
        row = y * width * 3
        for x in range(width):
            i = row + x * 3
            # The panel's own colour, not an antialiased edge or the shadow of
            # one: the arc is drawn with blended blue, and a strict match would
            # walk along it
            if (pixels[i] < 40 and pixels[i + 1] < 40 and pixels[i + 2] > 200):
                if x < min_x:
                    min_x = x
                if x > max_x:
                    max_x = x
                if y < min_y:
                    min_y = y
                if y > max_y:
                    max_y = y
    if max_x < 0:
        raise fx.ScenarioError("%s: no panel in the capture" % what)
    return min_x, min_y, max_x - min_x + 1, max_y - min_y + 1


def inside(frame, x, y, want, what):
    got = pixel(frame, x, y)
    if not near(got, want):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r" % (what, x, y, got,
                                                              want))


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = os.path.join(directory, "config")
    with open(os.environ["NEW_WM_CONFIG"], "w") as file:
        file.write("radius = %d\n" % RADIUS)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # A layer surface is not a client, but it gets an id all the same, and
        # the id is in the OK line rather than before it
        reply = compositor.channel.line(
            "spawn_client %s --size %dx%d --color 0000ff --layer-shell"
            " --anchor top-left --margin 0 --layer overlay"
            % (CLIENT, SURFACE_W, SURFACE_H))
        compositor.ok("wait_mapped %s" % reply.split()[-1])

        for transform in TRANSFORMS:
            compositor.ok("output_transform %s" % transform)
            compositor.ok("settle")
            frame = compositor.dump()
            x, y, w, h = surface_box(frame, "the panel with the output %s"
                                     % transform)
            if (w, h) not in ((SURFACE_W, SURFACE_H), (SURFACE_H, SURFACE_W)):
                raise fx.ScenarioError("the panel with the output %s is %dx%d, "
                                       "not a %dx%d surface turned by a quarter"
                                       % (transform, w, h, SURFACE_W,
                                          SURFACE_H))

            # The corners of the surface, two pixels in from its box: the ones
            # on a buffer edge are square, and the interior one is the arc
            corners = {
                "top-left": (x + 2, y + 2),
                "top-right": (x + w - 3, y + 2),
                "bottom-left": (x + 2, y + h - 3),
                "bottom-right": (x + w - 3, y + h - 3),
            }
            rounded = []
            for name, (cx, cy) in corners.items():
                on_edge = (cx <= 2 or cy <= 2
                           or cx >= frame["width"] - 3
                           or cy >= frame["height"] - 3)
                got = pixel(frame, cx, cy)
                if on_edge:
                    if not near(got, BLUE):
                        raise fx.ScenarioError(
                            "the %s corner of the panel, on the buffer's edge, "
                            "is %r with the output %s: a radius there is a notch "
                            "of wallpaper in the screen" % (name, got, transform))
                else:
                    rounded.append(name)
                    if not near(got, WALLPAPER):
                        raise fx.ScenarioError(
                            "the %s corner of the panel is %r with the output "
                            "%s: the interior corner is the one that is rounded"
                            % (name, got, transform))
            if len(rounded) != 1:
                raise fx.ScenarioError("the panel with the output %s has %d "
                                       "interior corners (%r): exactly one corner "
                                       "can be rounded"
                                       % (transform, len(rounded), rounded))

            # Inside the arc is the surface: the radius is a corner, not a bite
            name = rounded[0]
            dx = -8 if name.endswith("right") else 8
            dy = -8 if name.startswith("bottom") else 8
            cx = x + w - 3 if name.endswith("right") else x + 2
            cy = y + h - 3 if name.startswith("bottom") else y + 2
            inside(frame, cx + dx, cy + dy, BLUE,
                   "inside the rounded %s corner of the panel with the output %s"
                   % (name, transform))

    print("corner_radius_rotated: the interior corner of an anchored surface is "
          "the rounded one in every transform, and the corners on the buffer "
          "edge stay square")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("corner_radius_rotated", main))
