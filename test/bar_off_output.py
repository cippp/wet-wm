#!/usr/bin/env python3
"""A bar belongs to the screens that draw: a reload leaves the dark one alone.

`monitor <name> off` takes an output out of the layout and out of the scene, but
not out of `wm->outputs` — it is still the same cable and the same mode, and
`monitor on` has to find it there. Everything that walks the outputs therefore
has to ask whether the screen is drawing, and the bar is one of those walkers.

The case is a bar that a reload builds for a screen that is off: the tree is
created in the scene, nothing places it (there is no frame for that output to
draw in, and `output_place()` is what places a bar), and its box stays what a
screen that never joined the layout has — 0x0. The plate is then 0x0 too, but the
icons and the hit zone are not: they sit at the origin of the layout, the corner
of the screen that *is* on. The zone answers the pointer from there, so the
corner of the screen summons the real bar, and the compositor behaves as if there
were two bars — one of them with no plate and no screen.

This run: a full-screen window over a bar at the bottom (so the bar is away), a
second output switched off by the config, and a reload. The pointer then walks to
the corner of the screen and the bottom edge stays the window's colour; it walks
onto the bar's own strip and the plate is there.

What it catches: a bar on a switched-off output, and with it a corner of the
screen that summons the bar while a window covers it.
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
SECOND = (640, 480)
ICON = 24
HOVER = 5
NAME = "wetbar"

WINDOW = (255, 0, 255)
PLATE = (29, 32, 33)


def data_home():
    """A data directory with the bar's one entry: no `Icon`, so the slot is a
    rectangle of a colour this file knows."""
    home = tempfile.mkdtemp(prefix="wet-bar-off-")
    apps = os.path.join(home, "applications")
    os.makedirs(apps)
    with open(os.path.join(apps, NAME + ".desktop"), "w") as file:
        file.write("[Desktop Entry]\n"
                   "Type=Application\n"
                   "Name=Wet Bar\n"
                   "Exec=%s --size 100x100 --color ff0000\n" % CLIENT)
    return home


def write_config(directory):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("animations = 0\n"
                   "background = #000000\n"
                   "gaps = 0\n"
                   "border = 0\n"
                   "titlebar = none\n"
                   "icon_theme = hicolor\n"
                   "icon_size = %d\n"
                   "bar = %s\n"
                   "bar_position = bottom\n"
                   "bar_hover = %d\n"
                   # The screen that is not there: it is in the list, out of the
                   # layout, and a reload must not hang a bar on it
                   "monitor = HEADLESS-2 off\n" % (ICON, NAME, HOVER))
    return path


def bottom(compositor):
    """The pixel in the middle of the bar's strip, in a fresh frame."""
    return pixel(compositor.dump("-"), WIDTH // 2, HEIGHT - 3)


def at(compositor, x, y, want, what):
    compositor.ok("pointer_motion %d %d" % (x, y))
    compositor.ok("settle")
    got = bottom(compositor)
    if got != want:
        raise fx.ScenarioError("%s: the bar's strip is %r, not %r"
                               % (what, got, want))


def main():
    os.environ["XDG_DATA_HOME"] = data_home()
    directory = tempfile.mkdtemp()
    os.environ["WET_CONFIG"] = write_config(directory)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # A window over the whole screen: the bar is away unless the pointer is
        # on it, which is what makes "the corner summoned it" visible at all
        compositor.spawn_client("%s --size %dx%d --color ff00ff"
                                % (CLIENT, WIDTH, HEIGHT))
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")

        reply = compositor.ok("add_output %d %d" % SECOND)
        second = [line for line in reply if line.startswith("output ")][0].split()[1]
        line = [line for line in compositor.ok("outputs")
                if line.startswith("output %s " % second)][0]
        if "disabled" not in line:
            raise fx.ScenarioError("the config keeps %s off and it is %r"
                                   % (second, line))

        at(compositor, WIDTH // 2, HEIGHT // 2, WINDOW,
           "with the pointer in the middle and a window over the bar")

        # The reload: the bar is built again, and the screen that is off has no
        # bar to build — its hit zone would be the corner of the layout
        compositor.ok("reload")
        compositor.ok("settle")
        at(compositor, WIDTH // 2, HEIGHT // 2, WINDOW,
           "after the reload, with the pointer in the middle")

        at(compositor, 1, 1, WINDOW,
           "with the pointer in the corner of the screen: an output that is "
           "switched off is not a bar")

        # The bar is still the bar: its own strip is what summons it
        at(compositor, WIDTH // 2, HEIGHT - 2, PLATE,
           "with the pointer on the bar's strip")

        at(compositor, 1, 1, WINDOW,
           "and back in the corner, the bar is away again")

    print("bar_off_output: a reload draws no bar on a screen that is switched "
          "off, and the corner of the screen is not its strip")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("bar_off_output", main))
