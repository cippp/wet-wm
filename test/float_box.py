#!/usr/bin/env python3
"""A float has a box of its own, and it is the same one every time.

A window that leaves the layout has been stretched to its tile: the box the
layout gave it is the layout's answer, not the window's, and a float that kept it
would be a window two thirds of the screen wide at the tile's corner. So the
first time it floats it gets the size it asked for at map, placed on its screen
once. From then on the box is its own — the one a person moved, resized or
snapped — and going back into the tiling and out again is the same window in the
same place, not a window that jumps to the middle of the screen every round.

Three properties, each of which is a way this goes wrong:

* the first float is the size the window asked for, not the tile's;
* a float that was moved comes back where it was moved to;
* and it does that after the layout changed underneath it, so the kept box is a
  record and not a recomputation that happens to agree.

What it catches: `toggle_floating()` keeping the geometry (dwl's togglefloating,
which these lines replace), the box being recomputed on every exit from the
layout, and the record not being taken while the window floats — `move` and a
resize go through `client_set_position()` and `client_set_size()`, which is where
`client_keep_float_box()` hangs.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 300, 200
BORDER = 2

# No bar: this is about the box, and the bar's height is the font's
CONFIG = """\
layout = tile
gaps = 8
border = %d
titlebar = none
placement = center
""" % BORDER

# The node `state` prints is the surface's corner: placement centers the window
# inside the screen and puts the border outside it, so the corner is the border
# past the middle
CENTERED = ((WIDTH - WIN_W) // 2 + BORDER, (HEIGHT - WIN_H) // 2 + BORDER)


def expect(condition, message):
    if not condition:
        raise SystemExit("float_box: " + message)


def client_line(compositor):
    """The one window's record in `state`."""
    with open(os.path.join(compositor.runtime, "wet", "state")) as file:
        lines = [line for line in file.read().splitlines()
                 if line.startswith("client ")]
    expect(len(lines) == 1, "the state has %d windows: %s"
           % (len(lines), lines))
    return lines[0]


def box(line):
    """`geom x,y WxH` of a client line, as numbers."""
    fields = line.split()
    at = fields.index("geom")
    x, y = fields[at + 1].split(",")
    width, height = fields[at + 2].split("x")
    return int(x), int(y), int(width), int(height)


def wanted(line):
    width, height = line.split()[line.split().index("wanted") + 1].split("x")
    return int(width), int(height)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff0000"
                                % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")

        # In the layout the window is stretched, and the two numbers say so
        line = client_line(compositor)
        expect(wanted(line) == (WIN_W, WIN_H),
               "the size the window asked for: %r" % line)
        expect(box(line)[2:] != (WIN_W, WIN_H),
               "the layout did not stretch the window, so the tile's box and "
               "its own are the same and this scenario says nothing: %r" % line)

        # Out of the layout: the size it asked for, placed once by the config's
        # `placement` — the tile's box is not what a float is
        compositor.ok("key f")
        compositor.ok("settle")
        line = client_line(compositor)
        expect(box(line) == CENTERED + (WIN_W, WIN_H),
               "the first float is %r, and its own size in the middle of the "
               "screen is %r" % (box(line), CENTERED + (WIN_W, WIN_H)))

        # Moved while it floats, which is what a person does with one. `state`
        # is written when a layout change starts, so the move is not in the file
        # until the next arrange writes one — the round trip below is that write
        compositor.ok("move 1 60 70")
        compositor.ok("settle")

        # The layout changes underneath it — a bigger gap is a different tile —
        # and the round through it gives back the box that was left, not the new
        # tile and not a fresh centering
        compositor.ok("gaps 40")
        compositor.ok("key f")
        compositor.ok("settle")
        compositor.ok("key f")
        compositor.ok("settle")
        line = client_line(compositor)
        expect(" float " in line, "the window is back in the layout: %r" % line)
        expect(box(line) == (60, 70, WIN_W, WIN_H),
               "the float came back as %r, not where it was left (%r)"
               % (box(line), (60, 70, WIN_W, WIN_H)))

    print("float_box: the first float is the window's own size, and a box that "
          "was moved comes back after a round through the layout")


main()
