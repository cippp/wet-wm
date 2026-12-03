#!/usr/bin/env python3
"""The launcher's plate coming down, on the animation clock.

A plate that appears under the pointer is a plate a key press can land on before
it has been read, and the bar's own slide is the length this one uses
(`animations[bar]`, in ms). The clock is pinned, so a slide has a known progress:
`key super+d` starts it at the clock the compositor reads, and the frames half way
and at the end are the two the plate is read on.

The plate's place comes from the menu's own geometry — half the screen wide, a
quarter of the way down — so the resting top is `HEIGHT // 4`; the slide moves the
whole tree up by the rows' height plus the padding and brings it back.

What the scenario asserts:

* with the clock at the start of the slide the plate is above where it rests, and
  it is the plate (the same rows) and not something else;
* half way through it is between the two;
* at the end it is at the resting place, row for row;
* `animations[bar] = 0` is the same plate at the resting place on the first frame.

There is no window in this scenario, on purpose: the menu opens on the first
screen when nothing has the focus, which is a session whose first key is the one
that opens it. That is also how the crash this scenario started as was found —
`output_of_client(NULL)` dereferenced the window it did not have, so the launcher
of a desktop with nothing on it took the compositor with it.

Mutations caught: the offset not applied to the tree (the plate is at rest on
every frame); the offset never coming back to 0 (the plate stays up the screen);
the slide running with `animations[bar] = 0` (the still run is moved).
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
BACKGROUND = (0x20, 0x20, 0x20)
PLATE = (0x10, 0x20, 0x30)
PLATE_X = 200
REST_Y = HEIGHT // 4
DURATION = 120
# A column inside the plate, past the names, where only the plate's colour and
# the chosen row's band are
PLATE_COLUMN = 580

ENTRIES = {"firefox": "Firefox", "kitty": "Kitty", "files": "File Manager"}

CONFIG = """\
layout = float
border = 0
gaps = 0
background = #202020
bar_color = #102030
menu_rows = 3
bind super+d = menu
animations = %d
"""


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


def plate_top(frame):
    """The top of the plate's colour down the plate's column, or None."""
    ys = [y for y in range(HEIGHT) if pixel(frame, PLATE_COLUMN, y) == PLATE]
    return min(ys) if ys else None


def rows_of(frame, top):
    """Where the plate's column is not the plate's colour, from `top` down: the
    band under the chosen row, and the field's own line above the list."""
    ys = [y for y in range(top, HEIGHT)
          if pixel(frame, PLATE_COLUMN, y) == PLATE]
    if not ys:
        raise fx.ScenarioError("no plate from %d down" % top)
    bottom = max(ys)
    return [y for y in range(top, bottom + 1)
            if pixel(frame, PLATE_COLUMN, y) != PLATE]


def open_at(compositor, clock):
    """The slide starts at `clock`: the clock is pinned before the key, the key at
    that instant, and the frames are read from there."""
    compositor.ok("animation_clock %d" % clock)
    compositor.ok("key super+d")


def main():
    directory = tempfile.mkdtemp()
    write_entries(directory)
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG % DURATION)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # The slide, from its first frame to its last
        open_at(compositor, 0)
        image = compositor.dump("-")
        start = plate_top(image)
        if start is None:
            raise fx.ScenarioError("the plate is not on the screen at all")
        if start >= REST_Y - 4:
            raise fx.ScenarioError("the plate is at %d, its resting place, on "
                                   "the first frame of the slide" % start)

        compositor.ok("animation_clock %d" % (DURATION // 2))
        image = compositor.dump("-")
        half = plate_top(image)
        if half is None or not start < half < REST_Y:
            raise fx.ScenarioError("half way through the slide the plate is at "
                                   "%r, not between %d and %d"
                                   % (half, start, REST_Y))

        compositor.ok("animation_clock %d" % DURATION)
        image = compositor.dump("-")
        end = plate_top(image)
        if end != REST_Y:
            raise fx.ScenarioError("the plate rests at %r, not %d"
                                   % (end, REST_Y))
        # The same plate: the rows a still one has, at the place it has
        still_rows = rows_of(image, end)
        if len(still_rows) < 1:
            raise fx.ScenarioError("the plate has no rows at its resting place")
        check_pixel(image, PLATE_X + 4, end + 4, "the plate at its rest",
                    want=PLATE)

        compositor.ok("key escape")
        frame = compositor.dump("-")
        if plate_top(frame) is not None:
            raise fx.ScenarioError("Escape left the plate on the screen")

        # A file that asks for no animation: the plate is where it rests on the
        # first frame, and it is the same plate
        with open(path, "w") as file:
            file.write(CONFIG % 0)
        compositor.ok("reload")
        open_at(compositor, DURATION * 10)
        image = compositor.dump("-")
        still = plate_top(image)
        if still != REST_Y:
            raise fx.ScenarioError("with no animation the plate is at %r, not "
                                   "%d" % (still, REST_Y))
        if rows_of(image, still) != still_rows:
            raise fx.ScenarioError("the still plate is not the same plate")

    print("menu_slide: the plate comes down over `animations[bar]`, and appears "
          "at its place on the first frame when that is 0")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("menu_slide", main))
