#!/usr/bin/env python3
"""The blur behind a window is rounded like the window, not like a sheet.

`client_apply_effects()` gives a window a blur node the size of its surface, and
the node was a plain rectangle: under a window with a big radius, the corner
square of that rectangle is outside the window's own mask, so what showed there
was blurred backdrop — a soft grey corner of a window that has no pixel there,
where the wallpaper should be sharp.

The probe is the wallpaper's own checker: outside the window's arc a pixel is one
of the two checks, 4 px of pure green or pure white, and a blurred check is
neither — the blur of a checker is the average of the two, which is what the
square sheet drew there. The probe is six pixels in from the window's top-left
corner, which a 40 px circle leaves outside its mask.

The `squircle` line is not part of the check: the blur's mask takes the window's
exponent along with its radii, so the two agree whatever the exponent is, and the
difference would only show if they were told different shapes.

Both renderers, because the rounded blur is the one path they build differently:
on Vulkan the blurred image is drawn with the texture shader, whose last vec4 is
a colour filter and not a rect's vignette — a zeroed filter multiplies the
picture to black, so a Vulkan-only run is what the probe below fails on.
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

CHECKER = "set_wallpaper checker 4 #00ff00 #ffffff"
GREEN = (0, 255, 0)
WHITE = (255, 255, 255)


def config(squircle=None):
    text = ("blur = 3 5\n"
            # The corner probed is the window's own; with a bar the top edge
            # belongs to the bar and the body under it is square
            "titlebar = none\n"
            "blur_cache = 0\n"
            "radius = %d\n"
            "border = 0\n"
            # The lone tiled window is decorated like any other, so it is the
            # one shape here
            "smart_border = 0\n" % RADIUS)
    if squircle is not None:
        text += "squircle = %d\n" % squircle
    return text


def a_check(px):
    """One of the two checks: a blurred checker is the average of them, which is
    neither."""
    return px == GREEN or px == WHITE


def run(renderer):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(config())
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer=renderer) as compositor:
        compositor.ok(CHECKER)
        compositor.ok("animation_clock 0")
        compositor.ok("spawn_client %s --size %dx%d --color 202020"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")

        frame = compositor.dump("-")

        # Where the window is: its own colour, which the checker is not
        dark = [(x, y) for y in range(0, HEIGHT, 2) for x in range(0, WIDTH, 2)
                if pixel(frame, x, y) == (0x20, 0x20, 0x20)]
        if not dark:
            raise fx.ScenarioError("no window in the frame (%s)" % renderer)
        x0 = min(x for x, _ in dark)
        y0 = min(y for _, y in dark)

        # Six pixels in from the corner: outside a 40 px circle, on the checker
        corner = pixel(frame, x0 + 6, y0 + 6)
        if not a_check(corner):
            raise fx.ScenarioError("the blur is a square sheet on %s: (%d,%d) is"
                                   " %r, the blurred checker, not a check"
                                   % (renderer, x0 + 6, y0 + 6, corner))

        # ...and the mask is still there: the window's own arc is dark
        if pixel(frame, x0 + RADIUS // 2, y0 + RADIUS // 2) != (0x20, 0x20,
                                                               0x20):
            raise fx.ScenarioError("the window's corner is not drawn on %s: "
                                   "(%d,%d) is %r"
                                   % (renderer, x0 + RADIUS // 2,
                                      y0 + RADIUS // 2,
                                      pixel(frame, x0 + RADIUS // 2,
                                            y0 + RADIUS // 2)))


def main():
    run("gles2")
    run("vulkan")
    print("blur_corner: the blur under a rounded window is rounded too, on "
          "both renderers")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except fx.ScenarioError as error:
        print("blur_corner: %s" % error, file=sys.stderr)
        sys.exit(1)
