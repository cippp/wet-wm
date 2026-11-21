#!/usr/bin/env python3
"""`bar = <name>`: a plate at the edge the file names, an icon per name, and a
click that starts it.

The bar is the WM's own (see `src/bar.c`): a scene rect for the plate and one
`wlr_scene_buffer` per name, above the windows. The names are `.desktop` ids, so
this scenario puts a desktop entry and a picture in a data directory of its own
(`XDG_DATA_HOME`) instead of relying on what the machine has installed — the
entry's `Exec` is the fixture client, so a click is visible as a window.

Four edges, one run each: the plate is `icon_size` plus twice its padding thick,
the icon sits in the middle of the plate along the edge and one padding across
it. Plus a run with no `bar` line, where the same pixels are the background: no
line is no bar. The last run covers a full-screen window with the bar, and reads
the icon from that frame — the bar is over the windows — then presses the icon
and waits for the entry's `Exec`.

What it catches: the plate on the wrong edge or with the wrong thickness, an icon
placed from the wrong corner of the plate, the bar drawn under the windows, a
click that does not start the entry, and a bar that appears with no line in the
file.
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
PADDING = ICON // 4
THICKNESS = ICON + 2 * PADDING
NAME = "wetbar"

PLATE = (29, 32, 33)
PICTURE = (0, 255, 0)


def write_png(path, colour, size):
    """A square of one colour: the smallest picture an icon theme can hold."""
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
    """A data directory with one entry and one theme icon in it."""
    home = tempfile.mkdtemp(prefix="wet-bar-")
    apps = os.path.join(home, "applications")
    os.makedirs(apps)
    with open(os.path.join(apps, NAME + ".desktop"), "w") as file:
        file.write("[Desktop Entry]\n"
                   "Type=Application\n"
                   "Name=Wet Bar\n"
                   "Exec=%s --size 200x150 --color ff0000\n"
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


def config(edge, with_bar=True):
    text = ("background = #000000\n"
            "gaps = 0\n"
            "border = 0\n"
            "titlebar = none\n"
            "smart_border = 0\n"
            "icon_theme = hicolor\n"
            "icon_size = %d\n" % ICON)
    if with_bar:
        text += "bar = %s\n" % NAME
        if edge is not None:
            text += "bar_position = %s\n" % edge
    return text


def centre(edge):
    """Where the middle of the one icon is, for an edge."""
    if edge == "bottom":
        return (WIDTH // 2, HEIGHT - THICKNESS + THICKNESS // 2)
    if edge == "top":
        return (WIDTH // 2, THICKNESS // 2)
    if edge == "left":
        return (THICKNESS // 2, HEIGHT // 2)
    return (WIDTH - THICKNESS + THICKNESS // 2, HEIGHT // 2)


def flat(edge):
    """A pixel of the plate that is not the icon: near the plate's start along
    the edge, in the middle across it."""
    if edge in ("bottom", "top"):
        return (4, centre(edge)[1])
    return (centre(edge)[0], 4)


def rim(edge):
    """A pixel one device pixel inside the plate's outer edge: the padding
    between the plate's border and the icon, which a plate of exactly the icon's
    size does not have."""
    if edge == "bottom":
        return (WIDTH // 2, HEIGHT - THICKNESS + 1)
    if edge == "top":
        return (WIDTH // 2, THICKNESS - 2)
    if edge == "left":
        return (THICKNESS - 2, HEIGHT // 2)
    return (WIDTH - THICKNESS + 1, HEIGHT // 2)


def run(edge, body, with_bar=True):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(config(edge, with_bar))
    os.environ["WET_CONFIG"] = path
    try:
        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
            body(compositor)
    finally:
        os.environ.pop("WET_CONFIG", None)
        shutil.rmtree(directory, ignore_errors=True)
    return 0


def edges(edge):
    def body(compositor):
        frame = compositor.dump("-")
        fx.check_pixel(frame, *centre(edge), "%s: the icon's place" % edge,
                       want=PICTURE)
        fx.check_pixel(frame, *flat(edge), "%s: the plate behind it" % edge,
                       want=PLATE)
        fx.check_pixel(frame, *rim(edge),
                       "%s: the plate is the icon plus its padding" % edge,
                       want=PLATE)
    return body


def no_bar(compositor):
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"), "no bar line: no plate", want=(0, 0, 0))
    compositor.ok("pointer_press %d %d left" % centre("bottom"))
    compositor.ok("settle")
    if compositor.ok("focused")[0].strip() != "focused 0":
        raise fx.ScenarioError("a press with no bar started a program")


def over_a_window(compositor):
    # A window that covers the screen, and the bar still reads from the frame:
    # the bar is not in the tiling and is drawn above it
    compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                  % (CLIENT, WIDTH, HEIGHT))
    compositor.ok("wait_mapped 1")
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"),
                   "the bar is above a window that covers the screen",
                   want=PICTURE)
    fx.check_pixel(frame, *flat("bottom"), "and the plate is too", want=PLATE)
    # The click starts the entry, which maps a second window
    compositor.ok("pointer_press %d %d left" % centre("bottom"))
    compositor.wait_mapped(2)


def main():
    home = data_home()
    previous = {name: os.environ.get(name)
                for name in ("XDG_DATA_HOME", "XDG_DATA_DIRS")}
    os.environ["XDG_DATA_HOME"] = home
    os.environ["XDG_DATA_DIRS"] = "/nonexistent"
    try:
        for edge in ("bottom", "top", "left", "right"):
            status = run(edge, edges(edge))
            if status != 0:
                return status
        status = run("bottom", no_bar, with_bar=False)
        if status != 0:
            return status
        status = run("bottom", over_a_window)
        if status != 0:
            return status
    finally:
        for name, value in previous.items():
            if value is None:
                os.environ.pop(name, None)
            else:
                os.environ[name] = value
        shutil.rmtree(home, ignore_errors=True)
    print("bar: a plate and an icon per name on every edge, above the windows, "
          "and a click starts the entry")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("bar", main))
