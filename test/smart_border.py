#!/usr/bin/env python3
"""dwl's `smart_border`: the only tiled window on an output has no border.

A lone tiled window is the desktop, so a frame around it is a frame around the
screen — and with a border in the layout, the ring of wallpaper it leaves around
itself is the same thing seen from the other side. Both halves are asserted here,
in pixels, because each half alone can be wrong in a way that looks right:

* no frame: the window's magenta reaches the output's corner at (1, 1) and its
  edge at (799, 300). A border that is drawn shows as the focus blue there.
* no room kept for it: the same pixels are the window and not the wallpaper,
  which is what a layout still insetting the buffer by `border` leaves behind.

Then a second window arrives, and both are decorated — the master's blue border
and the stack's grey one — so the option is not "no borders at all". The focused
window is floated next: the window left in the tiling is alone again and loses
its frame, while the floating one keeps the one it always had (dwl draws a
floating window decorated whatever else is on screen). Putting it back hands the
border to both again, which is the direction a stale frame would survive. Then
the layout goes to monocle and one of the two windows closes, which is the other
half of what the option is for: the window that is left has the whole area with
or without a neighbour, so its frame going away is the count, not the layout.
The file ends by turning the option off, and the lone window is framed again —
with the insets, which is the picture this compositor drew before `smart_border`.

What it catches: the option ignored (a border on the lone window), the border
taken off the window but left in its box (a ring of wallpaper), a neighbour that
arrives or leaves without the frames following, a floating window treated as
part of the tiling, and a `smart_border = 0` that is not one (the option is on
by default, and off has to mean the old picture).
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
BLUE = (0, 0, 255)
FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)

# The default is dwl's: on. `border = 8` is wide enough to read in a pixel and
# narrow enough that the master column of two windows is still there to check
CONFIG = """\
border = 8
"""


def write_config(path, text=CONFIG):
    with open(path, "w") as file:
        file.write(text)


def near(got, want, tolerance):
    return all(abs(a - b) <= tolerance for a, b in zip(got, want))


def check(frame, x, y, want, what, tolerance=0):
    got = pixel(frame, x, y)
    if not near(got, want, tolerance):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def colour_bounds(image, want):
    """The box one colour covers in a capture, as (left, top, right, bottom).

    The floating window is placed by the WM (`cascade` here), so its box is not a
    number this file can compute: it is found in the picture instead, and the
    frame is then read from around the box that was found
    """
    width, height = image["width"], image["height"]
    pixels = image["pixels"]
    left, top, right, bottom = width, height, -1, -1
    for y in range(height):
        row = y * width * 3
        for x in range(width):
            at = row + x * 3
            if (pixels[at], pixels[at + 1], pixels[at + 2]) == want:
                left = min(left, x)
                top = min(top, y)
                right = max(right, x)
                bottom = max(bottom, y)
    if right < 0:
        raise fx.ScenarioError("no %r in the capture" % (want,))
    return left, top, right, bottom


def pump(compositor, x, y, want, what, timeout=10, tolerance=0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        compositor.ok("settle")
        frame = compositor.dump("-")
        if near(pixel(frame, x, y), want, tolerance):
            return frame
    raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                           % (what, x, y, pixel(frame, x, y), want))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    write_config(path)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # One window: the whole output, no frame around it
        compositor.spawn_client("%s --size 300x200 --color ff00ff" % CLIENT,
                                control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("layout tile")

        lone = pump(compositor, 1, 1, MAGENTA, "the lone window's corner")
        check(lone, WIDTH - 2, HEIGHT // 2, MAGENTA,
              "the lone window's right edge")
        check(lone, WIDTH // 2, HEIGHT - 2, MAGENTA,
              "the lone window's bottom edge")

        # A second window: the tiling has two, so both are framed again
        compositor.spawn_client("%s --size 200x150 --color 0000ff" % CLIENT,
                                control=True)
        compositor.ok("wait_mapped 2")
        both = pump(compositor, 4, HEIGHT // 2, FOCUSED,
                    "the master's border once it has a neighbour")
        # The grey is a value the shader rounds, so it is allowed a step
        check(both, 443, HEIGHT // 2, UNFOCUSED, "the stack's border",
              tolerance=2)
        check(both, 500, HEIGHT // 2, MAGENTA,
              "the stack's window, not its border")

        # The focused window floats: the one left in the tiling is alone and loses
        # its frame, while the floating one takes a box of its own — smaller than
        # the layout's — and keeps the frame it always had
        compositor.ok("key f")
        floated = pump(compositor, 1, 1, MAGENTA,
                       "the lone tiled window's corner, the floating one out")
        check(floated, WIDTH - 2, HEIGHT // 2, MAGENTA,
              "the tiled window's right edge")
        check(floated, WIDTH // 2, HEIGHT - 2, MAGENTA,
              "the tiled window's bottom edge")
        left, top, _, bottom = colour_bounds(floated, BLUE)
        if left <= 12 or bottom >= HEIGHT - 1:
            raise fx.ScenarioError("the floating window is not a box inside the"
                                   " screen: it starts at %d and ends at %d"
                                   % (left, bottom))
        check(floated, left - 4, (top + bottom) // 2, FOCUSED,
              "the floating window's border")
        check(floated, left - 12, (top + bottom) // 2, MAGENTA,
              "the screen the floating window is over")

        # ...and back in the tiling: two windows, two frames. The window that
        # comes back joins at the end of the order (test/tile_from_float.py),
        # so the one that stayed is the master and the returned one is the
        # stack — with the focus it had while it floated
        compositor.ok("key f")
        again = pump(compositor, WIDTH - 2, HEIGHT // 2, FOCUSED,
                     "the stack's border when the window comes back",
                     tolerance=2)
        check(again, 4, HEIGHT // 2, UNFOCUSED, "the master's border",
              tolerance=2)

        # Monocle, and one of the two windows closes: the box the layout gives
        # the one that is left is the whole area either way, so this is the
        # "monocle or a single tiled window" the option is for, and not a
        # consequence of the tiling layout's master column getting wider
        compositor.ok("layout monocle")
        pump(compositor, 4, HEIGHT // 2, FOCUSED,
             "the framed window in monocle")
        compositor.ok("signal_client 1 TERM")
        alone = pump(compositor, 1, 1, BLUE,
                     "the lone monocle window's corner")
        check(alone, WIDTH // 2, HEIGHT // 2, BLUE,
              "the window that is left")

        # The file turns the option off: the lone window is framed again, insets
        # and all, which is the picture this compositor drew before the option
        # existed. A save is followed by `reload`: the config file is not the
        # watched one
        write_config(path, CONFIG + "smart_border = 0\n")
        compositor.ok("reload")
        # The wait is on the bottom ring and not the top one: the top of the
        # frame is drawn for the box the window had before the reload too (a
        # strip at y=0 is a strip at y=0 whether the window is inset or not),
        # so a frame from before the configure has landed would satisfy it and
        # the next line would read a window that still fills the output
        off = pump(compositor, WIDTH // 2, HEIGHT - 4, FOCUSED,
                   "the bottom of the ring, the option off", timeout=15)
        check(off, 1, 1, FOCUSED, "the corner of the ring, the option off")

    print("smart_border: a lone tiled window fills the output with no frame, "
          "and a neighbour brings the frames back")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("smart_border", main))
