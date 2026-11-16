#!/usr/bin/env python3
"""A client that asks for a state before its first commit.

meld is one: GTK sends `xdg_toplevel.set_maximized` as soon as the toplevel
exists, before the surface has been committed even once. Answering that request
with a configure is not allowed — wlr_xdg_surface_schedule_configure() asserts on
an uninitialized surface — and the compositor aborted, which is what meld did to
the session.

The request is answered by the initial configure instead: the window maps with
the layout's size, and a toolkit that still wants the state asks again from the
screen.

What it catches: a configure scheduled before the first commit (the compositor
dies and nothing in the capture is drawn), and a window that never maps because
the request swallowed the initial configure.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

MAGENTA = (255, 0, 255)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("layout = tile\n")
    os.environ["NEW_WM_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client(
            "%s --size 300x200 --color ff00ff --maximize-early" % CLIENT,
            control=True)
        # The compositor dies of the assertion if the request is answered where
        # it arrives, so this command and the next ones are the assertion
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")

        frame = compositor.dump("-")
        # The window is on screen, tiled by the layout: the state it asked for
        # before it existed is not a size it ever had
        got = pixel(frame, WIDTH // 2, HEIGHT // 2)
        if got != MAGENTA:
            raise fx.ScenarioError("the window is not drawn: %r at the middle"
                                   % (got,))

    print("maximize_early: a request before the first commit is answered by "
          "the initial configure, and the compositor lives")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("maximize_early", main))
