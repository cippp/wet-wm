#!/usr/bin/env python3
"""A tiled window that went float -> maximize comes back to its tile.

The three states a window can be in are not one ladder: `float` is a flag of the
window, `maximized` is the state it is drawn in, and `toggle_floating()` only
ever flips the flag. So a window that left the layout, asked for the screen and
then left `float` again kept `maximized` — the layout places only windows whose
state is `normal`, so the window stayed the screen and `Super+f` looked like it
did nothing.

The scene: two tiled windows, the second one floated, maximized and put back.
The pixels say the master column and the bottom row came back, and the top row
is the backdrop again — a window still filling the screen fails all three. The
state says the word too: a window that came back is `normal` and not `float`.

What it catches: `toggle_floating()` that leaves the state alone (the state says
`maximized` and the screen is the window), and one that clears the state but not
the layout's own order (the window stays where it was raised).
"""

import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

RED = (255, 0, 0)
BLUE = (0, 0, 255)
MAGENTA = (255, 0, 255)

CONFIG = """\
layout = tile
gaps = 0
border = 0
titlebar = none
background = #00ff00
"""

STATE = re.compile(r"^client (\d+) workspace \d+ output \S+ (tile|float) "
                   r"\S+ (normal|maximized|fullscreen) geom (\d+),(\d+) "
                   r"(\d+)x(\d+) ")


def windows(compositor):
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        lines = file.read().splitlines()
    found = {}
    for line in lines:
        match = STATE.match(line)
        if match is None:
            continue
        found[int(match.group(1))] = {
            "floating": match.group(2) == "float",
            "state": match.group(3),
            "box": (int(match.group(4)), int(match.group(5)),
                    int(match.group(6)), int(match.group(7))),
        }
    return found


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for colour in ("ff0000", "0000ff", "ff00ff"):
            compositor.spawn_client("%s --size 300x200 --color %s"
                                    % (CLIENT, colour))
        compositor.ok("wait_mapped 3")
        compositor.ok("settle")

        # The newest window is the master column, the other two the rows
        frame = compositor.dump("-")
        check_pixel(frame, 200, 150, "the master", want=MAGENTA)
        check_pixel(frame, 600, 150, "the top row before the round trip",
                    want=BLUE)
        check_pixel(frame, 600, 450, "the bottom row before the round trip",
                    want=RED)

        # Tile -> float -> maximize: the window is the screen
        compositor.ok("focus 3")
        compositor.ok("key f")
        compositor.ok("settle")
        compositor.ok("key super+shift+m")
        compositor.ok("settle")
        screen = compositor.dump("-")
        check_pixel(screen, 600, 50, "the maximized window over the master",
                    want=MAGENTA)
        check_pixel(screen, 200, 500, "the maximized window over the rows",
                    want=MAGENTA)
        expect(windows(compositor)[3]["state"] == "maximized",
               "the maximize did not arrive: %r" % (windows(compositor),))

        # ...and back into the layout
        compositor.ok("key f")
        compositor.ok("settle")
        back = compositor.dump("-")
        check_pixel(back, 200, 150, "the master after the round trip",
                    want=BLUE)
        check_pixel(back, 600, 150, "the top row after the round trip",
                    want=RED)
        check_pixel(back, 600, 450, "the window back in its tile", want=MAGENTA)

        found = windows(compositor)[3]
        expect(not found["floating"], "the window is still marked floating")
        expect(found["state"] == "normal",
               "the window is still %r" % (found["state"],))
        expect(found["box"] == (440, 300, 360, 300),
               "the window came back to %r, not its tile"
               % (found["box"],))

        if compositor.process.poll() is not None:
            raise fx.ScenarioError("the compositor exited: %s"
                                   % compositor.log_tail())

    print("maximize_then_tile: a window that went float -> maximize comes back "
          "to its tile")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("maximize_then_tile", main))
