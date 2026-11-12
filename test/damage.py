#!/usr/bin/env python3
"""dwl's `damage_on_move`, run against new-wm.

The scenario is `dwl/tests/scenarios/damage_on_move.yaml`, ported with the
mapping in `docs/new-wm.md` ("dwl's scenarios on new-wm"): a 16 px checkerboard,
a translucent 400x300 window moved across it and back, and the two ends compared
pixel for pixel. What it catches is a move that leaves a remnant where the window
was or a hole where it went — the damage of a move, not the placement.

Three mappings, and each is a difference the port documents:

* `float: "0 1"` has no command here: every client new-wm maps is floating and
  cascaded, and only `layout tile` puts it in the layout;
* `resize: "0 400 300"` has no command here either, so the size is asked for at
  spawn (`--size 400x300`) — the same client, the same size, one step earlier;
* the checkerboard is written here with zlib instead of read from
  `dwl/tests/assets`: 1280x720 of 16 px cells, green and white, the same pattern
  (`dwl/tools/gen_assets.py`, `checker()`).

The assertions are the original's: the two positions differ, and the frame after
the move back is the frame from before the move, exactly (delta 0 — the same
state reached two ways must give the same pixels). Two more say where the
remnant would be: the area the window left is the bare wallpaper again, and the
window at (700,380) is still translucent over the cells that are now under it.
"""

import os
import struct
import sys
import tempfile
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import (check_differs, check_region_equals, check_region_stats,
                        pixel)

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
CELL = 16
GREEN = (0, 255, 0)
WHITE = (255, 255, 255)
WINDOW_W, WINDOW_H = 400, 300


def write_png(path, width, height, rows):
    raw = b"".join(b"\x00" + row for row in rows)

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff))

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    with open(path, "wb") as file:
        file.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
                   + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def checker(path):
    """Green and white, 16 px a cell: what a blur or a remnant changes."""
    rows = []
    for y in range(HEIGHT):
        row = b""
        for x in range(WIDTH):
            white = ((x // CELL) + (y // CELL)) % 2 == 1
            row += bytes(WHITE if white else GREEN)
        rows.append(row)
    write_png(path, WIDTH, HEIGHT, rows)


def main():
    directory = tempfile.mkdtemp()
    image = os.path.join(directory, "checker.png")
    checker(image)
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("wallpaper_path = %s\n" % image)
    os.environ["NEW_WM_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        wall = compositor.dump("-")
        if pixel(wall, 0, 0) != GREEN or pixel(wall, CELL, 0) != WHITE:
            raise fx.ScenarioError("the checkerboard is not on the output")

        compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                      % (CLIENT, WINDOW_W, WINDOW_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 100 100")
        compositor.ok("settle")
        at_100 = compositor.dump("-")

        compositor.ok("move 1 700 380")
        compositor.ok("settle")
        at_700 = compositor.dump("-")

        compositor.ok("move 1 100 100")
        compositor.ok("settle")
        back = compositor.dump("-")

        # The move did something: two positions, two frames
        check_differs(at_100, at_700, "the window moved")

        # And the move back is the frame from before the move, exactly
        check_region_equals(at_100, back, (0, 0, WIDTH, HEIGHT),
                            "the same state reached two ways", max_delta=0)

        # Where the window was: the wallpaper, not a remnant of the window
        check_region_equals(wall, at_700, (100, 100, WINDOW_W, WINDOW_H),
                            "the area the window left", max_delta=0)

        # Where the window is: translucent over the cells under it, so the
        # window's own pixels are darker than the wallpaper but not black
        check_region_stats(at_700, (700, 380, WINDOW_W, WINDOW_H),
                           "the window at its new place",
                           mean_min=[1, 1, 1], mean_max=[200, 200, 200])
        shade = pixel(at_700, 900, 530)
        if not 1 <= shade[0] <= 200:
            raise fx.ScenarioError(
                "the window at (900,530) is %r, not the wallpaper dimmed"
                % (shade,))

    print("damage: a move leaves the wallpaper where it was, and the way back is"
          " the frame before the move")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("damage", main))
