#!/usr/bin/env python3
"""The menu's plate over a blurred backdrop, and over a sharp one.

The plate is the bar's colour, and a table with an alpha is a plate a picture
shows through: what is behind it is the backdrop, so a session that blurs has a
plate that sits on a blurred backdrop and one that does not has the picture's
own edges running under the plate. Both are read the same way — a run of pixels
across the plate, and the range of one channel along it: the checker's two
colours are far apart when the plate is a sheet of glass and close together when
what it shows is a blur.

The two sessions differ in one line (`blur = 3 5`), so a difference in the range
is the blur and nothing else, and `blur = 0` is the plate this launcher had
before the blur node existed.

Mutations caught: the blur node not created (the range is the sharp plate's); the
node created at the wrong size or place (the run is the wallpaper again outside
the plate's corners); the blur left on when the passes are 0 (the two sessions
read the same).
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

# The plate's colour with an alpha, so it is a sheet the checker shows through
PLATE_RGB = (0x10, 0x20, 0x30)
PLATE_ALPHA = 0x55
# The checker's two colours, far apart on purpose
LIGHT = (0x80, 0x80, 0x80)
DARK = (0x20, 0x20, 0x20)
CELL = 16

# Where the plate is: half the screen wide, a quarter of the way down, three rows
PLATE_X = 200
PLATE_Y = HEIGHT // 4
PLATE_WIDTH = 400
ROWS = 3

CONFIG = """\
layout = float
border = 0
gaps = 0
background = #202020
bar_color = #102030%02x
animations = 0
menu_rows = %d
bind super+d = menu
%s
""" % (PLATE_ALPHA, ROWS, "%s")


def write_config(directory, blur):
    path = os.path.join(directory, "config-%d" % len(blur))
    with open(path, "w") as file:
        file.write(CONFIG % blur)
    return path


def write_entries(directory):
    """Two entries and no theme: the rows are names, which is all this needs —
    the plate's colour and its backdrop are the subject"""
    applications = os.path.join(directory, "applications")
    os.makedirs(applications, exist_ok=True)
    for key, name in {"one": "One", "two": "Two"}.items():
        with open(os.path.join(applications, "%s.desktop" % key), "w") as file:
            file.write("[Desktop Entry]\n"
                       "Type=Application\n"
                       "Name=%s\n"
                       "Exec=%s --size 60x60 --color 00ff00\n" % (name, CLIENT))
    os.environ["XDG_DATA_HOME"] = directory
    os.environ["XDG_DATA_DIRS"] = "/nonexistent"


def run_range(blur):
    """The range of the red channel along a run inside the plate, with and
    without a blur: the plate's own row of pixels, above the list and below the
    field, so no text or band is on it"""
    directory = tempfile.mkdtemp()
    write_entries(directory)
    os.environ["WET_CONFIG"] = write_config(directory, blur)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("set_wallpaper checker %d 808080 202020" % CELL)
        compositor.ok("key super+d")
        compositor.ok("settle")
        image = compositor.dump("-")
        # Past the field's cursor, which is the one thing drawn on this line
        y = PLATE_Y + 12
        values = [pixel(image, x, y)[0]
                  for x in range(PLATE_X + 20, PLATE_X + PLATE_WIDTH - 8)]
        # The plate is there: the run is neither the wallpaper nor the plate's
        # own colour, but the two mixed by its alpha
        outside = pixel(image, PLATE_X - 20, y)
        if not values or outside == pixel(image, PLATE_X + 20, y):
            raise fx.ScenarioError("the menu's plate is not on the screen")
        return max(values) - min(values)


def main():
    sharp = run_range("blur = 0 0")
    blurred = run_range("blur = 3 5")
    # A checker of 16 px cells through a 33% plate is a run that swings by most
    # of the difference between the two colours; a blur of it is a run that does
    # not swing at all
    if sharp < 40:
        raise fx.ScenarioError("the plate without a blur does not show the "
                               "checker: the run swings by %d" % sharp)
    if blurred > 15:
        raise fx.ScenarioError("the plate with `blur = 3 5` still shows the "
                               "checker's edges: the run swings by %d" % blurred)

    print("menu_blur: the plate sits on a blurred backdrop when the session "
          "blurs, and on the picture itself when it does not "
          "(%d then %d)" % (sharp, blurred))
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("menu_blur", main))
