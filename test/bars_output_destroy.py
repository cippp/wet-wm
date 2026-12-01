#!/usr/bin/env python3
"""A screen that is destroyed takes its bars with it.

`remove_output` is the cable out, and on a resume the DRM backend destroys and
builds its outputs the same way. The backdrop and the scene output go with the
screen; the bar and the infobar are trees of their own under the scene root, and
a destroy that forgot them left both in the scene at the place and with the
content they had. The screen that remains then draws its own plate over the old
one: two plates at two widths, and a clock frozen at the time the panel went
away. It is the same for the launcher, which is why both are checked here.

This run: two outputs, both bars out (no window covers them, no pointer is
needed), then the first output is removed. The second moves to 0,0 and draws its
bars there; the pixels where the first screen's bars were are background again.

What it catches: a bar or an infobar tree left in the scene when its output is
destroyed.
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

# The first screen is the smaller one: when it goes, the second moves to 0,0
# and the capture is its 800x600 box, so the places both of the old screen's
# bars were are still inside the picture
WIDTH, HEIGHT = 640, 480
SECOND = (800, 600)
ICON = 24
NAME = "wetbar"

BACKGROUND = (0, 0, 0)
PLATE = (29, 32, 33)


def data_home():
    """One desktop entry with no icon, so the bar draws its plate and slot."""
    home = tempfile.mkdtemp(prefix="wet-bars-destroy-")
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
                   # No hover strip: both bars stay out while nothing covers them
                   "bar = %s\n"
                   "bar_place = bottom 0 0\n"
                   "infobar = top 0\n" % (ICON, NAME))
    return path


def check(frame, x, y, want, what):
    got = pixel(frame, x, y)
    if got != want:
        raise fx.ScenarioError("%s: (%d,%d) is %r, not %r"
                               % (what, x, y, got, want))


def main():
    os.environ["XDG_DATA_HOME"] = data_home()
    directory = tempfile.mkdtemp()
    os.environ["WET_CONFIG"] = write_config(directory)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("add_output %d %d" % SECOND)
        first = [line.split()[1] for line in compositor.ok("outputs")
                 if " at 0,0 " in line][0]
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, SECOND[0] // 2, 6, PLATE,
              "the infobar of the newest screen")
        check(frame, SECOND[0] // 2, SECOND[1] - 2, PLATE,
              "the launcher of the newest screen")

        # The second screen moves to 0,0 when the first goes. Its bars are
        # centred on 400; the old screen's were centred on 320
        compositor.ok("remove_output %s" % first)
        compositor.ok("settle")
        frame = compositor.dump("-")

        check(frame, WIDTH // 2 - 10, 6, BACKGROUND,
              "the infobar of the destroyed screen at its old middle")
        check(frame, WIDTH // 2 - 10, HEIGHT - 2, BACKGROUND,
              "the launcher of the destroyed screen at its old middle")
        check(frame, SECOND[0] // 2, 6, PLATE,
              "the infobar of the screen that is left")
        check(frame, SECOND[0] // 2, SECOND[1] - 2, PLATE,
              "the launcher of the screen that is left")

    print("bars_output_destroy: a destroyed screen takes its bar and its "
          "infobar with it, and the screen that is left draws its own")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("bars_output_destroy", main))
