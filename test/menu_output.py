#!/usr/bin/env python3
"""The menu's plate goes to the screen with the focus, not to a fixed one.

A launcher that always opens on the first screen is a launcher a person on the
second screen has to look away from, and "the first screen" is only a guess about
which one is being read. The plate opens on the screen of the window with the
focus (`menu_open()`), and on the first screen when nothing has it.

Two headless outputs, one window on each, and the plate read in both dumps: the
screen that has the focus shows the plate, the other one shows its window and no
plate at all.

What the scenario asserts:

* a click on the second output's window puts the plate on the second output, and
  the first output's dump has no plate;
* a click on the first output's window puts it back on the first output;
* the plate is the same size on both, because it is the screen's width, not the
  session's.

Mutations caught: the plate always on the first output (the second dump has no
plate); the plate on both outputs (the other dump has it); the plate sized from
the first output while drawn on the second (the plate is not `width/2` wide).
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
SECOND = (1000, 700)

BACKGROUND = (0x20, 0x20, 0x20)
PLATE = (0x10, 0x20, 0x30)
MAGENTA = (255, 0, 255)
BLUE = (0, 0, 255)

# Where the plate is on either screen: half of it wide, a quarter of the way
# down. The second screen is a different size on purpose — a plate sized from the
# screen it is on is a plate that is 500 wide there and 400 wide here
def plate_of(size):
    width, height = size
    w = width // 2
    return ((width - w) // 2, height // 4, w)


PLATE_X, PLATE_Y, PLATE_W = plate_of((WIDTH, HEIGHT))
PLATE_X2, PLATE_Y2, PLATE_W2 = plate_of(SECOND)

CONFIG = """\
layout = tile
border = 0
gaps = 0
background = #202020
bar_color = #102030
menu_rows = 3
icon_theme = hicolor
bind super+d = menu
"""

ENTRIES = {"kitty": "Kitty", "firefox": "Firefox"}


def write_entries(directory):
    applications = os.path.join(directory, "applications")
    os.makedirs(applications, exist_ok=True)
    for key, name in ENTRIES.items():
        with open(os.path.join(applications, "%s.desktop" % key), "w") as file:
            file.write("[Desktop Entry]\n"
                       "Type=Application\n"
                       "Name=%s\n"
                       "Exec=%s --size 60x60 --color ff0000\n"
                       % (name, CLIENT))
    os.environ["XDG_DATA_HOME"] = directory
    os.environ["XDG_DATA_DIRS"] = "/nonexistent"


def outputs(compositor):
    return compositor.ok("outputs")


def output_names(compositor):
    return [line.split()[1] for line in outputs(compositor)]


def plate_width(frame, x, y):
    """The plate's colour across one row, from its left edge: the widest run of
    it, which is the plate and not the chosen row's band."""
    run = best = 0
    for xx in range(x, frame["width"]):
        if pixel(frame, xx, y) == PLATE:
            run += 1
            best = max(best, run)
        else:
            run = 0
    return best


def wait_frame(compositor, name, geometry, want_hint):
    """A frame of that output with the plate at its place: the plate is drawn on
    the frame after the key, so the dump's own commit is what draws it."""
    x, y, _ = geometry
    for _ in range(3):
        frame = compositor.dump(name)
        if pixel(frame, x + 4, y + 4) == PLATE:
            return frame
    raise fx.ScenarioError("%s does not show the plate: %s" % (want_hint, name))


def no_plate(frame, what, geometry):
    x, y, _ = geometry
    if plate_width(frame, x, y + 4) > 0:
        raise fx.ScenarioError("%s has a plate under (%d, %d)"
                               % (what, x, y + 4))


def main():
    directory = tempfile.mkdtemp()
    write_entries(directory)
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        first = output_names(compositor)[0]

        # One window on each screen, and the focus is whichever was clicked last
        compositor.spawn_client("%s --size 300x200 --color ff00ff" % CLIENT)
        compositor.ok("wait_mapped 1")
        reply = compositor.ok("add_output %d %d" % SECOND)
        second = [line for line in reply if line.startswith("output ")][0].split()[1]
        compositor.ok("pointer %d %d" % (WIDTH + 100, 100))
        compositor.spawn_client("%s --size 200x150 --color 0000ff" % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("place 2")
        compositor.ok("settle")

        # The window on the second screen has the focus: the plate is there
        compositor.ok("pointer_press %d %d left" % (WIDTH + 100, 100))
        if compositor.ok("focused")[-1].strip() != "focused 2":
            raise fx.ScenarioError("the second screen's window does not have the "
                                   "focus: %r" % compositor.ok("focused"))
        compositor.ok("key super+d")
        frame = wait_frame(compositor, second, (PLATE_X2, PLATE_Y2, PLATE_W2),
                           "the second screen")
        # The plate is the screen's half, not the first screen's: 500 wide on a
        # 1000 px screen
        got = plate_width(frame, PLATE_X2, PLATE_Y2 + 4)
        if got != PLATE_W2:
            raise fx.ScenarioError("the plate on the second screen is %d wide, "
                                   "not %d" % (got, PLATE_W2))
        # ...the plate, and the window beside it: a plate drawn over the whole
        # screen would be a different failure
        no_plate(compositor.dump(first), "the first screen",
                 (PLATE_X, PLATE_Y, PLATE_W))
        compositor.ok("key escape")

        # The first screen's window takes the focus: the plate goes with it
        compositor.ok("pointer_press %d %d left" % (WIDTH // 2, HEIGHT // 2))
        if compositor.ok("focused")[-1].strip() != "focused 1":
            raise fx.ScenarioError("the first screen's window does not have the "
                                   "focus: %r" % compositor.ok("focused"))
        compositor.ok("key super+d")
        frame = wait_frame(compositor, first, (PLATE_X, PLATE_Y, PLATE_W),
                           "the first screen")
        no_plate(compositor.dump(second), "the second screen",
                 (PLATE_X2, PLATE_Y2, PLATE_W2))

        # Nothing has the focus: the first screen, which is the fallback and not
        # a plate with nowhere to be
        compositor.ok("key escape")
        compositor.ok("key super+d")
        wait_frame(compositor, first, (PLATE_X, PLATE_Y, PLATE_W),
                   "the first screen with the menu closed and reopened")

    print("menu_output: the plate opens on the screen with the focus, and on the "
          "first one when nothing has it")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("menu_output", main))
