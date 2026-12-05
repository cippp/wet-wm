#!/usr/bin/env python3
"""A window that maps in a tile asking for a maximize the tile keeps.

Vivaldi with a saved maximized window is the case: the toplevel asks for
`set_maximized` after its first configure and before its buffer, and then draws
the first buffer at the size it had (1346x1258 on a 1920x1080 panel) — the
configure that answered the request is one it ignored. The compositor told the
layout the window is maximized, so `tile` did not place it, and the map path used
to place it as a float: the window sat in the middle of the screen at its own
size, with the wallpaper around it. It is on screen for anyone looking, and it is
not maximized.

What the decision is: in a tile the client decides nothing about its box. The
tile's box is the layout's answer, a maximize belongs to the windows the layout
does not place (a float, or every window of a workspace laid out floating), and
fullscreen is the one state the grid still gives up to the client. The request is
answered anyway — the protocol wants a configure for it — and the answer is the
tile.

The assertion is the state word and the box: the window is `normal`, not
`maximized`, and the only tile of an 800x600 output is the whole output, border
included, so its corner is the window and not the wallpaper.

Mutations caught: the request honored in a tile (the state word says `maximized`);
the window placed at its own size instead of the tile (the corner and the middle
are the backdrop, with a 300x200 window between them); the request not answered
(the client waits for a configure and never maps).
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
BACKDROP = (0, 255, 0)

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
        file.write("layout = tile\ngaps = 0\nborder = 0\ntitlebar = none\n"
                   "background = #00ff00\n")
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client(
            "%s --size 300x200 --color ff00ff --maximize-late" % CLIENT,
            control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")

        frame = compositor.dump("-")
        # The only tile covers the output: the corner is the window
        got = pixel(frame, WIDTH - 3, HEIGHT - 3)
        if got != MAGENTA:
            raise fx.ScenarioError(
                "the window that asked for a maximize is not the tile: %r at "
                "the corner, %r in the middle"
                % (got, pixel(frame, WIDTH // 2, HEIGHT // 2)))
        middle = pixel(frame, WIDTH // 2, HEIGHT // 2)
        if middle != MAGENTA:
            raise fx.ScenarioError("the tile has a hole: %r in the middle"
                                   % (middle,))
        # And the state is the tile's: the request changed nothing
        state = read_state(compositor)
        if state != "normal":
            raise fx.ScenarioError(
                "the client's maximize reached the tiled window: the state "
                "says %r, expected 'normal'" % (state,))

    print("maximize_late: a tiled window keeps its tile when the client asks "
          "for a maximize")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("maximize_late", main))
