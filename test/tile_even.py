#!/usr/bin/env python3
"""The windows of a column split it evenly, gaps included.

The stack's rows are one length divided by their number, and the division has to
account for the gaps first: dwl's arithmetic divides what is left by the rows
left and adds the gap after each, which counts it twice. Three rows in a 600px
column with 8px gaps came out 200/196/188 — the last one short by 12px, the gaps
in the right places and the bottom row not reaching the bottom.

The fix is one share per row: the gaps come out of the length once, and the few
pixels the division leaves over go to the first rows, so two tiles differ by at
most a pixel each and the last one ends exactly on the box's edge.

The assertions are read off the colours, with one client per tile:

* the top row starts at the box's top and its last pixel is at 194 — the share
  of three rows that gets a leftover pixel;
* the gap under it is exactly `gaps` (195..202 is the wallpaper), and the middle
  row starts at 203;
* the same again under the middle row (398..405), so the second gap is the same
  width as the first;
* the bottom row's last pixel is the output's last row: nothing is left over at
  the bottom, which is what the old arithmetic lost;
* the master column is full height, because one window in is not a column to
  divide.

The mutation is the old division: the pixel at 199 is the top row's colour
instead of the wallpaper, and the middle row does not start at 203.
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
WIN_W, WIN_H = 300, 200

RED = (255, 0, 0)
BLUE = (0, 0, 255)
YELLOW = (255, 255, 0)
MAGENTA = (255, 0, 255)
BACKGROUND = (0, 255, 0)

CONFIG = """\
gaps = 8
border = 0
shadow = 0
layout = tile
"""


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["NEW_WM_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # The newest window takes the master column, so the colours go in the
        # order they will be seen: red at the bottom of the stack, magenta in
        # the master
        for colour in ("ff0000", "0000ff", "ffff00", "ff00ff"):
            compositor.ok("spawn_client %s --size %dx%d --color %s"
                          % (CLIENT, WIN_W, WIN_H, colour))
        for index in range(1, 5):
            compositor.ok("wait_mapped %d" % index)
        compositor.ok("layout tile")

        # The master's tile is (0,0,432,600) — mfact 0.55 of 800, less the gap —
        # and the stack's is (440,0,360,600), three rows of 195/195/194 with 8px
        # gaps: 584 = 600 - 2*8, split in three
        image = compositor.dump()

        check_pixel(image, 200, 0, "the master from the box's top",
                    want=MAGENTA)
        check_pixel(image, 200, 599, "the master at the box's bottom",
                    want=MAGENTA)
        check_pixel(image, 431, 300, "the master's last column", want=MAGENTA)
        check_pixel(image, 435, 300, "the gap beside the master column",
                    want=BACKGROUND)

        check_pixel(image, 600, 0, "the top row from the box's top",
                    want=YELLOW)
        check_pixel(image, 600, 194, "the top row's last pixel", want=YELLOW)
        check_pixel(image, 600, 199, "the gap under the top row",
                    want=BACKGROUND)
        check_pixel(image, 600, 203, "the middle row's first pixel", want=BLUE)
        check_pixel(image, 600, 397, "the middle row's last pixel", want=BLUE)
        check_pixel(image, 600, 401, "the gap under the middle row",
                    want=BACKGROUND)
        check_pixel(image, 600, 406, "the bottom row's first pixel", want=RED)
        check_pixel(image, 600, 599, "the bottom row's last pixel", want=RED)

    print("tile_even: a column divides evenly, gaps included")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("tile_even", main))
