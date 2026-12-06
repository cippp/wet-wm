#!/usr/bin/env python3
"""The vignette is a picture over the screen, not a thing under the pointer.

A scene rect is a hit-test target by default, and the vignette is the one rect
that covers every pixel of an output: left as a target, the point under the
pointer is the vignette at every point on the screen, so no window gets hover or
a click. It only shows up after the vignette is raised above the windows — which
is what `arrange()` does at its end — so the bug looked like "after a workspace
switch the cursor is not seen by the window until another window opens or
closes" (the map or the close runs `restack()`, which put the window back over
the rect).

The two halves of the fix are both in this scenario:

* the point under the pointer still names the window, and a click still moves
  the focus, after switching workspaces away and back — the pass that raises the
  rect is the one a workspace switch runs;
* the rect is still drawn over the windows: the corner of a red window is dark
  (the falloff at full strength) while its centre is the window's red.

Without the fix the first check reads `pointer 0` and the click leaves the focus
where it was; with only the pointer half the second check reads pure red at the
corner, which is the state where the effect is under the window and invisible.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
RED = (255, 0, 0)
GREEN = (0, 255, 0)
# The fixture paints one colour per window, and the tiling decides which one is
# in the master tile: the sample follows the box, so it needs the id's colour
COLOURS = {1: RED, 2: GREEN}
STRENGTH = 0.8

BASE = """\
layout = tile
gaps = 0
border = 0
titlebar = none
background = #000000
vignette = %g 0.25 1.0
""" % STRENGTH


def focused(compositor):
    # `focused <id>` before the OK, like `outputs`
    lines = compositor.channel.command("focused")
    return int(lines[0].split()[1])


def pointer(compositor, x, y):
    # `OK pointer <client> surface <0|1> layer <id>`
    line = compositor.channel.line("pointer %d %d" % (x, y))
    if not line.startswith("OK pointer "):
        raise fx.ScenarioError("the channel refused the pointer: %s" % line)
    return int(line.split()[2])


def boxes(compositor):
    """Where the windows are, read from the state file: the tiling decides, so a
    scenario that guessed a point would click the wrong window."""
    out = {}
    with open(os.path.join(compositor.runtime, "wet", "state")) as file:
        for line in file:
            if not line.startswith("client "):
                continue
            parts = line.split()
            geom = parts[parts.index("geom") + 1]
            size = parts[parts.index("geom") + 2]
            x, y = (int(v) for v in geom.split(","))
            width, height = (int(v) for v in size.split("x"))
            out[int(parts[1])] = (x, y, width, height)
    return out


def centre(box):
    x, y, width, height = box
    return x + width // 2, y + height // 2


def check(compositor):
    # The pass a workspace switch runs: arrange() and the raise at its end
    compositor.ok("workspace 2")
    compositor.ok("settle")
    compositor.ok("workspace 1")
    compositor.ok("settle")

    where = boxes(compositor)
    for cid, box in sorted(where.items()):
        x, y = centre(box)
        if pointer(compositor, x, y) != cid:
            raise fx.ScenarioError(
                "the point %d,%d is over window %d and the channel says %d: "
                "the vignette is taking the hit-test"
                % (x, y, cid, pointer(compositor, x, y)))

    # A click on the window that does not have the focus still moves it
    other = 1 if focused(compositor) != 1 else 2
    compositor.ok("focus %d" % other)
    if focused(compositor) != other:
        raise fx.ScenarioError("the fixture did not move the focus to window %d"
                               % other)
    x, y = centre(where[1])
    compositor.ok("pointer_press %d %d left" % (x, y))
    compositor.ok("pointer_release left")
    if focused(compositor) != 1:
        raise fx.ScenarioError("a click on window 1 left the focus on %d: the "
                               "vignette took the click" % focused(compositor))

    # Drawn over the windows all the same: at the screen's corner the falloff
    # is at full strength, at its middle it is untouched. The frame is taken
    # straight after the click, because the click is a restack and `settle`
    # would run an arrange() that raises the rect anyway — the point is that a
    # restack alone leaves it on top too
    frame = compositor.dump("-")
    inside = [(cid, box) for cid, box in boxes(compositor).items()
              if box[0] <= 2 and box[1] <= 2]
    if not inside:
        raise fx.ScenarioError("no window in the top-left tile to sample")
    cid, (x, y, _, _) = inside[0]
    colour = COLOURS[cid]
    want_corner = tuple(int(channel * (1.0 - STRENGTH) + 0.5)
                        for channel in colour)
    check_pixel(frame, x + 4, y + 4, "the corner of the window",
                want=want_corner)
    check_pixel(frame, WIDTH // 2, HEIGHT // 2,
                "the middle of the screen (inside a window)", want=colour)
    if pixel(frame, x + 4, y + 4) == colour:
        raise fx.ScenarioError("the corner is the window's own colour: the "
                               "vignette is under it and the effect is "
                               "invisible")


def main():
    directory = tempfile.mkdtemp()
    os.environ["WET_CONFIG"] = os.path.join(directory, "config")
    with open(os.environ["WET_CONFIG"], "w") as file:
        file.write(BASE)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for colour in ("ff0000", "00ff00"):
            compositor.spawn_client("%s --size 300x200 --color %s"
                                    % (CLIENT, colour))
        compositor.ok("settle")
        check(compositor)

    print("vignette_pointer: drawn over the windows, and the pointer goes "
          "through it to them")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("vignette_pointer", main))
