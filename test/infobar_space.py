#!/usr/bin/env python3
"""The infobar's room: `infobar_space = 1` and the area the tiling gets.

The bars overlay the tiling, which is the answer for a plate that can come and go.
A standing infobar can be asked to reserve itself instead: `infobar_space = 1`
takes the plate's thickness (`icon_size` plus padding, 30 px here) off the edge it
is on, so a tiled window stops beside it. The plate is still drawn from the
output's box, so it still reaches the screen's edge; what moves is where the
tiling stops.

Four runs, each a tiled window on a black backdrop with the plate's row read
beside the plate (the plate is centred and 110 px long, so x=100 is its row and
not its pixels):

* `infobar = bottom`, `infobar_space = 1`: `state` has the window at `0,0
  800x570`, the row beside the plate is the backdrop at y=585, and y=560 is the
  window;
* `infobar_space = 0`: the same file without the line — `0,0 800x600` and the
  window colour beside the plate, which is the behaviour the bars have always
  had;
* `infobar = top`, `infobar_space = 1`: the plate at the other edge takes the
  same 30 px off the top — `0,30 800x570`, the backdrop at y=15 and the window
  at y=45;
* `infobar = bottom 6`, `infobar_space = 1`: a bar with a strip comes and goes,
  and a tiling that moved with the pointer is not an option, so it reserves
  nothing — `0,0 800x600` again.

The last run is the decision, not a bug: the space is the plate's to reserve only
while the plate stands on the screen.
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
ICON = 24
PADDING = ICON // 8
THICKNESS = ICON + 2 * PADDING

RED = (255, 0, 0)
BACKGROUND = (0, 0, 0)

BASE = """\
layout = tile
gaps = 0
out_gaps = 0
border = 0
titlebar = none
animations = 0
background = #000000
mod = alt
"""


def write_config(directory, lines):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("".join(line + "\n" for line in lines))
    return path


def client_box(compositor):
    """The window's `geom` from the state file: (x, y, width, height)."""
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        for line in file.read().splitlines():
            if not line.startswith("client "):
                continue
            parts = line.split()
            geom = parts[parts.index("geom") + 1]
            size = parts[parts.index("geom") + 2]
            x, y = (int(value) for value in geom.split(","))
            width, height = (int(value) for value in size.split("x"))
            return x, y, width, height
    raise fx.ScenarioError("no client in the state file")


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def run(directory, lines, what, box, beside, above):
    """One compositor with one tiled window: where it is and what is beside the
    plate at `beside` (should be `BACKGROUND` when it reserves, the window when
    it does not) and at `above` (inside the window either way)."""
    os.environ["WET_CONFIG"] = write_config(directory, lines)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        expect(client_box(compositor) == box,
               "%s: the window is at %r, not %r"
               % (what, client_box(compositor), box))
        frame = compositor.dump("-")
        expect(pixel(frame, *above) == RED,
               "%s: (%d, %d) is %r, not the window"
               % (what, above[0], above[1], pixel(frame, *above)))
        expect(pixel(frame, *beside) == BACKGROUND,
               "%s: (%d, %d) is %r, not the backdrop: the plate is not "
               "reserving its row"
               % (what, beside[0], beside[1], pixel(frame, *beside)))


def main():
    directory = tempfile.mkdtemp()

    run(directory, (BASE + "infobar = bottom\ninfobar_space = 1\n").splitlines(),
        "a bottom plate that reserves", (0, 0, WIDTH, HEIGHT - THICKNESS),
        (100, HEIGHT - THICKNESS // 2), (100, HEIGHT - THICKNESS - 20))

    # The same file without the line: the bar overlays the tiling, which is what
    # every bar did before this key
    write_config(directory, (BASE + "infobar = bottom\n").splitlines())
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        expect(client_box(compositor) == (0, 0, WIDTH, HEIGHT),
               "without `infobar_space` the window is at %r, not the whole "
               "screen" % (client_box(compositor),))
        frame = compositor.dump("-")
        expect(pixel(frame, 100, HEIGHT - THICKNESS // 2) == RED,
               "without `infobar_space` the row beside the plate is not the "
               "window")

        # The line arriving on a reload: the plate takes the row from then on,
        # without the window being moved by anything else
        write_config(directory,
                     (BASE + "infobar = bottom\ninfobar_space = 1\n")
                     .splitlines())
        compositor.ok("reload")
        compositor.ok("settle")
        expect(client_box(compositor) == (0, 0, WIDTH, HEIGHT - THICKNESS),
               "after a reload with `infobar_space` the window is at %r, not "
               "above the plate" % (client_box(compositor),))

        # ...and leaving again: the tiling gets the row back
        write_config(directory, (BASE + "infobar = bottom\n").splitlines())
        compositor.ok("reload")
        compositor.ok("settle")
        expect(client_box(compositor) == (0, 0, WIDTH, HEIGHT),
               "after a reload without `infobar_space` the window is still at "
               "%r" % (client_box(compositor),))

    run(directory, (BASE + "infobar = top\ninfobar_space = 1\n").splitlines(),
        "a top plate that reserves", (0, THICKNESS, WIDTH, HEIGHT - THICKNESS),
        (100, THICKNESS // 2), (100, THICKNESS + 20))

    # A bar with a strip comes and goes, so it reserves nothing: the space is
    # the plate's only while it stands on the screen
    os.environ["WET_CONFIG"] = write_config(
        directory,
        (BASE + "infobar = bottom 6\ninfobar_space = 1\n").splitlines())
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        expect(client_box(compositor) == (0, 0, WIDTH, HEIGHT),
               "an autohide bar reserved its row: the window is at %r"
               % (client_box(compositor),))

    print("infobar_space: a standing plate takes its thickness off the tiling, "
          "on either edge, and a bar with a strip reserves nothing")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("infobar_space", main))
