#!/usr/bin/env python3
"""A floating window keeps the maximize it asks for.

The other half of the decision in `maximize_late.py`: in a tile the client
decides nothing about its box, and a maximize belongs to the windows the layout
does not place. A workspace laid out floating is exactly those windows, so the
request is honored there — the state is on the window by the time it maps, and the
map path asks for the state's box.

The assertion is the state word and the box: the window is `maximized`, and a
maximized window with `border = 0` covers the 800x600 output, so its corner is
the window and not the wallpaper. A request ignored in a float fails on the state
(`normal`), and one that is answered with a box of the window's own size fails at
the corner, with a 300x200 window in the middle of the screen.

Mutations caught: the float left out of the request handler (the state says
`normal`); the state set but the box not asked for again after the map (the window
mapped at 300x200 and the corner is the backdrop).
"""

import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

MAGENTA = (255, 0, 255)

# The state word on the window's line, wherever the rest of it has got to
STATE = re.compile(r"^client 1 .* (normal|maximized|fullscreen) ")


def read_state(compositor):
    """The state word on the only window's line, or None if it has none."""
    path = os.path.join(compositor.runtime, "wet", "state")
    if not os.path.exists(path):
        return None
    with open(path) as file:
        for line in file:
            found = STATE.match(line)
            if found:
                return found.group(1)
    return None


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("layout = float\ngaps = 0\nborder = 0\ntitlebar = none\n"
                   "background = #00ff00\n")
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client(
            "%s --size 300x200 --color ff00ff --maximize-late" % CLIENT,
            control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")

        # The state first: a request answered in a float is a maximize
        state = read_state(compositor)
        if state != "maximized":
            raise fx.ScenarioError(
                "the floating window's maximize did not arrive: the state "
                "says %r, expected 'maximized'" % (state,))

        frame = compositor.dump("-")
        got = pixel(frame, WIDTH - 3, HEIGHT - 3)
        if got != MAGENTA:
            raise fx.ScenarioError(
                "the maximized float is not the screen: %r at the corner, "
                "%r in the middle"
                % (got, pixel(frame, WIDTH // 2, HEIGHT // 2)))
        middle = pixel(frame, WIDTH // 2, HEIGHT // 2)
        if middle != MAGENTA:
            raise fx.ScenarioError("the maximized float has a hole: %r in the "
                                   "middle" % (middle,))

    print("maximize_float: a floating window keeps the maximize it asks for")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("maximize_float", main))
