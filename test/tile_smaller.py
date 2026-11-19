#!/usr/bin/env python3
"""A window that draws smaller than it was configured keeps its tile's frame.

A tiling compositor gives a window a box and the window is expected to fill it.
Some do not: foot rounds the size down to its own cell grid and lands up to a
cell short (measured on a real session: a tile of 689x710 became 680x704, a tile
of 570x231 became 570x220 — every surface a multiple of foot's 10x22 cell). The
window is then honest about what it drew and the compositor has to decide where
the difference goes.

Before this, the border, the shadow and the rounded corners were built around
what the surface drew, so the difference fell *outside* the frame: an 8px gap
became 17px of wallpaper and a column of foot windows looked misaligned, as if
the layout had miscalculated. dwl puts it inside the border, and so does this
now: the frame is the box the layout gave, and the empty strip is between the
window and its own border.

The test client's `--shrink WxH` draws that much less than it is configured, so
the difference can be asked for instead of hoped for. The assertions are one
property each:

* the master's frame reaches the edge of the tile it was given (`x = tile.right
  - 1` is the focused border, not the wallpaper);
* inside that frame, past where the client stopped, the wallpaper shows through
  — that is the leftover, and it is inside the border now;
* the window itself is where it was placed, and the part it did fill is its own
  colour;
* a window that fills its tile has no leftover at all, which is what says the
  test can tell the two apart: the unfocused window's last pixel before its
  border is still red.

There are two mutations, one per half of the fix: build the frame from the
surface again and the first assertion finds wallpaper where the border was;
tell whether a configure changes anything by the size the client drew instead of
the one it was configured with, and the second `layout tile` hangs — the client
has nothing to commit for a configure it already has, so the ack never arrives.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 300, 200

RED = (255, 0, 0)
BLUE = (0, 0, 255)
BACKGROUND = (0, 255, 0)
FOCUSED = (0, 84, 120)
UNFOCUSED = (69, 69, 69)

# What the shrinking client draws less than it is asked for
SHRINK_W, SHRINK_H = 9, 21

CONFIG = """\
gaps = 8
border = 4
shadow = 0
layout = tile
"""


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # Red first, so it ends up in the stack; blue is the newest and takes
        # the master column, and it is the one that draws short
        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff --shrink %dx%d"
                      % (CLIENT, WIN_W, WIN_H, SHRINK_W, SHRINK_H))
        compositor.ok("wait_mapped 2")
        compositor.ok("layout tile")
        # The same sizes again, which is what the next arrange asks for anyway.
        # A client that draws shorter than its box looks like a resize against
        # what it drew, and the ack for a configure that repeats the size it
        # already has never comes: this command would wait out its timeout
        compositor.ok("layout tile")

        # `layout tile` answers at the commit that acks its sizes, so what is
        # captured here is the arranged frame, not the cascade the windows
        # mapped in. The master's tile is (0,0,432,600) — mfact 0.55 of 800,
        # less the gap — and the stack's is (440,0,360,600). The border is 4,
        # so the master's window box is (4,4,424,592) and the client drew
        # (4,4,415,571) of it
        image = compositor.dump()

        check_pixel(image, 431, 300, "the master's right border, on the tile's"
                    " edge", want=FOCUSED)
        check_pixel(image, 429, 300, "the master's right border", want=FOCUSED)
        check_pixel(image, 425, 300, "the strip the client left empty, inside "
                    "the border", want=BACKGROUND)
        check_pixel(image, 300, 300, "the master where the client drew",
                    want=BLUE)

        # The same along the bottom: the client stopped 21px before the box it
        # was given, and the frame carries on to the tile's edge
        check_pixel(image, 300, 580, "the master's empty strip, below the "
                    "client", want=BACKGROUND)
        check_pixel(image, 300, 598, "the master's bottom border", want=FOCUSED)

        # The window that filled its tile has no strip: its own colour reaches
        # its border, which is what tells a frame from a leftover
        check_pixel(image, 700, 300, "the stack's content", want=RED)
        check_pixel(image, 794, 300, "the stack's last pixel before its border",
                    want=RED)
        check_pixel(image, 798, 300, "the stack's right border, on the tile's"
                    " edge", want=UNFOCUSED)

    print("tile_smaller: a window that draws short keeps its tile's frame")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("tile_smaller", main))
