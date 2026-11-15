#!/usr/bin/env python3
"""How a picture meets the screen: `cover`, `contain`, `stretch`, `tile`.

`cover` was the only way and it is still the default for a bare path, so the other
three are additions that have to be told apart from it and from each other. The
picture the scenario writes has four bands, which is what makes each way visible:

* `contain` shows the whole picture at its aspect, centred: the 4:1 picture in a
  4:3 output is 800x200 in the middle, so the default colour is above and below
  it, and all four bands are on screen across the middle;
* `stretch` fills the output: the same four bands, but no colour at the top and
  the bottom;
* `tile` repeats the picture at its native size: the bands come back every 400 px
  across and every 100 px down, which no scaled draw does;
* `cover` on a 32x8 picture scales it up (75x) and crops it to the middle two
  bands: white on the left of the screen, blue on the right. A tiled or a
  stretched draw of the same picture shows other bands there, and a cover that
  only crops without scaling would show a band every 32 px.

What it catches: `contain` drawn as `cover` (no colour above the picture),
`stretch` drawn as `contain` (colour at the top), `tile` drawn as `cover` (the
bands no longer repeat), and `cover` that tiles or stretches a small picture.
"""

import os
import struct
import sys
import tempfile
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600

# The default colour under a picture: what a `contain` band shows
BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
WHITE = (255, 255, 255)
BLUE = (0, 0, 255)
YELLOW = (255, 255, 0)

BANDS = (RED, WHITE, BLUE, YELLOW)


def write_png(path, width, height, rows):
    """A PNG of RGB rows, the smallest encoder zlib allows."""
    raw = b"".join(b"\x00" + row for row in rows)

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff))

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    with open(path, "wb") as file:
        file.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
                   + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def bands(path, width, height):
    """Four vertical bands, each `width / 4` wide, in BANDS order."""
    band = width // 4
    row = b"".join(bytes(colour) * band for colour in BANDS)
    write_png(path, width, height, [row] * height)


def write(path, text):
    with open(path, "w") as file:
        file.write(text)


def frames(compositor, what):
    """A frame after the change has been drawn twice: the node exists."""
    compositor.ok("settle")
    compositor.ok("settle")
    frame = compositor.dump("-")
    if (frame["width"], frame["height"]) != (WIDTH, HEIGHT):
        raise fx.ScenarioError("%s: the capture is %dx%d" % (
            what, frame["width"], frame["height"]))
    return frame


def main():
    directory = tempfile.mkdtemp()
    config = os.path.join(directory, "config")
    wide = os.path.join(directory, "wide.png")
    small = os.path.join(directory, "small.png")
    bands(wide, 400, 100)
    bands(small, 32, 8)
    os.environ["NEW_WM_CONFIG"] = config

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # contain: 800x200 in the middle of a 600 px tall screen
        write(config, "background = contain %s\n" % wide)
        compositor.ok("reload")
        frame = frames(compositor, "contain")
        check_pixel(frame, 400, 100, "the colour above a contained picture",
                    want=BACKGROUND)
        check_pixel(frame, 400, 500, "the colour below a contained picture",
                    want=BACKGROUND)
        for x, want in zip((100, 300, 500, 700), BANDS):
            check_pixel(frame, x, 300, "a band of the contained picture "
                        "at %d" % x, want=want)

        # stretch: the same bands across the whole screen, no colour anywhere
        write(config, "background = stretch %s\n" % wide)
        compositor.ok("reload")
        frame = frames(compositor, "stretch")
        check_pixel(frame, 380, 20, "no band of colour above a stretched "
                    "picture", want=WHITE)
        check_pixel(frame, 420, 580, "and none below", want=BLUE)
        for x, want in zip((100, 300, 500, 700), BANDS):
            check_pixel(frame, x, 20, "a band of the stretched picture at %d"
                        % x, want=want)

        # tile: native size, so the bands repeat every 400 across and 100 down
        write(config, "background = tile %s\n" % wide)
        compositor.ok("reload")
        frame = frames(compositor, "tile")
        for x, want in zip((50, 150, 250, 350), BANDS):
            check_pixel(frame, x, 50, "a band of the first tile at %d" % x,
                        want=want)
        check_pixel(frame, 450, 50, "the tile repeats across", want=RED)
        check_pixel(frame, 50, 150, "the tile repeats down", want=RED)
        check_pixel(frame, 750, 450, "and in both directions at once",
                    want=YELLOW)

        # cover, the bare path: a 32x8 picture scaled 75x, middle two bands
        write(config, "background = %s\n" % small)
        compositor.ok("reload")
        frame = frames(compositor, "cover")
        check_pixel(frame, 20, 20, "the left of a covered picture", want=WHITE)
        check_pixel(frame, 700, 20, "the right of a covered picture",
                    want=BLUE)
        check_pixel(frame, 20, 580, "and covers the height as well",
                    want=WHITE)

    print("background_fit: contain centres the whole picture, stretch fills the "
          "screen, tile repeats it, cover scales and crops")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("background_fit", main))
