#!/usr/bin/env python3
"""A dialog is not part of the layout: it floats, over its parent.

gcr's "Authentication required" is the window this exists for. It is what a
session gets when something asks for a password, it has no taskbar and nobody
wants it tiled into a corner of the screen, and before this it did exactly that:
the prompt took its place in the master column, and the popups hanging off it —
the menus and tooltips of a GTK dialog — came up in whatever corner that column
started in.

dwl's client_is_float_type() is the rule, and this is the same one: a window that
another window opened (`set_transient_for`) floats, and so does one that asked
for a size it cannot be given (`min_size == max_size`, which is how a toolkit
says "this window has one size"). The first is a question about a window, so it
belongs on that window's workspace and comes up with it; the second is a box the
layout cannot fill.

What this scenario asserts, one property each:

* a dialog is floating, not tiled: the state file says `float` for it and `tile`
  for its parent, and the parent is alone in the layout again — the master covers
  the whole output, which a second tiled window would have taken 45% of;
* it belongs to its parent's workspace: opened while the person is looking at
  another workspace, it lands on the parent's, and the workspace on screen stays
  as empty as it was. It also does not take the focus there — a window that has
  the keyboard and cannot be seen is typing into nothing;
* it is placed centered, not in the corner a cascade starts in: `place` is the
  function a session runs when a window maps, and it puts the dialog's middle on
  the middle of the screen, with the parent still visible around it;
* a window that fixes its own size floats too, with no parent at all, and keeps
  the size it asked for inside the layout's area.

Mutations caught: a map handler without the parent branch (the dialog tiles, on
the workspace on screen), one without the size-hint branch (the fixed-size window
tiles and is stretched to the master column), and a placement that keeps the
corner cascade for dialogs (the dialog's box is at (0, 0), where the parent is).
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
BLUE = (0, 0, 255)
CYAN = (0, 255, 255)

# A tiling layout and no decorations: the boxes are the layout's, so a window out
# of it is visible as a box of its own
CONFIG = ("layout = tile\nborder = 0\ngaps = 0\nout_gaps = 0\n"
          # The title bar has a scenario of its own; these boxes are the frame's
          "titlebar = none\n")


def state(compositor):
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        return file.read().splitlines()


def client_line(compositor, id):
    for line in state(compositor):
        if line.startswith("client %d " % id):
            return line
    raise fx.ScenarioError("no client %d in the state: %s"
                           % (id, state(compositor)))


def expect_client(compositor, id, workspace, layout, what):
    line = client_line(compositor, id)
    parts = line.split()
    # By the words and not by their positions: the line gained an output and
    # will gain other fields
    got = (int(parts[parts.index("workspace") + 1]),
           parts[parts.index("output") + 2])
    if got != (workspace, layout):
        raise fx.ScenarioError("%s: %r, expected workspace %d %s"
                               % (what, line, workspace, layout))


def frame(compositor):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        compositor.ok("settle")
        return compositor.dump("-")
    raise fx.ScenarioError("the compositor does not settle")


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # The program's window, and a second one it will open as a dialog of the
        # first: one connection, so the parent is a window the compositor knows
        compositor.spawn_client(
            "%s --size 300x200 --color ff0000 --app-id app"
            " --second-window 0000ff --second-size 400x300 --second-dialog"
            % CLIENT, control=True)
        compositor.ok("wait_mapped 1")

        # Opened from another workspace: the dialog is its parent's, and it does
        # not come up here
        compositor.ok("workspace 2")
        compositor.client_command("second")
        compositor.wait_mapped(2)
        expect_client(compositor, 2, 1, "float", "the dialog")
        expect_client(compositor, 1, 1, "tile", "its parent")
        reply = compositor.channel.command("focused")
        if "focused 2" in reply:
            raise fx.ScenarioError("a dialog on a hidden workspace took the "
                                   "focus: %r" % reply.strip())
        check_pixel(frame(compositor), WIDTH // 2, HEIGHT // 2,
                    "the workspace it was opened from",
                    BACKGROUND)

        # Back on the parent's workspace: the parent is alone in the layout, so it
        # has the whole output
        compositor.ok("workspace 1")
        check_pixel(frame(compositor), WIDTH - 100, HEIGHT // 2,
                    "the parent, alone in the layout",
                    RED)

        # And the dialog is centered on the screen, over the parent, instead of in
        # the corner the cascade starts in (its box is 400x300 in an 800x600
        # output: (200, 150) to (600, 450))
        compositor.ok("place 2")
        compositor.ok("settle")
        centered = frame(compositor)
        check_pixel(centered, WIDTH // 2, HEIGHT // 2,
                    "the dialog's middle",
                    BLUE)
        check_pixel(centered, 210, 160, "the dialog's top left", BLUE)
        check_pixel(centered, 100, 100, "the parent around the dialog", RED)

        # A window that fixes its own size has no parent and still floats
        compositor.spawn_client(
            "%s --size 200x140 --color 00ffff --app-id fixed --fixed" % CLIENT)
        compositor.ok("wait_mapped 3")
        expect_client(compositor, 3, 1, "float", "a window with a fixed size")
        fixed = frame(compositor)
        check_pixel(fixed, 100, 100, "the fixed-size window", CYAN)
        check_pixel(fixed, 300, 100, "the parent beside it", RED)

    print("dialog: a dialog floats, over its parent, and is centered")


sys.exit(fx.run("dialog", main))
