#!/usr/bin/env python3
"""A window's corner can be a squircle: `squircle` in the config file.

A display's corner is not a quarter of a circle: it is a superellipse,
|x|^n + |y|^n <= 1, which leaves the straight edges at the same place but reaches
further along the diagonal. The compositor takes one exponent for the whole
scene, and 0 or 2 means the circle every corner was before the line existed.

The probe is the same window drawn twice with a 40 px radius:

* with the circle (no `squircle`, the default) the point (8,8) is outside the
  corner — 31.5 px out on both axes is 44.5 px from the corner's centre, and the
  radius is 40 — so the wallpaper shows through;
* with `squircle = 6` that point is inside — 2 * (31.5/40)^6 is 0.48, less than
  one — so it is the window's own content;
* the box's own corner, (2,2), is outside both (37.5 px out is 1.46 at the sixth
  power), so the exponent rounds the corner instead of squaring it.

The second half is the same file with a value the shader takes as the circle
(`squircle = 0`), which has to draw exactly what no line draws.

The last one is the same corner with a bar over it: the bar covers the window's
top edge, so that edge is not the window's and the body under it is square. It
was not, and the wallpaper showed in the notch at both ends of the bar — a
floating window, dragged off the top edge first, because a float placed at 0,0
has its bar above the output where nothing of it can be read.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 200, 150
RADIUS = 40

BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)
# The frame behind a focused window's corner, which is what shows where the
# window's own corner has been cut away
FOCUSED = (0, 84, 120)

CIRCLE = """\
radius = %d
# No bar: the probe is the window's own top corner, and a bar covering that
# edge makes the body under it square (the last part adds the bar back)
titlebar = none
smart_border = 0
""" % RADIUS

SQUIRCLED = CIRCLE + "squircle = 6\n"

EXPLICIT_CIRCLE = CIRCLE + "squircle = 0\n"

# The same corner with a bar over it: a floating window, because that is the one
# that gets a bar. The bar sits on the edge the body was rounding, and that edge
# is the bar's, not the window's — with the body rounded under it, the wallpaper
# showed through the notch at both ends of the bar
BAR = (SQUIRCLED.replace("titlebar = none\n", "")
       + ("titlebar = float\ntitlebar_height = 28\n"
          "rule = umbrella-toplevel \"*\" float\n"))


def run(compositor, path, contents):
    with open(path, "w") as file:
        file.write(contents)
    compositor.ok("reload")
    compositor.ok("settle")
    return compositor.dump("-")


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CIRCLE)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")

        circle = compositor.dump("-")
        check_pixel(circle, 8, 8, "the corner of a circular radius",
                    want=BACKGROUND)
        check_pixel(circle, 2, 2, "the box's own corner", want=BACKGROUND)

        squircle = run(compositor, path, SQUIRCLED)
        check_pixel(squircle, 8, 8, "the corner grown along the diagonal",
                    want=WHITE)
        # Still rounded: the box's own corner is cut away, and the frame behind
        # it shows — which at the sixth power is cut away too, so it is the
        # shadowless ring of the border and not the wallpaper
        check_pixel(squircle, 2, 2, "the corner is still rounded", want=FOCUSED)

        # And a line that says 0 is the circle: the same two pixels as with no
        # line at all, so a file that turns the shape off gets what it means
        explicit = run(compositor, path, EXPLICIT_CIRCLE)
        check_pixel(explicit, 8, 8, "squircle = 0 draws the circle",
                    want=BACKGROUND)

        # The bar covers the window's top edge, so the content's first row is
        # not a corner: it has to start at the content's own left edge. Rounded
        # under the bar, it starts a radius in, and the wallpaper shows in the
        # notch for those rows. The rule that floats the window is read at the
        # map, so this window is a new one, spawned after the reload
        compositor.ok("signal_client 1 TERM")
        compositor.ok("settle")
        with open(path, "w") as file:
            file.write(BAR)
        compositor.ok("reload")
        compositor.ok("settle")
        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.wait_mapped(2)
        compositor.ok("settle")
        # Off the top edge: a float placed at 0,0 puts its bar above the output,
        # where nothing of it can be read
        compositor.ok("pointer_press 100 75 left super")
        compositor.ok("pointer_motion 400 300")
        compositor.ok("pointer_release left")
        compositor.ok("settle")
        barred = compositor.dump("-")

        def white(px):
            return px[0] > 200 and px[1] > 200 and px[2] > 200
        rows = {}
        for y in range(HEIGHT):
            xs = [x for x in range(WIDTH) if white(pixel(barred, x, y))]
            # The bar's own title is white ink, and a line of it is no window
            if len(xs) >= 100:
                rows[y] = (xs[0], xs[-1])
        if not rows:
            raise fx.ScenarioError("no window in the barred frame")
        top = min(rows)
        left = min(first for first, _ in rows.values())
        if rows[top][0] > left + 2:
            raise fx.ScenarioError("the body rounds its corner under the bar:"
                                   " the content's first row starts at %d, its"
                                   " left edge is %d" % (rows[top][0], left))

    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except fx.ScenarioError as error:
        print("squircle: %s" % error, file=sys.stderr)
        sys.exit(1)
