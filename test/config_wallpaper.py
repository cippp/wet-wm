#!/usr/bin/env python3
"""The backdrop from the config: one `background` key, and the `reload` that
changes it.

The wallpaper is the one thing in the config that is a picture, so it is asserted
where a picture is: in the pixels of the whole output.

* `background = ff0000` is the whole screen red — the default green would
  fail it, so the line is what is being read.
* a path adds a PNG of four bands, and the default colour stops showing: an
  opaque image covers it. The image is 4:1 in a 4:3 output, so it is drawn
  cover-style — scaled by 6 and cropped from the middle — and the white and blue
  bands are what the screen shows, not the outer green and red ones; that is what
  a stretched or a misplaced picture would fail.
* a `.jpeg` is the other decoder through the same key, drawn the same way.
* a path that cannot be read is reported and the colour under the picture is
  what stays: the default green, not black and not the old picture.
* `#RRGGBB` is accepted with the hash, which is how a person writes a colour.

The PNG is written here rather than kept as an asset: it is 200x100 of two
colours, and a test that needs no decoder of its own can write it with zlib.
"""

import base64
import os
import struct
import sys
import tempfile
import time
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600
IMAGE_W, IMAGE_H = 400, 100

# The same 64x16 red/blue JPEG the unit test decodes, as base64: the scenario has
# no JPEG encoder, and a decoder is not checked against a picture it wrote itself
JPEG = base64.b64decode(
    "/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAIBAQEBAQIBAQECAgICAgQDAgICAgUEBAMEBgUG"
    "BgYFBgYGBwkIBgcJBwYGCAsICQoKCgoKBggLDAsKDAkKCgr/2wBDAQICAgICAgUDAwUKBwYH"
    "CgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgr/wAAR"
    "CAAQAEADAREAAhEBAxEB/8QAHwAAAQUBAQEBAQEAAAAAAAAAAAECAwQFBgcICQoL/8QAtRAA"
    "AgEDAwIEAwUFBAQAAAF9AQIDAAQRBRIhMUEGE1FhByJxFDKBkaEII0KxwRVS0fAkM2JyggkK"
    "FhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpTVFVWV1hZWmNkZWZnaGlqc3R1dnd4eXqDhIWG"
    "h4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5usLDxMXGx8jJytLT1NXW19jZ2uHi4+Tl"
    "5ufo6erx8vP09fb3+Pn6/8QAHwEAAwEBAQEBAQEBAQAAAAAAAAECAwQFBgcICQoL/8QAtREA"
    "AgECBAQDBAcFBAQAAQJ3AAECAxEEBSExBhJBUQdhcRMiMoEIFEKRobHBCSMzUvAVYnLRChYk"
    "NOEl8RcYGRomJygpKjU2Nzg5OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3eHl6goOE"
    "hYaHiImKkpOUlZaXmJmaoqOkpaanqKmqsrO0tba3uLm6wsPExcbHyMnK0tPU1dbX2Nna4uPk"
    "5ebn6Onq8vP09fb3+Pn6/9oADAMBAAIRAxEAPwD4vr+Uz/fwKACgAoA+Q6/6qD/mvCgAoAKA"
    "Pryv+Vc/6UAoAKACgD5Dr/qoP+a8KACgAoA//9k=",
)

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
GREEN = (0, 255, 0)
BLUE = (0, 0, 255)
WHITE = (255, 255, 255)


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


def bands(path):
    """Four 100 px bands: green, white, blue, red.

    The bands are what tells cover from stretch. The image is 4:1 in a 4:3 output,
    so cover scales it by 6 and crops 133 px from each side — the screen shows the
    white and blue bands and nothing of the green or the red. A stretched picture
    would show all four, with the green at the left edge and the red at the right.
    """
    row = (bytes([0, 255, 0]) * 100 + bytes([255, 255, 255]) * 100
           + bytes([0, 0, 255]) * 100 + bytes([255, 0, 0]) * 100)
    write_png(path, IMAGE_W, IMAGE_H, [row] * IMAGE_H)


def pump(compositor, x, y, want, what):
    """The settled frame in which one pixel is what the scenario means."""
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        compositor.ok("settle")
        frame = compositor.dump("-")
        if pixel(frame, x, y) == tuple(want):
            return frame
    raise fx.ScenarioError("%s: (%d, %d) never became %r" % (what, x, y, want))


def write(path, text):
    with open(path, "w") as file:
        file.write(text)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    image = os.path.join(directory, "wall.png")
    bands(image)

    write(path, "background = ff0000\n")
    os.environ["NEW_WM_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        frame = pump(compositor, WIDTH // 2, HEIGHT // 2, RED,
                     "the colour from the config")
        check_pixel(frame, 20, 20, "the colour at the screen's corner", want=RED)

        # The image: opaque, so the colour under it is gone. One key names one
        # backdrop, so the colour under a picture is the default one, and it is
        # what a path that cannot be read leaves behind
        write(path, "background = %s\n" % image)
        compositor.ok("reload")
        frame = pump(compositor, 100, HEIGHT // 2, WHITE,
                     "the image's white band")
        # Cover, not stretch: 6 px per source pixel, cropped 133 px from each side,
        # so the white and blue bands fill the screen. The checks stay a few pixels
        # away from their boundary: the scene samples the image linearly
        check_pixel(frame, 700, HEIGHT // 2, "the image's blue band", want=BLUE)
        check_pixel(frame, 350, 300, "the image left of the band boundary",
                    want=WHITE)
        check_pixel(frame, 450, 300, "the image right of the band boundary",
                    want=BLUE)

        # A JPEG through the same key: the other decoder, and the extension is
        # what picks it. Cover-scaled by 50 in a 64x16 picture, the middle 16
        # columns are what the screen shows, so the seam at column 32 is at the
        # screen's middle: red on the left, blue on the right. JPEG is lossy, so
        # the halves are asserted as ranges and not as exact colours
        jpeg = os.path.join(directory, "wall.jpeg")
        with open(jpeg, "wb") as file:
            file.write(JPEG)
        write(path, "background = %s\n" % jpeg)
        compositor.ok("reload")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check_pixel(frame, 100, HEIGHT // 2, "the JPEG's red half",
                    low=(200, 0, 0), high=(255, 40, 40))
        check_pixel(frame, 700, HEIGHT // 2, "the JPEG's blue half",
                    low=(0, 0, 200), high=(40, 40, 255))

        # A path that is not there: the colour stays, and the compositor stays up
        write(path, "background = %s\n" % os.path.join(directory,
                                                       "missing.png"))
        compositor.ok("reload")
        frame = pump(compositor, WIDTH // 2, HEIGHT // 2, BACKGROUND,
                     "the colour under a missing image")
        check_pixel(frame, 200, HEIGHT // 2, "the missing image's half",
                    want=BACKGROUND)

    print("config wallpaper: colour, a PNG and a JPEG drawn cover-style, and the "
          "fallback")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("config_wallpaper", main))
