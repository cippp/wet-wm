#!/usr/bin/env python3
"""The title bar's icon pins a window to the infobar for every workspace.

The left end of a floating window's bar carries the window's application icon.
A press on it makes the window sticky: the infobar grows a cell for it that is
drawn on every workspace, and a press on that cell shows the window's workspace,
restores it if it was minimized and focuses it. A second press on the icon puts
it back, and the cell goes with it.

What this checks:

* the icon is drawn at the bar's left end: its picture's colour is at the centre
  of the icon box;
* a press on it gives the window a cell on its own workspace — the plate grows
  by one cell and the cell carries the application's picture;
* on another workspace the window's own pixels are gone, and the cell is still
  on that workspace's bar; a press on the cell switches back to the window's
  workspace and focuses it;
* the same for a sticky window that is also minimized: the cell stays on every
  workspace and the press brings the window back;
* a second press on the icon turns the pin off and the cell goes away.
"""

import os
import shutil
import struct
import sys
import tempfile
import time
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
ICON = 24
DOT = ICON // 3
DOT_GAP = ICON // 6
PADDING = ICON // 8
THICKNESS = ICON + 2 * PADDING
DOTS = 9 * DOT + 8 * DOT_GAP
BAR = 30
ICON_SIDE = BAR - 12
ICON_X = 8
BG = (0, 255, 0)
WINDOW = (255, 0, 0)
PICTURE = (0, 255, 255)
WIN_X, WIN_Y, WIN_W, WIN_H = 100, 100, 300, 200

CONFIG = """\
layout = float
infobar = bottom
border = 0
animations = 0
background = #00ff00
titlebar = float
titlebar_height = %d
icon_theme = hicolor
icon_size = %d
""" % (BAR, ICON)


def write_png(path, colour, size):
    raw = b"".join(b"\x00" + bytes(colour) * size for _ in range(size))

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff))

    with open(path, "wb") as file:
        file.write(b"\x89PNG\r\n\x1a\n"
                   + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size,
                                                8, 2, 0, 0, 0))
                   + chunk(b"IDAT", zlib.compress(raw))
                   + chunk(b"IEND", b""))


def data_home():
    home = tempfile.mkdtemp(prefix="wet-sticky-")
    apps = os.path.join(home, "applications")
    os.makedirs(apps)
    with open(os.path.join(apps, "umbrella-toplevel.desktop"), "w") as file:
        file.write("[Desktop Entry]\n"
                   "Type=Application\n"
                   "Name=Wet Sticky\n"
                   "Exec=true\n"
                   "Icon=wet-sticky\n")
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
    write_png(os.path.join(theme, "24x24", "apps", "wet-sticky.png"),
              PICTURE, ICON)
    return home


def plate_left(frame):
    y = HEIGHT - THICKNESS + 1
    for x in range(WIDTH):
        if pixel(frame, x, y) == (29, 32, 33):
            return x
    raise fx.ScenarioError("sticky: no infobar plate at the bottom")


def cell_centre(frame):
    return (plate_left(frame) + PADDING + DOTS + ICON,
            HEIGHT - THICKNESS + THICKNESS // 2)


def icon_centre():
    return WIN_X + ICON_X + ICON_SIDE // 2, WIN_Y - BAR + (BAR - ICON_SIDE) // 2


def check(frame, point, want, what):
    got = pixel(frame, point[0], point[1])
    if got != want:
        raise fx.ScenarioError("sticky: %s at %s is %r, not %r"
                               % (what, point, got, want))


def toggle_icon(compositor):
    at = icon_centre()
    compositor.ok("pointer_press %d %d left" % at)
    compositor.ok("pointer_release left")
    compositor.ok("settle")
    time.sleep(0.15)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path
    home = data_home()
    previous = {name: os.environ.get(name)
                for name in ("XDG_DATA_HOME", "XDG_DATA_DIRS")}
    os.environ["XDG_DATA_HOME"] = home
    os.environ["XDG_DATA_DIRS"] = "/nonexistent"
    try:
        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
            compositor.spawn_client(
                "%s --size %dx%d --color ff0000 --title sticky"
                % (CLIENT, WIN_W, WIN_H))
            compositor.ok("wait_mapped 1")
            compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
            compositor.ok("focus 1")
            compositor.ok("settle")
            time.sleep(0.2)
            frame = compositor.dump("-")
            check(frame, icon_centre(), PICTURE, "the window's icon")

            # Nothing pinned yet: the plate is only the dots and the modules.
            base_left = plate_left(frame)

            toggle_icon(compositor)
            frame = compositor.dump("-")
            if plate_left(frame) != base_left - (ICON // 2 + ICON + ICON // 2) // 2:
                raise fx.ScenarioError(
                    "sticky: the plate did not grow by a cell: %d from %d"
                    % (plate_left(frame), base_left))
            check(frame, cell_centre(frame), PICTURE,
                  "the pinned window's cell on its own workspace")

            # Another workspace: the window is not drawn, its cell is.
            compositor.ok("key super+2")
            compositor.ok("settle")
            time.sleep(0.2)
            frame = compositor.dump("-")
            check(frame, (WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2), BG,
                  "the pinned window is not drawn on another workspace")
            check(frame, cell_centre(frame), PICTURE,
                  "the pinned window's cell on another workspace")

            # The cell activates it from there.
            at = cell_centre(frame)
            compositor.ok("pointer_press %d %d left" % at)
            compositor.ok("pointer_release left")
            compositor.ok("settle")
            time.sleep(0.2)
            frame = compositor.dump("-")
            check(frame, (WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2), WINDOW,
                  "the pinned window after its cell was pressed")
            if compositor.ok("focused")[0].strip() != "focused 1":
                raise fx.ScenarioError("sticky: the cell did not focus the window")

            # A sticky window that is also minimized keeps its cell everywhere
            # and the press restores it.
            compositor.ok("key super+n")
            compositor.ok("settle")
            time.sleep(0.2)
            frame = compositor.dump("-")
            check(frame, (WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2), BG,
                  "the sticky minimized window")
            compositor.ok("key super+3")
            compositor.ok("settle")
            time.sleep(0.2)
            frame = compositor.dump("-")
            check(frame, cell_centre(frame), WINDOW,
                  "the sticky minimized window's thumbnail on workspace 3")
            at = cell_centre(frame)
            compositor.ok("pointer_press %d %d left" % at)
            compositor.ok("pointer_release left")
            compositor.ok("settle")
            time.sleep(0.2)
            frame = compositor.dump("-")
            check(frame, (WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2), WINDOW,
                  "the sticky minimized window after its cell was pressed")
            if compositor.ok("focused")[0].strip() != "focused 1":
                raise fx.ScenarioError(
                    "sticky: the cell did not focus the restored window")

            # Back on its own workspace, the icon turns the pin off.
            toggle_icon(compositor)
            frame = compositor.dump("-")
            if plate_left(frame) != base_left:
                raise fx.ScenarioError(
                    "sticky: the cell stayed after the pin was turned off: "
                    "%d, not %d" % (plate_left(frame), base_left))
            compositor.ok("key super+2")
            compositor.ok("settle")
            time.sleep(0.2)
            frame = compositor.dump("-")
            if plate_left(frame) != base_left:
                raise fx.ScenarioError(
                    "sticky: an unpinned window still has a cell on another "
                    "workspace")
    finally:
        for name, value in previous.items():
            if value is None:
                os.environ.pop(name, None)
            else:
                os.environ[name] = value
        shutil.rmtree(home, ignore_errors=True)

    print("sticky: the window icon pins the cell to every workspace")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("sticky", main))
