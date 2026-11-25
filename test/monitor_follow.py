#!/usr/bin/env python3
"""A screen coming back pushes the others, and the windows go with them.

A window's output is the screen under its box, and the layout gives every screen
a place in the order: the leftmost starts at 0,0 and the next one begins at its
right edge. So a screen that comes back — `monitor <name> on`, or a cable back
in, which is the same path — moves the screens after it, and a screen switched
off closes the gap the others move into. The windows do not move by themselves,
and they must: a window that stays where it is while the screen it was on slides
right changes screens instead, so the screen coming back at 0,0 takes the whole
desk with it and the screen that was drawing is left empty.

The scene: two screens, one window on each. The left one is switched off and
comes back. Its own window is arranged on the screen that is left, and the
window on *that* screen follows it when it moves — it is still on its screen,
drawn there, and the screen that came back is empty. The second half is a
floating window in the same place: a float keeps its own box, and the box slides
with the screen under it too, in both directions (off moves the screen to 0,0,
on moves it back).

What it catches: the places of the screens moving without the windows (the
window of the screen that is left is read as being on the screen that came
back), and a float moved only when it is tiled again.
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
SECOND = (400, 300)

BACKGROUND = (0, 255, 0)
MAGENTA = (255, 0, 255)
BLUE = (0, 0, 255)

# No border and no gaps: every pixel an assertion reads is either the wallpaper
# or the whole of a window, and the numbers are the layout's
CONFIG = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
"""


def state(compositor):
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        lines = file.read().splitlines()
    windows = {}
    for line in lines:
        fields = line.split()
        if fields[0] != "client":
            continue
        at = fields.index("geom")
        x, y = (int(v) for v in fields[at + 1].split(","))
        width, height = (int(v) for v in fields[at + 2].split("x"))
        windows[" ".join(fields[fields.index("title") + 1:])] = {
            "output": fields[5], "x": x, "y": y,
            "width": width, "height": height,
        }
    return windows


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    first = "HEADLESS-1"

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff00ff --title one"
                                % CLIENT)
        compositor.ok("wait_mapped 1")

        reply = compositor.ok("add_output %d %d" % SECOND)
        second = [line for line in reply if line.startswith("output ")
                  ][0].split()[1]
        compositor.ok("pointer %d 100" % (WIDTH + 100))
        compositor.spawn_client("%s --size 200x150 --color 0000ff --title two"
                                % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("place 2")
        compositor.ok("layout tile")

        # One window on each screen, and each fills its own
        frame = compositor.dump(first)
        check_pixel(frame, WIDTH // 2, HEIGHT // 2, "the window on the first "
                    "screen", want=MAGENTA)
        frame = compositor.dump(second)
        check_pixel(frame, SECOND[0] // 2, SECOND[1] // 2,
                    "the window on the second screen", want=BLUE)

        # The left screen goes off: the second one takes its place at 0,0, and
        # both windows are tiled on it
        compositor.ok("monitor %s off" % first)
        enabled = [line.split()[1] for line in compositor.ok("outputs")
                   if "enabled" in line]
        expect(enabled == [second], "the second output is not the only one "
               "left: %r" % compositor.ok("outputs"))
        expect("at 0,0" in [line for line in compositor.ok("outputs")
                            if line.split()[1] == second][0],
               "the screen that is left did not close the gap: %r"
               % compositor.ok("outputs"))
        # ...and the windows are drawn inside it, not in the box the screen had
        # before the gap closed
        windows = state(compositor)
        for title in ("one", "two"):
            expect(windows[title]["x"] < SECOND[0],
                   "the window %r is laid out where the screen used to be: %r"
                   % (title, windows[title]))
        frame = compositor.dump(second)
        check_pixel(frame, 4, SECOND[1] // 2, "the master column on the "
                    "screen that is left", want=BLUE)
        check_pixel(frame, SECOND[0] - 4, SECOND[1] // 2, "the stacked window "
                    "on the screen that is left", want=MAGENTA)

        # ...and it comes back at 0,0, pushing the other one to 800,0. Both
        # windows were on the screen that moved, so they move with it: still on
        # the second screen, still drawn there, and the first one is empty
        compositor.ok("monitor %s on" % first)
        lines = [line for line in compositor.ok("outputs")
                 if line.split()[1] == second]
        expect(lines and "at %d,0" % WIDTH in lines[0],
               "the second screen is not back beside the first one: %r"
               % compositor.ok("outputs"))
        windows = state(compositor)
        for title in ("one", "two"):
            expect(windows[title]["output"] == second,
                   "the window %r is not on the screen it was on: %r"
                   % (title, windows[title]))
            expect(windows[title]["x"] >= WIDTH,
                   "the window %r did not move with its screen: %r"
                   % (title, windows[title]))
        frame = compositor.dump(first)
        for x, y in ((WIDTH // 2, HEIGHT // 2), (4, 4), (WIDTH - 4, HEIGHT - 4)):
            check_pixel(frame, x, y, "the screen that came back, empty",
                        want=BACKGROUND)
        frame = compositor.dump(second)
        check_pixel(frame, 4, SECOND[1] // 2, "the master column on the "
                    "screen that moved", want=BLUE)

        # A float keeps its own box, and the box goes with its screen too: the
        # second window floats at 850,50 on the second screen, the first screen
        # goes off (the second slides to 0,0) and comes back (it slides to 800)
        compositor.ok("focus 2")
        compositor.ok("key super+f")
        compositor.ok("move 2 %d 50" % (WIDTH + 50))
        # `state` is written by an arrange, and a float is not placed by one
        compositor.ok("layout tile")
        windows = state(compositor)
        expect(windows["two"]["x"] == WIDTH + 50,
               "the float is not where it was put: %r" % windows["two"])

        compositor.ok("monitor %s off" % first)
        windows = state(compositor)
        expect(windows["two"]["output"] == second
               and windows["two"]["x"] == 50 and windows["two"]["y"] == 50,
               "the float did not follow its screen off the gap: %r"
               % windows["two"])
        frame = compositor.dump(second)
        check_pixel(frame, 60, 60, "the float on the screen that moved",
                    want=BLUE)

        compositor.ok("monitor %s on" % first)
        windows = state(compositor)
        expect(windows["two"]["output"] == second
               and windows["two"]["x"] == WIDTH + 50
               and windows["two"]["y"] == 50,
               "the float did not follow its screen back: %r"
               % windows["two"])

    print("monitor_follow: a screen coming back pushes the others, and the "
          "windows — tiled and floating — go with them")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("monitor_follow", main))
