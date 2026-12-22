#!/usr/bin/env python3
"""The launcher's rows: a `GenericName` is written after the name, on its line.

`GenericName` is what a `.desktop` file calls a program's kind (`Web Browser`,
`Text Editor`) and what a launcher says about an entry. It used to be a second
line under the name, and — because the scroll and the press read one height for
every row — one entry with a kind made *every* row two lines, with an empty line
under the entries that had none: a list that read as two lists.

It is now the rest of the name's line, in a dimmer ink, and a row is one line
whether its entry has a kind or not.

The fixture is two entries, one of them with a `GenericName`. The plate's height
is the thing read: the field's line is measured on its own (a field matching
nothing), the row's line from it, and the plate is one line per row.

The pointer is the other half of this: a row is the chosen one when the pointer is
over it, so the band that the arrow keys move is the band the pointer moves — which
is also what a plate opened by a click starts with.

What the scenario asserts:

* every row is one line tall, and the plate is exactly that tall;
* the kind is drawn on the name's line, to the right of the name, in a dimmer ink;
* moving the pointer takes the band to the row under it, and a press runs that row.

The kind is read inside the plate's own right edge, on the row the band is *not*
on: an earlier version of this scenario scanned past the edge, where the background
is darker than the kind, and passed on a kind that was not drawn at all — a test
that read the wallpaper as ink.

Mutations caught: the second line put back under the name (the plate is a line per
row too tall, and the kind is not on the name's line); the kind drawn in the name's
ink (no dim run); the kind not drawn at all (no ink to the right of the name inside
the plate); the kind's alpha byte left at 0 (Vulkan draws nothing; GLES2 draws the
plate plus the raw ink, failing the ink's colour check); the pointer not read at
all (the band stays on the first row).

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

# The two entries are two programs a scenario can tell apart on the screen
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


def brightness(value):
    return value[0] + value[1] + value[2]


def plate_columns(frame, y):
    """The plate's own left and right edge on the line `y`."""
    xs = [x for x in range(WIDTH) if pixel(frame, x, y) == PLATE]
    if not xs:
        return None
    return min(xs), max(xs)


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
        # MENU_GAP` and a row is `line + MENU_GAP`
        line = empty - 2 * 8 - 6
        if line <= 0:
            raise fx.ScenarioError("no line under the field: %d" % empty)
        want = empty + MENU_ROWS * (line + 6)
        if full != want:
            raise fx.ScenarioError("the plate is %d tall, not the %d one line "
                                   "per row takes" % (full, want))

        image = compositor.dump("-")
        span = plate_span(image)
        top = span[0]

        def row_line(index):
            """The middle of a row's line, in the plate's own coordinates."""
            first = top + 8 + line + 6
            return first + index * (line + 6) + 3 + line // 2

        # The pointer takes the band: it is on the first row at open, and over
        # the second row after a motion — read at a column past the names, in
        # the shade the band lays over the plate
        outside = pixel(image, PLATE_COLUMN - 4, row_line(0))
        if outside == PLATE:
            raise fx.ScenarioError("the first row has no band")
        compositor.ok("pointer_motion %d %d" % (PLATE_X + 100, row_line(1)))
        image = compositor.dump("-")
        span = plate_span(image)
        top = span[0]
        if pixel(image, PLATE_COLUMN - 4, row_line(0)) != PLATE:
            raise fx.ScenarioError("the band stayed on the first row")
        if pixel(image, PLATE_COLUMN - 4, row_line(1)) == PLATE:
            raise fx.ScenarioError("the second row has no band under the "
                                   "pointer")

        # The kind, on the name's line and after it: an antialiased line is every
        # mix of its ink and the plate, so the two runs are read by brightness —
        # the name's ink first, and a dimmer one to its right. The band is on the
        # second row now, so the first row is the plain plate and the run read here
        # is the kind's own (a read that took the background outside the plate for
        # ink would pass with no kind drawn at all, which is what the kind did)
        name_y = row_line(0)
        columns = plate_columns(image, name_y)
        if columns is None:
            raise fx.ScenarioError("the first row is not the plate")
        left, right = columns
        name_lum = 0
        for x in range(left + 8, right + 1):
            value = pixel(image, x, name_y)
            if value != PLATE:
                name_lum = max(name_lum, brightness(value))
        if name_lum == 0:
            raise fx.ScenarioError("the name is not drawn: no ink on its line")
        # The name's own ink, and the kind's: the name is the brightest thing on
        # the line, and the kind is the ink mixed with the plate — well below the
        # name and well above the plate it is drawn on. Counting the pixels and
        # reading where they are is what tells the two runs apart: a kind drawn
        # in the name's own ink would be name ink here, and a kind drawn with no
        # alpha at all would be no ink (which is what it was)
        last_name = -1
        dim = []
        for x in range(left + 8, right + 1):
            value = pixel(image, x, name_y)
            if value == PLATE:
                continue
            lum = brightness(value)
            if lum >= name_lum - 100:
                last_name = x
            elif lum > brightness(PLATE) + 10:
                dim.append(x)
        # The name's own last columns are its antialiasing, which is every mix
        # of its ink and the plate: the kind is read past them, as a run of its
        # own to the right
        after = [x for x in dim if x > last_name + 3]
        if len(after) < 20:
            raise fx.ScenarioError("the kind is not drawn after the name: %d "
                                   "pixels of dim ink to the right of the "
                                   "name's line (name ends at %d)"
                                   % (len(after), last_name))
        if after[-1] - after[0] < 30:
            raise fx.ScenarioError("the dim ink after the name is %d px wide: "
                                   "a fringe, not a kind"
                                   % (after[-1] - after[0]))
        # The kind's ink is the mixed one: its full-coverage pixels have
        # red > green > blue. An ink whose alpha byte was left at 0 is not a
        # dimmer colour — on GLES2 it came out as the plate plus the raw ink
        # (blue > green > red), and on Vulkan it was not drawn at all
        best = max((pixel(image, x, name_y) for x in after), key=brightness)
        if not (best[0] > best[1] > best[2]):
            raise fx.ScenarioError(
                "the kind's ink is %r, not the dim mixed ink (the plate plus "
                "the raw ink)" % (best,))

        # A press runs the row the pointer is on, which is the second one now
        compositor.ok("pointer_press %d %d left" % (PLATE_X + 100, row_line(1)))
        frame = compositor.dump("-")
        if plate_span(frame) is not None:
            raise fx.ScenarioError("the press did not run a row and put the "
                                   "plate away")
        timeout = time.monotonic() + 10
        blue = red = False
        while time.monotonic() < timeout:
            frame = compositor.dump("-")
            blue = any(pixel(frame, x, y) == BLUE
                       for x in range(0, WIDTH, 5) for y in range(0, HEIGHT, 5))
            red = any(pixel(frame, x, y) == RED
                      for x in range(0, WIDTH, 5) for y in range(0, HEIGHT, 5))
            if blue or red:
                break
            time.sleep(0.05)
        if not blue:
            raise fx.ScenarioError("the press under the pointer did not start "
                                   "the row it was on: no blue window")
        if red:
            raise fx.ScenarioError("the press started the first row, not the "
                                   "one under the pointer")

    print("menu_subtext: a row is one line, the `GenericName` follows the name on "
          "it in a dimmer ink, and the pointer takes the band with it")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("menu_subtext", main))
