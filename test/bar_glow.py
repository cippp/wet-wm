#!/usr/bin/env python3
"""`bar_glow = <ms>`: a press on an icon lights that icon up.

A launcher is the one place a click has no answer of its own: the program it
starts takes a moment to have a window, and until then the bar looks like a bar
nobody pressed. The glow is that answer — the icon's own picture, drawn under it
a little bigger and faded, gone in `bar_glow` ms — and it is one node per icon,
disabled between presses, so a bar at rest draws nothing for it.

The clock is pinned, so the frames are known ones: at the press the halo is a
third of an icon wide around the rest icon, half way it is smaller and dimmer,
and at `bar_glow` it is gone. The icon itself does not change colour at any of
the three frames: the halo is below it, not a wash over it.

What it catches: a press that starts the program and lights nothing, and a glow
that is drawn once and never taken away.
"""

import os
import shutil
import struct
import sys
import tempfile
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
ICON = 24
PADDING = ICON // 8
THICKNESS = ICON + 2 * PADDING
HOVER = 5
NAME = "wetglow"

PLATE = (29, 32, 33)
PICTURE = (0, 255, 0)

GLOW = 200

CONFIG = """\
animations = 0
background = #000000
gaps = 0
border = 0
titlebar = none
smart_border = 0
icon_theme = hicolor
icon_size = %d
bar = %s
bar_place = bottom %d 0
bar_glow = %d
""" % (ICON, NAME, HOVER, GLOW)

NO_GLOW = CONFIG.replace("bar_glow = %d" % GLOW, "bar_glow = 0")


def write_png(path, colour, size):
    raw = b"".join(b"\x00" + bytes(colour) * size for _ in range(size))

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff))

    with open(path, "wb") as file:
        file.write(b"\x89PNG\r\n\x1a\n"
                   + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2,
                                                0, 0, 0))
                   + chunk(b"IDAT", zlib.compress(raw))
                   + chunk(b"IEND", b""))


def data_home():
    home = tempfile.mkdtemp(prefix="wet-glow-")
    apps = os.path.join(home, "applications")
    os.makedirs(apps)
    with open(os.path.join(apps, NAME + ".desktop"), "w") as file:
        file.write("[Desktop Entry]\n"
                   "Type=Application\n"
                   "Name=Wet Glow\n"
                   "Exec=%s --size 100x100 --color ff0000\n"
                   "Icon=%s\n" % (CLIENT, NAME))
    theme = os.path.join(home, "icons", "hicolor")
    os.makedirs(os.path.join(theme, "24x24", "apps"))
    with open(os.path.join(theme, "index.theme"), "w") as file:
        file.write("[Icon Theme]\n"
                   "Name=hicolor\n"
                   "Directories=24x24/apps\n"
                   "\n"
                   "[24x24/apps]\n"
                   "Size=24\n"
                   "Type=Fixed\n"
                   "Context=Applications\n")
    write_png(os.path.join(theme, "24x24", "apps", NAME + ".png"), PICTURE,
              ICON)
    return home


CENTRE = (WIDTH // 2, HEIGHT - THICKNESS + THICKNESS // 2)
# One device pixel into the plate above the icon: inside the halo at its
# brightest (an icon and a half wide) and outside the icon at rest
RING = (CENTRE[0], CENTRE[1] - ICON // 2 - 2)


def glow_at(compositor, clock, label):
    """The frame `clock` ms after the press, and the pixel the halo is read at."""
    compositor.ok("animation_clock %d" % clock)
    compositor.ok("settle")
    frame = compositor.dump("-")
    ring = pixel(frame, RING[0], RING[1])
    centre = pixel(frame, CENTRE[0], CENTRE[1])
    print("  %-10s ring %-16r centre %r" % (label, ring, centre))
    if any(abs(a - b) > 8 for a, b in zip(centre, PICTURE)):
        raise fx.ScenarioError("%s: the icon is %r, not the picture %r"
                               % (label, centre, PICTURE))
    return ring


def lit(colour):
    return colour[1] > 60 and colour != PLATE


def rest(colour):
    return colour == PLATE


def run(text, body):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(text)
    os.environ["WET_CONFIG"] = path
    home = data_home()
    os.environ["XDG_DATA_HOME"] = home
    try:
        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
            body(compositor)
    finally:
        os.environ.pop("WET_CONFIG", None)
        os.environ.pop("XDG_DATA_HOME", None)
        shutil.rmtree(directory, ignore_errors=True)
        shutil.rmtree(home, ignore_errors=True)


def glow(compositor):
    compositor.ok("animation_clock 0")
    # The bar comes out when the pointer is on its plate: nothing else brings it
    compositor.ok("pointer %d %d" % CENTRE)
    compositor.ok("settle")

    before = glow_at(compositor, 0, "before")
    if not rest(before):
        raise fx.ScenarioError("before the press: %r is not the plate %r"
                               % (before, PLATE))

    compositor.ok("pointer_press %d %d left" % CENTRE)
    at_press = glow_at(compositor, 0, "pressed")
    if not lit(at_press):
        raise fx.ScenarioError("at the press: %r is not a lit halo"
                               % (at_press,))

    half = glow_at(compositor, GLOW // 2, "half")
    if not lit(half):
        raise fx.ScenarioError("half way: %r is not a lit halo" % (half,))
    if half[1] >= at_press[1]:
        raise fx.ScenarioError("half way the halo is as bright as at the press: "
                               "%r against %r" % (half, at_press))

    end = glow_at(compositor, GLOW + 1, "after")
    if not rest(end):
        raise fx.ScenarioError("after %d ms: %r is still lit" % (GLOW, end))


def dark(compositor):
    compositor.ok("animation_clock 0")
    compositor.ok("pointer %d %d" % CENTRE)
    compositor.ok("settle")
    before = glow_at(compositor, 0, "before")
    compositor.ok("pointer_press %d %d left" % CENTRE)
    pressed = glow_at(compositor, 0, "pressed")
    if pressed != before:
        raise fx.ScenarioError("bar_glow = 0: %r against %r"
                               % (pressed, before))


def main():
    print(" bar_glow = %d" % GLOW)
    run(CONFIG, glow)
    print(" bar_glow = 0")
    run(NO_GLOW, dark)
    print("bar_glow: a press on an icon lights it up and the light goes out")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("bar_glow", main))
