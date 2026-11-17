#!/usr/bin/env python3
"""Where the ring goes when the client draws its own margins.

A window is two rectangles: the surface the client paints, and the window
geometry it declares — what the window *is*. They are the same for a client that
paints nothing but its content, and they differ in both directions for the ones
that draw their own frame:

* foot draws its title bar in subsurfaces above its buffer, so its geometry is
  larger than the surface, and a ring around the surface alone would cut through
  the title bar;
* GTK insets its window inside a surface that carries a CSD shadow, so its
  geometry is smaller than the surface, and a ring around the surface sits a
  shadow's width off the content with the backdrop showing in between (this is
  the band measured in docs/wet-wm.md, from a real xdg-desktop-portal-gtk save
  dialog).

`frame = extents` (the default, and what this compositor has always drawn) is the
first client's answer; `frame = geometry` is the second's. The test client can be
either: `--size 300x300 --geometry 20,20,260x260` is the GTK shape, 20px of
surface on every side that the window does not own.

* the default frames the surface: the ring is 20px outside the window box, with
  the surface's own margin inside it;
* `frame = geometry` frames the window: the ring is on the box, and the margin
  the client keeps is outside the ring;
* and the ring is drawn *over* the client there, because the ring inside the
  surface's area would otherwise be hidden behind an opaque margin (or tinted by
  a translucent one). Both assertions above read the ring's colour on a pixel the
  client painted, so a ring left under the surface fails the second one.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

BACKGROUND = (0, 255, 0)
MAGENTA = (255, 0, 255)
FOCUSED = (0, 84, 120)

# 20px of margin on each side of a 260px window in a 300px surface: wide enough
# to read a pixel in, and the ring is 8px, so the two never touch
MARGIN = 20
BOX_W, BOX_H = 260, 260
BOX_X, BOX_Y = 200, 150

CONFIG = """\
layout = float
border = 8
background = #00ff00
"""


def write_config(path, text=CONFIG):
    with open(path, "w") as file:
        file.write(text)


def pump(compositor, x, y, want, what, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        compositor.ok("settle")
        frame = compositor.dump()
        if pixel(frame, x, y) == want:
            return frame
        time.sleep(0.05)
    raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                           % (what, x, y, pixel(compositor.dump(), x, y), want))


def check(frame, x, y, want, what):
    got = pixel(frame, x, y)
    if got != want:
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    write_config(path)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x300 --geometry %d,%d,%dx%d "
                                "--color ff00ff"
                                % (CLIENT, MARGIN, MARGIN, BOX_W, BOX_H),
                                control=True)
        compositor.ok("wait_mapped 1")
        # Out of the tiling: a lone tiled window is the desktop, and `smart_border`
        # gives it no frame at all — this is about where the frame of a framed
        # window goes
        compositor.ok("key f")
        compositor.ok("move 1 %d %d" % (BOX_X, BOX_Y))

        # The ring on the surface's edge, which is the margin's width away from
        # the window: 200 - 20 - 8 is where the 8px ring starts
        frame = pump(compositor, BOX_X - MARGIN - 4, BOX_Y + BOX_H // 2, FOCUSED,
                     "the ring outside the window's margin")
        check(frame, BOX_X - MARGIN + 4, BOX_Y + BOX_H // 2, MAGENTA,
              "the client's margin inside the ring")
        # ...and the same on the other axis and the other side, so the frame is
        # not a pair of strips someone placed by hand
        check(frame, BOX_X + BOX_W + MARGIN + 4, BOX_Y + BOX_H // 2, FOCUSED,
              "the ring past the far margin")
        check(frame, BOX_X + BOX_W - 4, BOX_Y + BOX_H // 2, MAGENTA,
              "the client's far margin inside the ring")
        check(frame, BOX_X + BOX_W // 2, BOX_Y - MARGIN - 4, FOCUSED,
              "the ring above the margin")
        check(frame, BOX_X + BOX_W // 2, BOX_Y + BOX_H + MARGIN + 4, FOCUSED,
              "the ring below the margin")

        # The file moves the frame onto the window, and `reload` is what a saved
        # config file needs: it is not the watched one
        write_config(path, CONFIG + "frame = geometry\n")
        compositor.ok("reload")
        on_window = pump(compositor, BOX_X - 4, BOX_Y + BOX_H // 2, FOCUSED,
                         "the ring on the window's own edge")
        # The margin the client keeps is now outside the ring, painted by the
        # client, and the ring is over its pixels: that is the raise
        check(on_window, BOX_X - MARGIN + 4, BOX_Y + BOX_H // 2, MAGENTA,
              "the client's margin outside the ring")
        check(on_window, BOX_X + BOX_W + 4, BOX_Y + BOX_H // 2, FOCUSED,
              "the ring on the far edge")
        check(on_window, BOX_X + BOX_W + MARGIN - 4, BOX_Y + BOX_H // 2,
              MAGENTA, "the client's far margin outside the ring")
        check(on_window, BOX_X + BOX_W // 2, BOX_Y - 4, FOCUSED,
              "the ring on the window's top edge")
        check(on_window, BOX_X + BOX_W // 2, BOX_Y + BOX_H + 4, FOCUSED,
              "the ring on the window's bottom edge")

    print("frame_geometry: the ring follows the surface by default, and the "
          "window geometry when the file asks it to")
    return 0


if __name__ == "__main__":
    sys.exit(main())
