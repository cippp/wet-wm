#!/usr/bin/env python3
"""A window sent into a workspace where the layout has slots of its own.

`send` and `sendfollow` hand a window to another workspace while the workspace
on screen stays where it is, so the window is arranged for the first time when
that workspace is shown — and that arrange happens in the middle of a slide.
The arrange slides the window from the box it had (on a workspace that is not
on screen, so the box means nothing here) to its new tile, and the screen slide
that follows used to read the node for where the window is going: the node is
back at the box it came from, so the incoming window slid to the whole tile of
the workspace it was alone on instead of its own slot. A window that covered
the master column and the stack at once — the picture is of a workspace "broken"
by a key that was supposed to look at it.

The clock is pinned, so the frames are known ones: after the slide there is a
master and two rows, and each window is in its own box:

* the one that came over is the master, because it is the newest on that
  workspace — the left half, top to bottom;
* the two that were there already are the rows on the right;
* `state` says the same boxes the pixels show, which it did not while the
  node of a sliding window was the box the window was leaving.

The second half is the same bug through `send`: the window leaves the workspace
on screen, nothing is drawn, and the workspace it went to is arranged when it is
shown. What it catches is a slide started from the node in both directions.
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

RED = (255, 0, 0)
BLUE = (0, 0, 255)
GREEN = (0, 255, 0)
MAGENTA = (255, 0, 255)
CYAN = (0, 255, 255)

DURATION = 200

# A tile of 800x600 at mfact 55% with no gaps and a 4px ring: the master is
# 440 wide, the rows on the right are 360x300, and the window inside each is
# the tile less the ring — the boxes `state` has to print
MASTER = (4, 4, 432, 592)
STACK = {(444, 4, 352, 292), (444, 304, 352, 292)}

CONFIG = """\
layout = tile
gaps = 0
border = 4
titlebar = none
animations = %d
mod = alt
bind alt+shift+j = sendfollow 1
bind alt+shift+k = send 3
""" % DURATION


def windows(compositor):
    """The `state` file's window lines, in the order it writes them."""
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        lines = file.read().splitlines()
    found = {}
    for line in lines:
        if not line.startswith("client "):
            continue
        parts = line.split()
        geom = parts[parts.index("geom") + 1]
        size = parts[parts.index("geom") + 2]
        x, y = (int(v) for v in geom.split(","))
        w, h = (int(v) for v in size.split("x"))
        title = " ".join(parts[parts.index("title") + 1:])
        found[title] = (x, y, w, h)
    return found


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def check(frame, x, y, want, what):
    got = pixel(frame, x, y)
    if any(abs(a - b) > 8 for a, b in zip(got, want)):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def settle(compositor, clock):
    compositor.ok("animation_clock %d" % clock)
    compositor.ok("settle")


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        try:
            compositor.ok("animation_clock 0")
        except fx.ScenarioError as error:
            if "no animation pass" not in str(error) and "cannot" not in str(error):
                raise
            print("send_tile: the renderer has no animation pass, the switch is "
                  "not checked")
            return 0

        compositor.ok("spawn_client %s --size 300x200 --color ff0000 --title left"
                      % CLIENT)
        compositor.ok("spawn_client %s --size 300x200 --color 0000ff --title right"
                      % CLIENT)
        compositor.ok("wait_mapped 2")
        settle(compositor, DURATION * 10)

        compositor.ok("workspace 2")
        compositor.ok("spawn_client %s --size 300x200 --color 00ff00 --title sent"
                      % CLIENT)
        compositor.ok("wait_mapped 3")
        settle(compositor, DURATION * 20)

        # Following the window: the workspace it goes to is the one on screen,
        # and it is the master of it, not the whole screen
        compositor.ok("key alt+shift+j")
        settle(compositor, DURATION * 30)
        expect(compositor.ok("workspace") == ["workspace 1"],
               "the screen did not follow the window")

        frame = compositor.dump("-")
        check(frame, 100, 100, GREEN, "the window that came over, in the master")
        check(frame, 100, HEIGHT - 100, GREEN, "the master, bottom")
        check(frame, WIDTH - 100, 100, BLUE, "the first row on the right")
        check(frame, WIDTH - 100, HEIGHT - 100, RED, "the second row on the right")

        got = windows(compositor)
        expect(got.get("sent") == MASTER,
               "state has the window that came over at %r, not %r"
               % (got.get("sent"), MASTER))
        expect({got.get("left"), got.get("right")} == STACK,
               "state has the two rows at %r, not %r"
               % ({got.get("left"), got.get("right")}, STACK))

        # Sending one away: nothing is drawn of it until the workspace it went
        # to is shown, and that is where it has to land in its slot
        compositor.ok("workspace 3")
        compositor.ok("spawn_client %s --size 300x200 --color ff00ff --title three-a"
                      % CLIENT)
        compositor.ok("spawn_client %s --size 300x200 --color 00ffff --title three-b"
                      % CLIENT)
        compositor.ok("wait_mapped 5")
        settle(compositor, DURATION * 40)

        compositor.ok("workspace 1")
        settle(compositor, DURATION * 50)
        got = windows(compositor)
        expect(got.get("right") is not None, "the window to send is not in state")
        compositor.ok("focus %d" % int([
            line.split()[1] for line in
            open(os.path.join(compositor.runtime, "wet", "state")).read()
            .splitlines()
            if line.startswith("client ") and line.endswith("title right")][0]))
        compositor.ok("key alt+shift+k")
        settle(compositor, DURATION * 60)

        expect(compositor.ok("workspace") == ["workspace 1"],
               "send moved the screen as well")

        compositor.ok("workspace 3")
        settle(compositor, DURATION * 70)
        frame = compositor.dump("-")
        # Sending a window does not make it the newest on the workspace it goes
        # to: the list is in the order the windows arrived, and this one arrived
        # before the two that were waiting there
        check(frame, 100, 100, CYAN, "the master")
        check(frame, 100, HEIGHT - 100, CYAN, "the master, bottom")
        check(frame, WIDTH - 100, 100, MAGENTA, "the first row on the right")
        check(frame, WIDTH - 100, HEIGHT - 100, BLUE,
              "the window that was sent, in the second row")

        got = windows(compositor)
        expect(got.get("three-b") == MASTER,
               "state has the master at %r, not %r"
               % (got.get("three-b"), MASTER))
        expect({got.get("right"), got.get("three-a")} == STACK,
               "state has the rows at %r, not %r"
               % ({got.get("right"), got.get("three-a")}, STACK))

    print("send_tile: a window sent into another workspace lands in its slot")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("send_tile", main))
