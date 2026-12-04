#!/usr/bin/env python3
"""The config file: gaps, workspace names and keybindings, read at startup and on
`reload`.

Each of the three settings is asserted where it is observable, not where it is
stored:

* `gaps = 44` between the two tiles, seen as green between the master's right
  edge and the stack's left border — a gap the pixels would not show if the
  setting had been ignored;
* `workspace 2 = code`, seen in the reply to `workspace` while that one is on
  screen;
* `bind super+q = float`, which is the default's close on this key doing
  something else, and `bind super+shift+w = workspace 2`, a key only the file
  binds (Super+Shift+w does nothing by default).

Then `reload` with a different file, and all three turn around: no gap (the tiles
touch), a renamed workspace, and Super+Shift+w is not bound any more — `key
super+shift+w` is refused, which a table that merged instead of replacing would
not do.
`reload` is the same file re-read, so its reply means the new file is in force.

A file with a broken line is read line by line: the lines before it set the gap
and the name, the broken line keeps its key at the default, and the message names
the line — a typo costs a line, not the file.
"""

import os
import sys
import tempfile
import time

# The harness is the fixture's: the scenarios, the control channel and the pixel
# checks live in umbrella and drive either compositor. This one needs the WM, so
# it lives with the WM and imports what it shares.
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 200, 150
MASTER = int(WIDTH * 0.55)
GAP = 44

BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)
RED = (255, 0, 0)
FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)

FIRST = """\
# the tests' config: a wide gap, a named workspace, three bindings
gaps = %d
workspace 2 = code
bind super+d = workspace 2
bind super+q = float
bind super+shift+w = workspace 2
""" % GAP

SECOND = """\
# after the reload: no gap, both workspaces named, no bindings of its own
gaps = 0
workspace 1 = main
workspace 2 = work
"""

BROKEN = """\
gaps = 30
workspace 1 = oops
gaps = banana
"""


def pump(compositor, x, y, want, what):
    """The settled frame in which one pixel is what the scenario means.

    A window that appears or is re-tiled is the client's own business: its commit
    comes one or more frames after the command that asked for it, and a dump is
    only worth asserting on once it has. Polling the pixel the change has to show
    is a wait that asserts something; if it never comes, the last frame is what
    the failure is about.
    """
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        compositor.ok("settle")
        frame = compositor.dump("-")
        if pixel(frame, x, y) == tuple(want):
            return frame
    raise fx.ScenarioError("%s: (%d, %d) never became %r" % (what, x, y, want))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(FIRST)
    # The compositor reads $WET_CONFIG instead of the XDG path, which is how a
    # scenario runs one without touching the user's own config
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("layout tile")
        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")

        # The gap is between the master's tile and the stack's, so it is green.
        # The first frame after `layout tile` is waited for rather than
        # assumed: the windows commit the sizes it asked for, and until they
        # have, what the frame shows is the cascade they mapped in
        wide = pump(compositor, 200, 300, WHITE, "inside the master's tile")
        check_pixel(wide, MASTER - GAP // 2, 300, "the gap from the config",
                    want=BACKGROUND)
        check_pixel(wide, MASTER + 1, 300, "the stack's border past the gap",
                    want=UNFOCUSED)

        if compositor.ok("workspace") != ["workspace 1"]:
            raise fx.ScenarioError("workspace 1 should have no name")

        # The binding from the file, on a key the default does not use
        compositor.ok("key d")
        if compositor.ok("workspace") != ["workspace 2 code"]:
            raise fx.ScenarioError("workspace 2 should be named 'code'")
        hidden = compositor.dump("-")
        check_pixel(hidden, 400, 300, "workspace 2, where nothing is",
                    want=BACKGROUND)

        compositor.ok("key 1")
        back = compositor.dump("-")
        check_pixel(back, MASTER - GAP // 2, 300, "the gap, back on workspace 1",
                    want=BACKGROUND)

        # Super+q is a float now, not a close: the window it floats leaves the
        # layout and the other one takes the whole output
        compositor.ok("key q")
        floated = compositor.dump("-")
        check_pixel(floated, MASTER - GAP // 2, 300,
                    "the space the floated window left", want=WHITE)

        # And back in the layout, which is the default Super+f
        compositor.ok("key f")
        tiled = compositor.dump("-")
        check_pixel(tiled, MASTER - GAP // 2, 300, "the gap again, after Super+f",
                    want=BACKGROUND)

        # A key only the file binds: it leaves this workspace empty, and the
        # view stays where it is
        compositor.ok("key super+shift+w")
        if compositor.ok("workspace") != ["workspace 2 code"]:
            raise fx.ScenarioError("Super+Shift+w did not go to workspace 2")
        sent = compositor.dump("-")
        check_pixel(sent, 400, 300, "the workspace the windows were left on",
                    want=BACKGROUND)

        compositor.ok("key 1")
        home = compositor.dump("-")
        check_pixel(home, MASTER - GAP // 2, 300, "the gap, one more time",
                    want=BACKGROUND)

        # The same file, re-read after being replaced
        with open(path, "w") as file:
            file.write(SECOND)
        compositor.ok("reload")
        if compositor.ok("workspace") != ["workspace 1 main"]:
            raise fx.ScenarioError("the reload did not rename workspace 1")

        # A red window: with the gap at 0 it starts at the master column, not
        # 44 px past it
        reply = compositor.channel.line(
            "spawn_client %s --size %dx%d --color ff0000"
            % (CLIENT, WIN_W, WIN_H))
        red_id = int(reply.split()[-1])
        compositor.ok("wait_mapped %d" % red_id)
        reloaded = pump(compositor, MASTER - GAP // 2, 300, RED,
                        "the gap the reload removed")
        check_pixel(reloaded, MASTER + 4, 100, "the stack past the master",
                    want=WHITE)

        # Super+Shift+w was the file's, and the new file does not bind it: the
        # table was replaced, not merged
        try:
            compositor.ok("key super+shift+w")
        except fx.ScenarioError as error:
            if "not handled" not in str(error):
                raise
        else:
            raise fx.ScenarioError("Super+Shift+w survived the reload")

        # A file with one broken line is still the file: the two lines before it
        # set a gap and a name, and only the third — `gaps = banana` — does
        # nothing, which the log says with its line
        with open(path, "w") as file:
            file.write(BROKEN)
        compositor.ok("reload")
        if compositor.ok("workspace") != ["workspace 1 oops"]:
            raise fx.ScenarioError(
                "the lines before the broken one were not applied")
        with open(compositor.log_path, "r", errors="replace") as file:
            log = file.read()
        if "line 3" not in log or "gaps" not in log:
            raise fx.ScenarioError("the broken line was not reported: %s"
                                   % log[-600:])
        partially = compositor.dump("-")
        check_pixel(partially, MASTER - 30 // 2, 300,
                    "the gap the good line set", want=BACKGROUND)

    print("config: gaps, workspace names and keybindings, at startup and on "
          "reload")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("config", main))
