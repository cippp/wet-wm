#!/usr/bin/env python3
"""A workspace switch slides the screen sideways.

The windows of the workspace that comes on screen come in from the side the
workspace is on, and the ones of the workspace that goes out leave the other way.
This is the one slide that is not a window given a box by the layout but a screen
given another one: nothing about the windows changes, they are just drawn
somewhere else for 200 ms.

The workspaces are shaped so that a column can be seen moving: the first one has
two tiled windows (a master and a stack), the second has one, and one of those
fills the screen. Every window is read by the colour of its content, and the
scenario reads two points on the screen, one in each column, plus the corner the
outgoing column leaves last.

The clock is pinned, so the frames are named ones: on the frame the switch
happens the picture is still the second workspace (the incoming column is a
screen away and the outgoing one has not moved), half way through the second
workspace is gone and the first one covers all but the right edge, and at the end
it is in its tiles. With `animations = 0` the same switch lands on the frame it
happens on.

What the scenario cannot see: whether the window that left is taken out of the
scene at the end of its slide, because it ends off the screen either way — the
second run would show it only if the arrangement ever forgot a window it thinks
is hidden.

What it catches: the incoming column not slid (it is in its tiles on the first
frame), the outgoing one not slid (it is still there half way through), the two
directions swapped (the columns come from the wrong side, so the points read the
wrong colours), and the leaving window taken out of the scene on the frame the
switch happens instead of at the end (it is missing from the first frame).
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
WIN_W, WIN_H = 300, 200
DURATION = 200
# Where the clock stands when the measured switch happens
SWITCH_CLOCK = 4000
# A point in the master column, one in the stack column, and the far right corner
MASTER_X = 220
STACK_X = 500
EDGE_X = 750
LINE = HEIGHT // 2

RED = (255, 0, 0)
WHITE = (255, 255, 255)
BLUE = (0, 0, 255)
# The backdrop with nothing set: what is left where no column is
GREEN = (0, 255, 0)

BASE = """\
layout = tile
gaps = 0
border = 4
titlebar = none
placement = center
"""


def check(compositor, x, want, what):
    got = pixel(compositor.dump("-"), x, LINE)
    if any(abs(a - b) > 8 for a, b in zip(got, want)):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, LINE, got, want))


def columns(compositor):
    """The colour at the master's column and at the stack's."""
    frame = compositor.dump("-")
    return (pixel(frame, MASTER_X, LINE), pixel(frame, STACK_X, LINE))


def check_columns(compositor, what):
    """The first workspace is on screen: its two windows, in some order."""
    got = columns(compositor)
    if sorted(got) != sorted((RED, WHITE)):
        raise fx.ScenarioError("%s: the two columns are %r, not the first "
                               "workspace's red and white" % (what, got))


def check_edge(compositor, what):
    """The stack's column reaches the right edge, so nothing of the other
    workspace is drawn there any more."""
    frame = compositor.dump("-")
    stack = pixel(frame, STACK_X, LINE)
    got = pixel(frame, EDGE_X, LINE)
    if any(abs(a - b) > 8 for a, b in zip(got, stack)):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not the stack's %r"
                               % (what, EDGE_X, LINE, got, stack))


def setup(compositor):
    """Two windows on the first workspace, one on the second.

    Every step the setup's own switch takes is a slide when the animations are on,
    and the clock is pinned — so the clock is moved past each one, or the column
    the scenario looks at would still be coming in."""
    compositor.ok("animation_clock 1000")
    compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("wait_mapped 2")
    compositor.ok("animation_clock 2000")
    compositor.ok("settle")
    compositor.ok("workspace 2")
    compositor.ok("animation_clock 2100")
    compositor.ok("settle")
    compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("wait_mapped 3")
    compositor.ok("animation_clock 3000")
    compositor.ok("settle")


def slide(compositor):
    setup(compositor)
    frame = compositor.dump("-")
    if pixel(frame, MASTER_X, LINE) != BLUE or pixel(frame, STACK_X, LINE) != BLUE:
        raise fx.ScenarioError("the second workspace is not on screen: %r"
                               % ((pixel(frame, MASTER_X, LINE),
                                   pixel(frame, STACK_X, LINE)),))

    # The switch happens on this clock; the slide starts from it
    compositor.ok("animation_clock %d" % SWITCH_CLOCK)
    compositor.ok("workspace 1")
    compositor.ok("settle")

    # Progress 0: the incoming column is a screen away and the outgoing one has
    # not moved, so the picture is still the old workspace
    frame = compositor.dump("-")
    for x in (MASTER_X, STACK_X):
        got = pixel(frame, x, LINE)
        if any(abs(a - b) > 8 for a, b in zip(got, BLUE)):
            raise fx.ScenarioError("the first frame of the switch: (%d, %d) is "
                                   "%r, not the old workspace" % (x, LINE, got))

    # Half way: the incoming column is most of the way in (the slide is eased) and
    # the outgoing one has moved a screen to the right — its left edge is at 700,
    # so the far corner is still its colour and the middle of the screen is not
    compositor.ok("animation_clock %d" % (SWITCH_CLOCK + DURATION // 2))
    compositor.ok("settle")
    check_columns(compositor, "half way through the slide")
    check(compositor, EDGE_X, BLUE,
          "the outgoing workspace half way out, its left edge on the right")

    compositor.ok("animation_clock %d" % (SWITCH_CLOCK + DURATION))
    compositor.ok("settle")
    check_columns(compositor, "the end of the slide")
    # ...and at the end it is gone: the corner is the incoming stack, which
    # reaches the right edge
    check_edge(compositor, "the end of the slide, the outgoing gone")
    if compositor.ok("animate"):
        raise fx.ScenarioError("a slide is still running: %r"
                               % (compositor.ok("animate"),))


def instant(compositor):
    setup(compositor)
    compositor.ok("animation_clock %d" % SWITCH_CLOCK)
    compositor.ok("workspace 1")
    compositor.ok("settle")
    # No slide: the same frame already has the new workspace in its tiles, and
    # the one that left is not drawn anywhere — the point in the stack's column
    # is the first workspace's, not the second's
    check_columns(compositor, "the switch with `animations = 0`")
    check_edge(compositor, "the right edge with `animations = 0`")
    if compositor.ok("animate"):
        raise fx.ScenarioError("a slide with `animations = 0`: %r"
                               % (compositor.ok("animate"),))


def run(extra, body):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(BASE + extra)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        body(compositor)
    return 0


def main():
    status = run("animations = 0\nanimations[slide] = %d\n" % DURATION, slide)
    if status != 0:
        return status
    status = run("animations = 0\n", instant)
    if status != 0:
        return status
    print("workspace_slide: a switch slides the screen sideways, and with no "
          "animation it lands on the first frame")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("workspace_slide", main))
