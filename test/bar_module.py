#!/usr/bin/env python3
"""`module = <name> <ms> <command>`: the last line a command prints, on the bar.

The bar runs the command every `ms` through a shell, keeps the last non-empty
line of its output and draws it in a slot after the icons. This scenario puts a
bar on the bottom edge with one `printf` on a 100 ms clock and reads the strip:
the slot is a line of near-white text on the dark plate, so the pixels are the
proof the command ran and that its output reached the bar.

Two more runs are the other half of the rule. A command that never prints and
never exits (`sleep`) leaves the slot empty and the compositor answering — the
dump itself is the answer, since a bar that waited for the child would not have
one — and a `module =` line with nothing after it draws no slot at all. A clock
that never ticks fails the first run; a slot drawn with no command behind it
fails the other two.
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
ICON = 24
PADDING = ICON // 8
THICKNESS = ICON + 2 * PADDING
NAME = "wetbar"

BASE = ("bar = %s\n"
        "bar_place = bottom 0 100\n"
        "module = tick 100 printf hello\n" % NAME)


def data_home():
    """A data directory with one entry in it: the bar needs a name to exist."""
    home = tempfile.mkdtemp(prefix="wet-module-")
    apps = os.path.join(home, "applications")
    os.makedirs(apps)
    with open(os.path.join(apps, NAME + ".desktop"), "w") as file:
                file.write("[Desktop Entry]\n"
                   "Type=Application\n"
                   "Name=Wet Bar\n"
                   "Exec=/bin/true\n")
    return home


def bright(frame):
    """How many pixels of the bar's strip are near-white: the text's own."""
    count = 0
    for y in range(HEIGHT - THICKNESS, HEIGHT):
        for x in range(WIDTH):
            r, g, b = pixel(frame, x, y)
            if r > 180 and g > 180 and b > 180:
                count += 1
    return count


def tick(compositor):
    """The command ran and its line is on the bar."""
    time.sleep(0.6)
    frame = compositor.dump("-")
    lit = bright(frame)
    if lit < 10:
        raise fx.ScenarioError("no module text on the bar after 600 ms: %d "
                               "bright pixels" % lit)


def stuck(compositor):
    """A command that never finishes leaves its slot empty, and the bar lives."""
    time.sleep(0.6)
    frame = compositor.dump("-")
    lit = bright(frame)
    if lit != 0:
        raise fx.ScenarioError("a module that printed nothing lit the bar: "
                               "%d bright pixels" % lit)
    r, g, b = pixel(frame, WIDTH // 2, HEIGHT - THICKNESS + 1)
    if (r, g, b) != (29, 32, 33):
        raise fx.ScenarioError("the plate is gone, the pixel is %s"
                               % ((r, g, b),))


def run(text, body):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(text)
    os.environ["WET_CONFIG"] = path
    os.environ["XDG_DATA_HOME"] = data_home()
    try:
        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
            body(compositor)
    finally:
        os.environ.pop("WET_CONFIG", None)
        os.environ.pop("XDG_DATA_HOME", None)


def main():
    print(" module = tick 100 printf hello")
    run(BASE, tick)
    print(" module = slow 100 sleep 10")
    run("bar = %s\n"
        "bar_place = bottom 0 100\n"
        "module = slow 100 sleep 10\n" % NAME, stuck)
    print(" module =")
    run("bar = %s\n"
        "bar_place = bottom 0 100\n"
        "module =\n" % NAME, stuck)
    print("bar_module: a command's last line is drawn, and one that never "
          "answers leaves an empty slot")


if __name__ == "__main__":
    sys.exit(fx.run("bar_module", main))
