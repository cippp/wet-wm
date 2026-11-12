#!/usr/bin/env python3
"""A workspace keeps the arrangement it was left in.

dwl keeps `mfact` and `nmaster` per monitor and shares them between the tags that
monitor shows, so switching tags never changes the split; the layout itself is one
per monitor too. This fork's workspaces are shown one at a time on the same
output, and the three were one value on the compositor: `layout monocle` on the
second workspace took the first one with it, and the split and the column's
height set up on one workspace were what the next one opened with. So they live in
the workspace now, and these are the assertions that say so — each one is a
property that a single set of values cannot have:

* the master column, moved to 60% on the first workspace, and the second
  workspace moved to 50% and put in monocle: coming back, the column is still at
  60% (the probe at x=450 is inside a master that ends at 480 and would be in the
  stack at 400) and the stack is still on screen (monocle would fill the frame
  with the focused window's colour);
* `incnmaster -1` on the first workspace puts both windows in full-width rows;
  `incnmaster +1` on the second and a switch back leaves the rows where they
  were — one column shared would put the newest window back in a narrow master,
  which is what the probe at x=600 sees;
* and a file that says `layout = monocle` puts every workspace in monocle, not
  only the one the session starts on: two windows on the second one fill the
  screen with the focused colour instead of sitting in a column and a stack;
* `layout 2 = monocle` under a `layout = tile` names the second workspace and
  leaves the rest to the file's layout: the first one is a column and a stack,
  the second is one colour, and the way back is the column again. A file with a
  line the parser did not know would be refused as a whole, and the compositor
  would run its defaults — floating windows — so every one of those checks sees
  it.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 300, 200

RED = (255, 0, 0)
GREEN = (0, 255, 0)
BLUE = (0, 0, 255)


def write_config(directory, lines):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("".join(line + "\n" for line in lines))
    return path


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = write_config(directory, ["# the defaults"])

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for colour in ("ff0000", "0000ff"):
            compositor.spawn_client("%s --size %dx%d --color %s"
                                    % (CLIENT, WIN_W, WIN_H, colour))
        compositor.ok("layout tile")

        # The first workspace: the master column out to 60% of the width
        compositor.ok("key l")
        picture = frame(compositor)
        check_pixel(picture, 450, 100, "the first workspace's master at 60%",
                    want=BLUE)
        check_pixel(picture, 500, 100, "the stack beside it", want=RED)

        # The second one: a narrower column, and monocle
        compositor.ok("key 2")
        compositor.ok("key h")
        compositor.ok("key m")
        compositor.ok("key 1")

        picture = frame(compositor)
        check_pixel(picture, 450, 100, "the column the first workspace kept",
                    want=BLUE)
        check_pixel(picture, 700, 400, "the first workspace is still tiled",
                    want=RED)

        # Both windows in full-width rows, and the second workspace left with a
        # master column of its own
        compositor.ok("key d")
        picture = frame(compositor)
        check_pixel(picture, 600, 100, "the newest window's row", want=BLUE)
        check_pixel(picture, 600, 400, "the row below it", want=RED)

        compositor.ok("key 2")
        compositor.ok("key i")
        compositor.ok("key 1")

        picture = frame(compositor)
        check_pixel(picture, 600, 100, "the rows the first workspace kept",
                    want=BLUE)
        check_pixel(picture, 600, 400, "on both halves", want=RED)

    # The file's layout is every workspace's starting one
    os.environ["NEW_WM_CONFIG"] = write_config(directory, ["layout = monocle"])
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("key 2")
        for colour in ("ff0000", "0000ff"):
            compositor.spawn_client("%s --size %dx%d --color %s"
                                    % (CLIENT, WIN_W, WIN_H, colour))
        picture = frame(compositor)
        check_pixel(picture, 100, 100, "monocle on a workspace the session "
                    "started away from", want=BLUE)
        check_pixel(picture, 700, 500, "and across the whole screen", want=BLUE)

        if compositor.process.poll() is not None:
            raise fx.ScenarioError("the compositor exited: %s"
                                   % compositor.log_tail())

    # A line can name one workspace, and the rest take the file's layout
    os.environ["NEW_WM_CONFIG"] = write_config(
        directory, ["layout = tile", "layout 2 = monocle"])
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for colour in ("ff0000", "0000ff"):
            compositor.spawn_client("%s --size %dx%d --color %s"
                                    % (CLIENT, WIN_W, WIN_H, colour))
        picture = frame(compositor)
        check_pixel(picture, 100, 100, "the file's layout on the first "
                    "workspace", want=BLUE)
        check_pixel(picture, 500, 100, "and its stack", want=RED)

        compositor.ok("key 2")
        for colour in ("00ff00", "ffff00"):
            compositor.spawn_client("%s --size %dx%d --color %s"
                                    % (CLIENT, WIN_W, WIN_H, colour))
        picture = frame(compositor)
        check_pixel(picture, 100, 100, "the layout the file named for the "
                    "second workspace", want=(255, 255, 0))
        check_pixel(picture, 700, 500, "across the whole screen",
                    want=(255, 255, 0))

        compositor.ok("key 1")
        picture = frame(compositor)
        check_pixel(picture, 500, 100, "the first workspace, unchanged",
                    want=RED)

    print("workspace settings: each workspace keeps its layout, its master "
          "column and its row count")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("workspace_settings", main))
