#!/usr/bin/env python3
"""Clone mode: what is on one screen is on the other, pixel for pixel.

`mirror = 1` puts every screen on the first one's box instead of beside it, and
the scene draws that box for each of them: the desktop stays one screen wide and
two panels show it. It is a placement, not a second render pass — which is why
the frames have to come out *identical*, not merely similar.

The scene: a screen, a window, a second screen. Both screens report `0,0`, both
frames are the same picture, and a second window is in both of them. Then the
second screen is switched off and on: the desktop is still there, and the screens
are on top of each other again. The last part starts with no config file at all:
`mirror` is 0 unless a line asks for it, so two screens are two desktops even on
the first start — a clone is a line somebody wrote, not what a fresh session does.

What it catches: a mirror placed beside the desktop instead of on it (the second
frame is backdrop), and the default flipped the other way (`0,0` on the second
screen, so the two frames of a fresh session are the same picture).
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
SECOND = (800, 600)

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
BLUE = (0, 0, 255)

CONFIG = """\
layout = tile
mirror = 1
gaps = 0
out_gaps = 0
border = 0
titlebar = none
shadow = 0
radius = 0
background = #00ff00
"""


def output_line(compositor, name):
    for line in compositor.ok("outputs"):
        fields = line.split()
        if fields[1] == name:
            return line
    raise fx.ScenarioError("no output %s: %r" % (name, compositor.ok("outputs")))


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def check(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def clients(compositor):
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        lines = file.read().splitlines()
    out = []
    for line in lines:
        fields = line.split()
        if fields[0] != "client":
            continue
        at = fields.index("geom")
        out.append({"output": fields[5],
                    "geom": (fields[at + 1], fields[at + 2])})
    return out


def red_pixels(image):
    """How much of a capture is the red the window is painted in."""
    pixels = image["pixels"]
    return sum(1 for i in range(0, len(pixels), 3)
               if pixels[i] > 200 and pixels[i + 1] < 60
               and pixels[i + 2] < 60)


def two_screens(compositor):
    reply = compositor.ok("add_output %d %d" % SECOND)
    second = [line for line in reply if line.startswith("output ")
              ][0].split()[1]
    first = [line.split()[1] for line in compositor.ok("outputs")
             if line.split()[1] != second][0]
    return first, second


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        first, second = two_screens(compositor)
        for name in (first, second):
            check("at 0,0" in output_line(compositor, name),
                  "%s is not on the first screen's box: %s"
                  % (name, output_line(compositor, name)))

        compositor.spawn_client("%s --size 300x200 --color ff0000 --title one"
                                % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        frame = compositor.dump(first)
        check_pixel(frame, WIDTH // 2, HEIGHT // 2, "the window on the first "
                    "screen", want=RED)
        fx.check_equal(frame, compositor.dump(second),
                       "the two screens with one window")

        compositor.spawn_client("%s --size 300x200 --color 0000ff --title two"
                                % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        fx.check_equal(compositor.dump(first), compositor.dump(second),
                       "the two screens with two windows")
        for window in clients(compositor):
            expect(window["output"] == first,
                   "a window is on a mirror instead of the screen that draws: %r"
                   % window)

        # The second screen goes away and comes back: the desktop does not
        compositor.ok("monitor %s off" % second)
        frame = compositor.dump(first)
        check_pixel(frame, WIDTH // 2, HEIGHT // 2, "the screen that is left",
                    want=BLUE)
        compositor.ok("monitor %s on" % second)
        check("at 0,0" in output_line(compositor, second),
              "the second screen did not come back onto the desktop: %s"
              % output_line(compositor, second))
        fx.check_equal(compositor.dump(first), compositor.dump(second),
                       "the two screens after a screen came back")

    # A config file that does not ask for mirroring keeps the desktop it
    # describes: two screens side by side, which is what the file's silence means
    plain = os.path.join(directory, "plain")
    with open(plain, "w") as file:
        file.write(CONFIG.replace("mirror = 1\n", ""))
    os.environ["WET_CONFIG"] = plain
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        first, second = two_screens(compositor)
        expect("at %d,0" % WIDTH in output_line(compositor, second),
               "a config file without `mirror` still mirrored the screens: %s"
               % output_line(compositor, second))
        compositor.spawn_client("%s --size 300x200 --color ff0000 --title one"
                                % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")

        # The line goes in, `reload` runs, and the screens move: the same
        # command that changes every other setting has to change this one
        with open(plain, "w") as file:
            file.write(CONFIG)
        compositor.ok("reload")
        expect("at 0,0" in output_line(compositor, second),
               "`reload` did not mirror the screens: %s"
               % output_line(compositor, second))
        fx.check_equal(compositor.dump(first), compositor.dump(second),
                       "the two screens after a reload turned mirroring on")
        with open(plain, "w") as file:
            file.write(CONFIG.replace("mirror = 1\n", ""))
        compositor.ok("reload")
        expect("at %d,0" % WIDTH in output_line(compositor, second),
               "`reload` did not put the screens side by side again: %s"
               % output_line(compositor, second))

    # No config file anywhere: the default is a clone off, the screens beside
    # each other — a fresh session is the desktop a second panel extends
    missing = os.path.join(directory, "there-is-no-config-here")
    os.environ["WET_CONFIG"] = missing
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        first, second = two_screens(compositor)
        expect("at 0,0" in output_line(compositor, first),
               "with no config file %s is not at the origin: %s"
               % (first, output_line(compositor, first)))
        expect("at %d,0" % WIDTH in output_line(compositor, second),
               "with no config file %s is mirrored: %s"
               % (second, output_line(compositor, second)))
        compositor.spawn_client("%s --size 300x200 --color ff0000 --title one"
                                % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        expect(red_pixels(compositor.dump(first)) > 0,
               "the window is not on the first screen of a session with no"
               " config file")
        expect(red_pixels(compositor.dump(second)) == 0,
               "the window is on the second screen of a session with no config"
               " file, so the screens are a clone")

    print("mirror: every screen draws the first one's box when a line asks "
          "for it, and the screens extend when none does")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("mirror", main))
