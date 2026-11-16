#!/usr/bin/env python3
"""Workspace swap: the digit of the workspace on screen goes back to the one before.

dwl's view() does this, and it is how the two keys get used: `alt+1` from the
fourth workspace shows the first, and `alt+1` again is the fourth, not a key that
does nothing. The alternative — the same key doing nothing — leaves the person
with no way back except the mouse or counting digits, so on a nine-workspace
desktop the pair is the only cheap undo there is.

What this scenario asserts, one property each:

* pressing the digit of the workspace on screen goes back to the one before it,
  and pressing it again goes forward again: the two alternate, so the key is a
  toggle rather than a one-way trip;
* it is the *previous* workspace and not the neighbouring number: 4 then 2 then 3
  and `3` again is 2, which no arithmetic on the digits gives;
* on the first workspace, with nothing shown before it, the key is a no-op —
  `previous_workspace` starts on the same one, so there is nothing to go back to
  and the window in front stays where it is;
* the windows follow: the workspace that comes back is drawn and the one left is
  not, which is the pixel this reads, because the number `workspace` answers
  could be right while the scene shows the wrong set;
* the control command `workspace <n>` is the same function, so `workspace 3`
  twice is a toggle too — the keys and the channel cannot drift apart.

The mutation this is written to catch is the one the code had before: an
`index == wm->workspace` that returns, which makes the second press a no-op.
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

RED = (255, 0, 0)
BLUE = (0, 0, 255)

INSIDE = (100, 100)

# The scenario writes its own config, because `mod` is a line a config file may
# move and the digits below are the defaults: a session whose file says
# `mod = alt` binds `alt+1`, and a scenario reading it would be asking for a key
# nothing binds. It is also what keeps the file out of the user's own config
CONFIG = """\
layout = float
border = 0
"""


def workspace(compositor):
    for line in compositor.ok("workspace"):
        if line.startswith("workspace "):
            return int(line.split()[1])
    raise fx.ScenarioError("workspace: no answer")


def expect(compositor, want, what):
    got = workspace(compositor)
    if got != want:
        raise fx.ScenarioError("%s: workspace %d, expected %d"
                               % (what, got, want))


def expect_pixel(compositor, want, what):
    frame = compositor.dump("-")
    got = pixel(frame, INSIDE[0], INSIDE[1])
    if got != tuple(want):
        raise fx.ScenarioError("%s: %r at (%d, %d), expected %r"
                               % (what, got, INSIDE[0], INSIDE[1], want))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["NEW_WM_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        expect(compositor, 1, "the workspace it starts on")

        # Nothing has been shown yet, so the key of the one on screen is a no-op
        compositor.ok("key super+1")
        expect(compositor, 1, "the first workspace's key, with nothing before it")

        # The toggle: 4, then back to 1, then 4 again
        compositor.ok("key super+4")
        expect(compositor, 4, "the key of 4")
        compositor.ok("key super+4")
        expect(compositor, 1, "the key of 4 again")
        compositor.ok("key super+4")
        expect(compositor, 4, "the key of 4 a third time")

        # The workspace before, not the neighbouring number: 4 -> 2 -> 3 -> 2
        compositor.ok("key super+2")
        expect(compositor, 2, "the key of 2")
        compositor.ok("key super+3")
        expect(compositor, 3, "the key of 3")
        compositor.ok("key super+3")
        expect(compositor, 2, "the key of 3 again, which is the workspace before")

        # The windows follow the workspace, not just the number: one on the first
        # workspace and one on the fourth, read as pixels
        compositor.ok("key super+1")
        expect(compositor, 1, "back on the first workspace")
        compositor.spawn_client(
            "%s --size 400x300 --color ff0000 --app-id one" % CLIENT)
        compositor.ok("wait_mapped 1")
        expect_pixel(compositor, RED, "the window on the first workspace")

        compositor.ok("key super+4")
        expect(compositor, 4, "the key of 4 with a window on 1")
        compositor.spawn_client(
            "%s --size 400x300 --color 0000ff --app-id four" % CLIENT)
        compositor.ok("wait_mapped 2")
        expect_pixel(compositor, BLUE, "the window of the fourth workspace")

        # The toggle carries the scene: the blue window goes, the red one comes
        compositor.ok("key super+4")
        expect(compositor, 1, "the key of 4 again, with a window on each")
        expect_pixel(compositor, RED, "the window of the first workspace")
        compositor.ok("key super+4")
        expect(compositor, 4, "and forward again")
        expect_pixel(compositor, BLUE, "the window of the fourth workspace")

        # The channel's command is the same function: `workspace 3` twice toggles
        compositor.ok("key super+1")
        expect(compositor, 1, "on the first workspace")
        compositor.ok("workspace 3")
        expect(compositor, 3, "workspace 3")
        compositor.ok("workspace 3")
        expect(compositor, 1, "workspace 3 again")
        if pixel(compositor.dump("-"), INSIDE[0], INSIDE[1]) != RED:
            raise fx.ScenarioError("the window of the first workspace is gone")

    print("workspace_swap: the digit of the workspace on screen goes back to "
          "the one before")
    return 0


if __name__ == "__main__":
    sys.exit(main())
