#!/usr/bin/env python3
"""A window comes back to its box, not to the corner the slide left it at.

A workspace switch slides the windows of both workspaces sideways. For a window
the layout places, that is only a picture: the next arrange() hands it a tile and
the tile is the answer. A window the layout does not place — a float, a maximized
one, a fullscreen one, every window of a floating layout — has no such answer,
and the box it has while it is off screen is the last frame of its slide: one
screen to the side of where it was. Coming back, it slides in from there, to
there, and settles one screen outside its own workspace — a window that is still
in `state`, still has the focus when the workspace comes back, and is not drawn
anywhere.

The scenario floats a window, notes its box, leaves the workspace, comes back,
and asks two things: the box `state` prints while the window is off screen (the
slide must not be the record of where a window is), and the picture once the
slide is over (the window is drawn where it was noted). Then the same window goes
fullscreen, which is the other way to be placed by nobody, and does the round
again.

What it catches: `client_animation_stop()` leaving the group at the corner the
window slid to. The box it slid from is the only record there is for a window the
layout does not place, and without it the window comes back nowhere.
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

RED = (255, 0, 0)

GAPS = 8

CONFIG = """\
layout = tile
gaps = %d
border = 0
titlebar = none
placement = center
animations = %d
bind ctrl+shift+e = fullscreen
""" % (GAPS, DURATION)

# placement = center with no border and no title bar: the window's corner is the
# middle of the screen minus half of it
CENTERED = ((WIDTH - WIN_W) // 2, (HEIGHT - WIN_H) // 2)


def expect(condition, message):
    if not condition:
        raise SystemExit("workspace_return: " + message)


def client_line(compositor):
    with open(os.path.join(compositor.runtime, "wet", "state")) as file:
        lines = [line for line in file.read().splitlines()
                 if line.startswith("client ")]
    expect(len(lines) == 1, "the state has %d windows: %s"
           % (len(lines), lines))
    return lines[0]


def client_boxes(compositor):
    """Every window's `geom`, by id."""
    with open(os.path.join(compositor.runtime, "wet", "state")) as file:
        lines = [line for line in file.read().splitlines()
                 if line.startswith("client ")]
    return {int(line.split()[1]): box(line) for line in lines}


def box(line):
    fields = line.split()
    at = fields.index("geom")
    x, y = fields[at + 1].split(",")
    width, height = fields[at + 2].split("x")
    return int(x), int(y), int(width), int(height)


def walk(compositor, ms):
    """Move the pinned clock and let a frame walk the slides to it.

    A pinned clock does not tick by itself, so a slide that is never drawn is a
    window still standing where its first frame put it. `dump` is the frame.
    """
    compositor.ok("animation_clock %d" % ms)
    compositor.ok("settle")
    compositor.dump("-")
    # `state` is written when an arrangement starts, so a slide that has just
    # finished is not in the file until something arranges: the same gaps are
    # the arrangement, and this is the write
    compositor.ok("gaps %d" % GAPS)
    compositor.ok("settle")


def round_trip(compositor, clock, what, expected):
    """Leave the workspace, let the slide finish, come back, let it finish."""
    compositor.ok("animation_clock %d" % clock)
    compositor.ok("workspace 2")
    # A frame in the middle of the slide, because a real session draws one: the
    # window being drawn half way out is what a dropped frame after it leaves
    # behind, and one frame that jumps from the start to the end never puts the
    # window on the road at all
    walk(compositor, clock + DURATION // 2)
    walk(compositor, clock + DURATION)
    # While it is off screen the box is still its own: this is what the next
    # switch reads, and a box a screen to the side is a window that is not
    # where it thinks it is
    line = client_line(compositor)
    if box(line) != expected:
        raise SystemExit("workspace_return: %s: off screen, the state says %r, "
                         "not %r" % (what, box(line), expected))
    compositor.ok("workspace 1")
    walk(compositor, clock + DURATION + DURATION // 2)
    walk(compositor, clock + 2 * DURATION)
    return box(client_line(compositor))


def drawn(compositor, x, y, what):
    """The window's colour at a point inside it, not the backdrop."""
    got = pixel(compositor.dump("-"), x, y)
    if any(abs(a - b) > 8 for a, b in zip(got, RED)):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not the window"
                               % (what, x, y, got))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # The clock is pinned throughout, so every slide is advanced by hand:
        # a pinned clock does not walk, and a frame that is never due is a
        # window still drawn where it started
        compositor.ok("animation_clock 0")
        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        walk(compositor, DURATION)
        compositor.ok("key f")
        walk(compositor, 2 * DURATION)
        float_box = box(client_line(compositor))
        expect(float_box == CENTERED + (WIN_W, WIN_H),
               "the float is %r, not the middle of the screen" % (float_box,))
        drawn(compositor, CENTERED[0] + 10, CENTERED[1] + 10, "the float")

        returned = round_trip(compositor, 1000, "float", float_box)
        expect(returned == float_box,
               "the float came back as %r, and it left at %r"
               % (returned, float_box))
        drawn(compositor, CENTERED[0] + 10, CENTERED[1] + 10,
              "the float after the round trip")

        # Fullscreen is the other way of being placed by nobody: the state's
        # box, not the layout's
        compositor.ok("animation_clock %d" % 2000)
        compositor.ok("key ctrl+shift+e")
        walk(compositor, 2000 + DURATION)
        full_box = box(client_line(compositor))
        expect(full_box == (0, 0, WIDTH, HEIGHT),
               "the fullscreen window is %r, not the screen" % (full_box,))
        drawn(compositor, WIDTH // 2, HEIGHT // 2, "fullscreen")

        returned = round_trip(compositor, 3000, "fullscreen", full_box)
        expect(returned == (0, 0, WIDTH, HEIGHT),
               "the fullscreen window came back as %r, not the screen"
               % (returned,))
        drawn(compositor, WIDTH // 2, HEIGHT // 2,
              "the fullscreen window after the round trip")

        # The same record read for every window at once: out of fullscreen, and
        # with a tiled window beside the float, a workspace that is not on
        # screen leaves every box where it was. This is the file a person reads
        # to find a window, and a screen's width of offset in it is a window
        # that cannot be found
        compositor.ok("animation_clock %d" % 5000)
        compositor.ok("key ctrl+shift+e")
        walk(compositor, 5000 + DURATION)
        compositor.ok("spawn_client %s --size %dx%d --color 00ff00"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        walk(compositor, 5000 + 2 * DURATION)
        here = client_boxes(compositor)
        expect(len(here) == 2, "the state has %d windows: %r"
               % (len(here), here))
        expect(len(set(here.values())) == 2,
               "the two windows are in the same box: %r" % (here,))

        compositor.ok("animation_clock %d" % 6000)
        compositor.ok("workspace 2")
        walk(compositor, 6000 + DURATION // 2)
        walk(compositor, 6000 + DURATION)
        hidden = client_boxes(compositor)
        expect(hidden == here,
               "off screen the windows are %r, not where they were (%r)"
               % (hidden, here))

        compositor.ok("workspace 1")
        walk(compositor, 6000 + DURATION + DURATION // 2)
        walk(compositor, 6000 + 2 * DURATION)
        expect(client_boxes(compositor) == here,
               "back on screen the windows are %r, not where they were (%r)"
               % (client_boxes(compositor), here))

    print("workspace_return: a float and a fullscreen window come back to their "
          "own box after a workspace round trip")


main()
