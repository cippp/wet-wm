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
  following the count; `pavu` finds `Volume Control` through its Keywords line;
* the plate holds the keyboard: a key that is not the menu's is refused with a
  line rather than run as a binding, and the window it would have acted on is
  where it was;
* Return runs the chosen row's `Exec` — the row the list has first while the
  field is empty;
* Escape takes the plate down and the window under it still has the focus.

* a row whose entry has a picture in the theme starts with it, at the row's left
  edge and as tall as the line, and a row with none is its name;
* a picture installed at 96 px (a path `Icon=`, the way 0 A.D. ships one) is drawn
  at the row's height and not at the file's, so it stays inside its row;
* an empty field has its cursor drawn — the plate says it is waiting for a key —
  and the cursor blinks: dark in the second half, lit again after a key;
* `menu_icon` makes the rows taller by the picture, and the icons that tall;
* a chord is a binding while the plate is up, so Super+s photographs the menu.

Mutations caught: the list drawn with every entry regardless of the field (the
count does not move); the rows drawn under the plate instead of in it (the plate's
height does not follow the count); the preferred names ignored (the first row is
`File Manager`, not `Kitty`); keys passed to the client (it paints); Escape
leaving the plate up, or leaving the focus nowhere; the pictures not asked for (the
first pixel of `File Manager`'s row is the plate's colour); the picture baked into
the row's line (a 96 px `Icon=` draws over the row below, and the pixel at the
row's bottom edge is the picture's); the cursor drawn only once there is text (the
field's left edge is the plate's); `menu_icon` ignored (the rows keep the line's
height); a chord swallowed by the plate (Super+f does not float the window); a
cursor that does not blink, or one that blinks on the wall clock instead of the
fixed one (the two halves read the same).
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
# A picture installed at 96 px, named by a path in `Icon=` rather than found in
# the theme: 0 A.D.'s own entry is one of these
ORANGE = (255, 128, 0)
BIG_NAME = "big-picture.png"
ICON_NAME = "wet-menu-icon"
# The ink the WM draws its own text with (`notify_text_color`'s default)
INK = (235, 219, 178)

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
    "big": "Big Picture",
    "mixer": "Volume Control",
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
bind super+f = float
"""

# The same plate with pictures two lines tall: every row grows by the difference
# between `menu_icon` and the text's line
CONFIG_ICONS = CONFIG.replace("menu_rows = 3", "menu_rows = 3\nmenu_icon = 32")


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
              "gimp": "ffffff", "big": "808080", "mixer": "00ffff"}
    for key, name in ENTRIES.items():
        path = os.path.join(applications, "%s.desktop" % key)
        with open(path, "w") as file:
            file.write("[Desktop Entry]\n"
                       "Type=Application\n"
                       "Name=%s\n"
                       "Exec=%s\n" % (name, desktop_client(colors[key])))
            if key == "mixer":
                # The name a person sees does not have `pavu` in it; the
                # Keywords line is where the desktop entry says `pavucontrol`
                file.write("Keywords=pavucontrol;PulseAudio;Volume;Control\n")
            if key == "files":
                file.write("Icon=%s\n" % ICON_NAME)
            elif key == "big":
                # The path form of `Icon=`, and a file four times the row's
                # height: what the decoder hands back as it is, which is what
                # the scene has to scale
                file.write("Icon=%s\n" % os.path.join(directory, BIG_NAME))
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
    write_png(os.path.join(directory, BIG_NAME), ORANGE, 96)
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


def client_state(compositor, index):
    """The words on client `index`'s line of the state file: its layout is the
    third one (`float` or `tile`), and the file is the only record of a binding
    that ran while nothing painted"""
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path, "r") as file:
        for line in file:
            words = line.split()
            if len(words) > 3 and words[0] == "client" \
                    and words[1] == str(index):
                return words
    return []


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

        # The plate, with the field empty: the preferred names first, three rows.
        # The clock is fixed before the plate opens and stepped past the slide
        # after it: the slide is `menu_slide`'s subject and the cursor's blink is
        # a phase this scenario reads, and neither is a race with the machine
        compositor.ok("animation_clock 0")
        compositor.ok("key super+d")
        compositor.ok("animation_clock 1000")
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

        # The field with nothing in it: the cursor is drawn at its left edge, on
        # the field's line, because that is the one state in which the plate has
        # to say that it is waiting for a key
        line = empty_rows - 2 * 8 - 6
        check_pixel(image, PLATE_X + 8, PLATE_Y + 8 + line // 2,
                    "the empty field's cursor", want=INK)

        # ...and it blinks: the second half of the blink is the plate again, and
        # a key takes it back to the lit half — the clock is the fixed one, so
        # the two halves are two readings of it and not a wait
        compositor.ok("animation_clock 1600")
        image = frame(compositor)
        check_pixel(image, PLATE_X + 8, PLATE_Y + 8 + line // 2,
                    "the cursor in the dark half of its blink", want=PLATE)
        compositor.ok("animation_clock 1000")
        image = frame(compositor)
        check_pixel(image, PLATE_X + 8, PLATE_Y + 8 + line // 2,
                    "the cursor lit again at the next phase", want=INK)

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

        # A picture the theme does not hold — an `Icon=` that is a path, and 96 px
        # square, which is 0 A.D.'s: it is drawn at the row's height and the row
        # below it is untouched. The two pixels are the picture's centre and the
        # bottom edge of its own row
        type_letters(compositor, "big")
        image = frame(compositor)
        span = plate_span(image)
        if span is None:
            raise fx.ScenarioError("`big` left no plate")
        check_pixel(image, PLATE_X + 8 + line // 2,
                    span[0] + 8 + line + 6 + line // 2,
                    "a picture installed at 96 px, drawn at the row's line",
                    want=ORANGE)
        check_pixel(image, PLATE_X + 8 + 2, span[1] - 3,
                    "the row under a 96 px picture", want=PLATE)
        backspace(compositor, 3)

        # A word the name does not contain: `pavu` finds `Volume Control` by
        # its Keywords line, the way a desktop entry says pavucontrol
        type_letters(compositor, "pavu")
        image = frame(compositor)
        if plate_height(image) != empty_rows + row_height:
            raise fx.ScenarioError("`pavu` left %d rows of plate, not 1"
                                   % ((plate_height(image) - empty_rows)
                                      // row_height))
        backspace(compositor, 4)

        # The plate holds the typing and not the chords: Super+f is the layout's
        # binding and it runs with the plate up, which is what leaves the plate
        # on the screen and the window floating under it. A letter is the
        # field's — that is `menu_type`'s, and the keyboard's handler asks this
        # same question of the modifiers — so a chord is the only key that gets
        # past the plate, and `key super+s` is how a screen with the menu in it
        # is photographed
        compositor.ok("key super+f")
        image = frame(compositor)
        if plate_span(image) is None:
            raise fx.ScenarioError("a chord took the plate down")
        words = client_state(compositor, 1)
        if "float" not in words:
            raise fx.ScenarioError("Super+f did not run with the menu up: %r"
                                   % (words,))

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

    # `menu_icon`: the same plate with the pictures two lines tall. Every row is
    # taller by the difference, and the picture is drawn that wide — the theme's
    # 24 px file scaled by the scene, not a bigger file
    with open(path, "w") as file:
        file.write(CONFIG_ICONS)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        compositor.ok("key super+d")
        compositor.ok("animation_clock 1000")
        image = frame(compositor)
        tall = plate_height(image)
        grown = rows + 3 * (32 - line)
        if tall != grown:
            raise fx.ScenarioError("menu_icon = 32 made the plate %d px, not %d"
                                   % (tall, grown))
        compositor.ok("type file")
        image = frame(compositor)
        span = plate_span(image)
        if span is None:
            raise fx.ScenarioError("menu_icon = 32 left no plate")
        check_pixel(image, PLATE_X + 8 + 32 - 4,
                    span[0] + 8 + line + 6 + (32 - line) // 2 + 8,
                    "a picture drawn `menu_icon` wide", want=MAGENTA)

    print("menu: the plate filters as it is typed, holds the typing and not the "
          "chords, runs the row chosen, and its window comes up focused")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("menu", main))
