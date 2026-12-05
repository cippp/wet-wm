#!/usr/bin/env python3
"""A window that maps in the state it asked for, at its own size.

Vivaldi with a saved maximized window is the case: the toplevel asks for
`set_maximized` after its first configure and before its buffer, and then draws
the first buffer at the size it had (1346x1258 on a 1920x1080 panel) — the
configure that answered the request is one it ignored. The compositor told the
layout that the window is maximized, so `tile` does not place it, and the map
path used to place it as a float: the window sat in the middle of the screen at
its own size, with the wallpaper around it. It is on screen for anyone looking,
and it is not maximized.

What the fix is: a window that maps in a state the layout does not place asks for
the state's box again once it is mapped — the configure sent before its buffer is
one it may have drawn past. The assertion is the corner of the screen: a
maximized window with `border = 0` covers it, and the window that was placed as a
float at 300x200 does not.

Mutations caught: `place_client()` called for every window at map (the window is
the float box in the middle); the state's box not asked for again after the map
(the client keeps the size it mapped with, so the corner is the backdrop);
`tile` placing a maximized window in a column (the corner is the far tile's, which
is another colour or the backdrop).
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

MAGENTA = (255, 0, 255)
BACKDROP = (0, 255, 0)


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
        # The far corner: the window covers the output
        got = pixel(frame, WIDTH - 3, HEIGHT - 3)
        if got != MAGENTA:
            raise fx.ScenarioError(
                "the window that mapped maximized is not the screen: %r at the "
                "corner, %r at the middle"
                % (got, pixel(frame, WIDTH // 2, HEIGHT // 2)))
        # And it is the window and not a scaled copy of it: the middle is its
        # colour too, so the whole box is covered
        middle = pixel(frame, WIDTH // 2, HEIGHT // 2)
        if middle != MAGENTA:
            raise fx.ScenarioError("the maximized window has a hole: %r at the "
                                   "middle" % (middle,))

    print("maximize_late: a window that maps in the state it asked for gets the "
          "state's box once it is on screen")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("maximize_late", main))
