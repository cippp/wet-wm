#!/usr/bin/env python3
"""The launcher's rows: a `GenericName` is a second line under the name.

`GenericName` is what a `.desktop` file calls a program's kind (`Web Browser`,
`Text Editor`) and what a launcher puts under the name to say what the entry is.
The rows take that line as a whole: an entry with a generic name is a two-line
row, and — because the scroll and the press read one height for every row — one
entry with a second line makes every row two lines, whether that entry is in the
list or not.

The fixture is two entries, one of them with a `GenericName`, and the plate's
height is the thing read: the field's line is measured on its own (a field with
nothing matching), the row's line from it, and the plate has two lines per row.
The second line's ink is the ink mixed with the plate, so a pixel of it is neither
the plate nor the name's colour.

What the scenario asserts:

* every row is two lines tall while one entry has a generic name, and the plate is
  exactly that tall;
* the second line is drawn in a dimmer ink than the name;
* the press picks the row under the pointer with the two-line height (a press on
  the second line's half picks the row above it, not the row after).

Mutations caught: the generic name read but not drawn (the second line is the
plate); the row height left at one line (the plate is short by a line per row);
the press still counting one line per row (the wrong entry starts).
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
BACKGROUND = (0x20, 0x20, 0x20)
PLATE = (0x10, 0x20, 0x30)
PLATE_X = 200
PLATE_COLUMN = 580
MENU_ROWS = 2

RED = (255, 0, 0)
BLUE = (0, 0, 255)

# The two entries are two programs a scenario can tell apart on the screen: the
# press in the middle of a row has to start the one at the top
ENTRIES = {
    "firefox": ("Firefox", "Web Browser", "60x60", "ff0000"),
    "kitty": ("Kitty", None, "200x200", "0000ff"),
}

CONFIG = """\
layout = float
border = 0
gaps = 0
background = #202020
bar_color = #102030
menu_rows = %d
icon_theme = hicolor
bind super+d = menu
""" % MENU_ROWS


def write_entries(directory):
    applications = os.path.join(directory, "applications")
    os.makedirs(applications, exist_ok=True)
    for key, (name, generic, size, color) in ENTRIES.items():
        with open(os.path.join(applications, "%s.desktop" % key), "w") as file:
            file.write("[Desktop Entry]\n"
                       "Type=Application\n"
                       "Name=%s\n" % name)
            if generic is not None:
                file.write("GenericName=%s\n" % generic)
            file.write("Exec=%s --size %s --color %s\n"
                       % (CLIENT, size, color))
    os.environ["XDG_DATA_HOME"] = directory
    os.environ["XDG_DATA_DIRS"] = "/nonexistent"


def plate_span(frame):
    ys = [y for y in range(HEIGHT) if pixel(frame, PLATE_COLUMN, y) == PLATE]
    if not ys:
        return None
    return min(ys), max(ys)


def main():
    directory = tempfile.mkdtemp()
    write_entries(directory)
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("key super+d")
        image = compositor.dump("-")
        span = plate_span(image)
        if span is None:
            raise fx.ScenarioError("the plate is not on the screen")
        full = span[1] - span[0] + 1

        # The field's line alone: `zzz` matches nothing, so the plate is the
        # field and its padding, and the rest of the height is the rows
        compositor.ok("type zzz")
        image = compositor.dump("-")
        span = plate_span(image)
        if span is None:
            raise fx.ScenarioError("the plate left with the field")
        empty = span[1] - span[0] + 1
        compositor.ok("key backspace")
        compositor.ok("key backspace")
        compositor.ok("key backspace")

        # The row's line, from the two heights: the field is `2 * PAD + line +
        # MENU_GAP` and a row is `lines * line + MENU_GAP`
        line = empty - 2 * 8 - 6
        if line <= 0:
            raise fx.ScenarioError("no line under the field: %d" % empty)
        want = empty + MENU_ROWS * (2 * line + 6)
        if full != want:
            raise fx.ScenarioError("the plate is %d tall, not the %d two lines "
                                   "per row take" % (full, want))

        # The generic line, in the chosen row's second half: drawn, and dimmer
        # than the name above it. Read by brightness, because an antialiased line
        # is every mix of its ink and what is behind it — and what is behind it
        # here is the chosen row's shade, so the channels are not a range
        image = compositor.dump("-")
        span = plate_span(image)
        name_y = span[0] + 8 + line + 6 + line // 2
        top = span[0] + 8 + line + 6 + line

        def brightness(value):
            return value[0] + value[1] + value[2]

        name_lum = max(brightness(pixel(image, x, name_y))
                       for x in range(PLATE_X + 8, PLATE_X + 300))
        if name_lum <= brightness(PLATE):
            raise fx.ScenarioError("the name is not drawn: no ink on its line")

        seen = dimmer = False
        for x in range(PLATE_X + 8, PLATE_X + 300):
            value = pixel(image, x, top + line // 2)
            if value == PLATE:
                continue
            seen = True
            if brightness(value) >= name_lum:
                raise fx.ScenarioError("the second line at (%d, %d) is %r, as "
                                       "bright as the name %d"
                                       % (x, top + line // 2, value, name_lum))
            if brightness(value) < name_lum - 30:
                dimmer = True
        if not seen:
            raise fx.ScenarioError("the second line is not drawn")
        if not dimmer:
            raise fx.ScenarioError("the second line is the name's ink, not a "
                                   "dimmer one")

        # A press on the second line's half of the first row picks the first
        # row: with one line per row it would be the second one, which starts
        # the other program
        compositor.ok("key escape")
        compositor.ok("key super+d")
        compositor.ok("pointer_press %d %d left" % (PLATE_X + 20,
                                                    top + line // 2))
        frame = compositor.dump("-")
        if plate_span(frame) is not None:
            raise fx.ScenarioError("the press did not run a row and put the "
                                   "plate away")
        # The press is on the second line of the first row, so it is that row:
        # `Firefox` is 60x60 red and `Kitty` 200x200 blue, and the corner of the
        # screen is only blue when the wrong one started
        timeout = time.monotonic() + 10
        while time.monotonic() < timeout:
            frame = compositor.dump("-")
            red = any(pixel(frame, x, y) == RED
                      for x in range(0, WIDTH, 5) for y in range(0, HEIGHT, 5))
            blue = any(pixel(frame, x, y) == BLUE
                       for x in range(0, WIDTH, 5) for y in range(0, HEIGHT, 5))
            if red or blue:
                break
            time.sleep(0.05)
        if not red:
            raise fx.ScenarioError("the press on the first row started the "
                                   "other entry: no red window")
        if blue:
            raise fx.ScenarioError("the press on the first row started the "
                                   "second entry")

    print("menu_subtext: a row with a `GenericName` is two lines, the second one "
          "dimmed, and the press counts both")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("menu_subtext", main))
