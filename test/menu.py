#!/usr/bin/env python3
"""The launcher's menu: a field, the desktop's entries, and the keyboard.

The plate is the launcher bar's idea with a field in front of it: what is typed
filters the list, the arrow keys move the choice, Return runs the row, and Escape
puts it away. It is a plate of the WM's own and not a client, so the two things a
scenario can read about it are the picture and the state file: the number of rows
drawn is the number of matches (`menu_rows` caps it), the chosen row is the band
of ink over it, and the window that keys reach is the state's `focused` record.

The entries are a fixture tree: four `.desktop` files in a temporary
`XDG_DATA_HOME`, with `XDG_DATA_DIRS` on a path that does not exist, so the
machine's own programs are not in the list and the numbers are the fixture's.
Two of them are in `menu_prefer`, which is the order of the list while the field
is empty — the bar's kind of name in the menu's own place. An icon theme beside
them answers for one entry, so a row with a picture and a row without are read on
the same plate.

What the scenario asserts, one property each:

* the plate opens on the screen the focused window is on, with `menu_rows` rows;
* an empty field shows the preferred names first, in the order the line writes
  them, and `Up` from the first row wraps to the last one and scrolls the plate;
* typing narrows the list: `fi` leaves two rows and `fir` one, the plate's height
  following the count;
* the plate holds the keyboard: a key that is not the menu's is refused with a
  line rather than run as a binding, and the window it would have acted on is
  where it was;
* Return runs the chosen row's `Exec` — the row the list has first while the
  field is empty;
* Escape takes the plate down and the window under it still has the focus.

* a row whose entry has a picture in the theme starts with it, at the row's left
  edge and as tall as the line, and a row with none is its name.

Mutations caught: the list drawn with every entry regardless of the field (the
count does not move); the rows drawn under the plate instead of in it (the plate's
height does not follow the count); the preferred names ignored (the first row is
`File Manager`, not `Kitty`); keys passed to the client (it paints); Escape
leaving the plate up, or leaving the focus nowhere; the pictures not asked for (the
first pixel of `File Manager`'s row is the plate's colour).
"""

import os
import struct
import sys
import tempfile
import time
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

BACKGROUND = (0x20, 0x20, 0x20)
# `bar_color`, opaque, and nothing else on the screen is this colour
PLATE = (0x10, 0x20, 0x30)
RED = (255, 0, 0)
GREEN = (0, 255, 0)
BLUE = (0, 0, 255)
# The one entry with a picture, and the picture the theme has for it: a colour
# nothing else in the plate is, so a row with an icon is a pixel of it
MAGENTA = (255, 0, 255)
ICON_NAME = "wet-menu-icon"

# Where the plate is, from the menu's own geometry: half the screen wide, a
# quarter of the way down
PLATE_X = 200
PLATE_Y = HEIGHT // 4
# A column inside the plate, past the names themselves: what is scanned down it
# is the plate's colour, the band under the chosen row, and nothing else
PLATE_COLUMN = 580

ENTRIES = {
    "firefox": "Firefox",
    "kitty": "Kitty",
    "files": "File Manager",
    "gimp": "Gimp",
}

CONFIG = """\
layout = float
border = 0
gaps = 0
background = #202020
bar_color = #102030
icon_theme = hicolor
menu_rows = 3
menu_prefer = kitty firefox
bind super+d = menu
"""


def desktop_client(color):
    return "%s --size 60x60 --color %s" % (CLIENT, color)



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


def write_entries(directory):
    """The fixture tree: four entries, and the preferred two are the ones a
    Return in an empty field runs. One entry names a picture and the theme has
    it; the others are names, which is what a theme that answers half the
    desktop looks like."""
    applications = os.path.join(directory, "applications")
    os.makedirs(applications, exist_ok=True)
    colors = {"firefox": "ff0000", "kitty": "00ff00", "files": "0000ff",
              "gimp": "ffffff"}
    for key, name in ENTRIES.items():
        path = os.path.join(applications, "%s.desktop" % key)
        with open(path, "w") as file:
            file.write("[Desktop Entry]\n"
                       "Type=Application\n"
                       "Name=%s\n"
                       "Exec=%s\n" % (name, desktop_client(colors[key])))
            if key == "files":
                file.write("Icon=%s\n" % ICON_NAME)
    # The theme: a fixed 24 px directory, which is the nearest one above the
    # row's line and what a real theme answers a launcher with
    theme = os.path.join(directory, "icons", "hicolor")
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
    write_png(os.path.join(theme, "24x24", "apps", ICON_NAME + ".png"),
              MAGENTA, 24)
    os.environ["XDG_DATA_HOME"] = directory
    os.environ["XDG_DATA_DIRS"] = "/nonexistent"


def plate_span(frame):
    """The plate's column: the top and bottom of its colour down
    PLATE_COLUMN, or None when there is no plate."""
    ys = [y for y in range(HEIGHT)
          if pixel(frame, PLATE_COLUMN, y) == PLATE]
    if not ys:
        return None
    return min(ys), max(ys)


def plate_height(frame):
    span = plate_span(frame)
    if span is None:
        raise fx.ScenarioError("the menu's plate is not on the screen")
    return span[1] - span[0] + 1


def band_rows(frame):
    """The rows where the column is not the plate's colour: the band under the
    chosen row. The field's own line is above the list and short."""
    span = plate_span(frame)
    if span is None:
        return []
    return [y for y in range(span[0], span[1] + 1)
            if pixel(frame, PLATE_COLUMN, y) != PLATE]


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def type_letters(compositor, letters):
    """The field's typing: the keyboard's path, without a keyboard"""
    compositor.ok("type %s" % letters)


def backspace(compositor, count):
    for _ in range(count):
        compositor.ok("key backspace")


def focused_client(compositor):
    """The id of the window with the focus, from the state file: the one thing
    about the focus a scenario can read without asking the compositor"""
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path, "r") as file:
        for line in file:
            words = line.split()
            if len(words) > 2 and words[0] == "client" \
                    and "focused" in words:
                return words[1]
    return None


def main():
    directory = tempfile.mkdtemp()
    write_entries(directory)
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # A window to have the focus: the plate is for the screen it is on, and
        # what the keys would do to it is what the refusal is read against
        compositor.spawn_client("%s --size 200x150 --color %02x%02x%02x"
                                % (CLIENT, RED[0], RED[1], RED[2]),
                                control=True)
        compositor.ok("wait_mapped 1")
        image = frame(compositor)
        check_pixel(image, 100, 100, "the window before the menu", want=RED)

        # The plate, with the field empty: the preferred names first, three rows
        compositor.ok("key super+d")
        image = frame(compositor)
        check_pixel(image, PLATE_X + 4, PLATE_Y + 4, "the menu's plate",
                    want=PLATE)
        rows = plate_height(image)
        band = band_rows(image)
        if not band:
            raise fx.ScenarioError("the chosen row is not marked")
        first_band = min(band)
        # ...and the band is a shade of the ink, not the ink: an opaque band is a
        # row whose name is drawn in the band's own colour
        shaded = pixel(image, PLATE_COLUMN, first_band + 2)
        for got, plate, ink in zip(shaded, PLATE, (248, 246, 218)):
            if got > plate + (ink - plate) * 0.45:
                raise fx.ScenarioError("the chosen row's band is %r, not a shade "
                                       "between the plate %r and the ink"
                                       % (shaded, PLATE))

        # Typing filters: `zzz` leaves nothing, so the plate is the field's line
        # alone, and the row height is what the three-row plate adds
        type_letters(compositor, "zzz")
        image = frame(compositor)
        empty_rows = plate_height(image)
        row_height = (rows - empty_rows) // 3
        if row_height <= 0:
            raise fx.ScenarioError("the plate did not grow with its rows: "
                                   "%d then %d" % (rows, empty_rows))
        if band_rows(image):
            raise fx.ScenarioError("a row is drawn with nothing matching")

        backspace(compositor, 3)
        image = frame(compositor)
        if plate_height(image) != rows:
            raise fx.ScenarioError("the plate did not come back after "
                                   "BackSpace")

        # `Up` from the first row wraps to the last entry, and the plate
        # scrolls so the chosen one is on it
        compositor.ok("key up")
        image = frame(compositor)
        scrolled = band_rows(image)
        if not scrolled:
            raise fx.ScenarioError("the band went with the wrap")
        if min(scrolled) < first_band + 2 * row_height:
            raise fx.ScenarioError("the wrap did not reach the last row")

        # Two matches, then one
        type_letters(compositor, "fi")
        image = frame(compositor)
        two = plate_height(image)
        if two != empty_rows + 2 * row_height:
            raise fx.ScenarioError("`fi` left %d rows of plate, not 2"
                                   % ((two - empty_rows) // row_height))
        type_letters(compositor, "r")
        image = frame(compositor)
        one = plate_height(image)
        if one != empty_rows + row_height:
            raise fx.ScenarioError("`fir` left %d rows of plate, not 1"
                                   % ((one - empty_rows) // row_height))

        # The row's picture: `File Manager` is the entry the theme has an icon
        # for, so its row starts with it — at the row's left edge and as tall
        # as the line, which is where the name starts for a row with none
        backspace(compositor, 3)
        type_letters(compositor, "file")
        image = frame(compositor)
        span = plate_span(image)
        if span is None:
            raise fx.ScenarioError("`files` left no plate")
        line = empty_rows - 2 * 8 - 6
        icon_x = PLATE_X + 8 + line // 2
        icon_y = span[0] + 8 + line + 6 + line // 2
        check_pixel(image, icon_x, icon_y,
                    "the icon of the row the theme has one for", want=MAGENTA)
        backspace(compositor, 4)

        # The plate holds the keyboard: `n` is Super+n, the minimize, and with
        # the menu up it is refused instead of run — the window is where it was
        try:
            compositor.ok("key n")
        except fx.ScenarioError as error:
            if "the menu is open" not in str(error):
                raise
        else:
            raise fx.ScenarioError("a binding ran behind the menu")
        image = frame(compositor)
        check_pixel(image, 100, 100, "the window while the menu is open",
                    want=RED)

        # Escape takes the plate down
        compositor.ok("key escape")
        image = frame(compositor)
        if plate_span(image) is not None:
            raise fx.ScenarioError("Escape left the menu on the screen")
        check_pixel(image, PLATE_X + 4, PLATE_Y + 4, "the screen after Escape",
                    want=BACKGROUND)
        if focused_client(compositor) != "1":
            raise fx.ScenarioError("the window lost the focus")

        # Return runs the row the empty list has first, which is `menu_prefer`'s
        # first name — the fixture's green window
        compositor.ok("key super+d")
        frame(compositor)
        compositor.ok("key return")
        image = frame(compositor)
        if plate_span(image) is not None:
            raise fx.ScenarioError("Return left the plate up")
        green = any(pixel(image, x, y) == GREEN
                    for x in range(0, WIDTH, 7) for y in range(0, HEIGHT, 7))
        if not green:
            raise fx.ScenarioError("Return ran nothing green")

        # The new window was asked for, and it says so: the token from
        # `XDG_ACTIVATION_TOKEN` was in its environment, and the compositor
        # accepted it — wlroots refuses a token it never handed out, and the
        # line is missing from the log only when the token is in the pool
        compositor.ok("wait_mapped 2")
        deadline = time.monotonic() + 10
        log = ""
        while time.monotonic() < deadline:
            with open(compositor.log_path, "r", errors="replace") as file:
                log = file.read()
            if "test-toplevel: activation with" in log:
                break
            time.sleep(0.05)
        if "activation with XDG_ACTIVATION_TOKEN" not in log:
            raise fx.ScenarioError("the launched window had no token in its "
                                   "environment")
        # The compositor's line is the one that says the token was accepted:
        # wlroots refuses a token it never handed out before the handler runs,
        # so a launch that got the focus through its token left this line, and
        # one that got there some other way did not
        if "the launch's token activated client 2" not in log:
            raise fx.ScenarioError("the launch's token did not activate the "
                                   "window")
        if focused_client(compositor) != "2":
            raise fx.ScenarioError("the launched window did not take the "
                                   "focus")

    print("menu: the plate filters as it is typed, keeps the keys, runs the row "
          "chosen, and its window comes up focused")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("menu", main))
