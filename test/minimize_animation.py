#!/usr/bin/env python3
"""A window going into its infobar cell slides there, and grows back out of it.

`minimize` takes a float off the screen and leaves a cell in the bar. What was
missing was the movement: the window vanished on one frame and the cell appeared,
with nothing to say the two were the same thing. Now the window is drawn on its
way into the cell — the box the layout gave it shrinking towards the square the
cell will occupy — and the next press on the cell starts the same walk backwards.

`animations[minimize]` is that walk's own duration, apart from `animations` and
the other kinds; 0 is the old picture, the window gone on the frame it is asked.
The clock is pinned, so the frames are named ones instead of whatever the last
command took:

* on the frame the key runs, the window is still in its own box (progress 0);
* half the duration in, it is smaller and down at the bar, on its way to the
  cell (the slide is eased, so most of the walk is behind it);
* at the end it is not drawn anywhere and `animate` reports nothing, while the
  cell and the window's own box (`state`) are what they always were;
* the icon in that cell answers the landing with a swell of `animations[minimize]`
  (nothing outside its rest square on the landing frame, something at the top of
  the pop, the plate again when it is over);
* the press on the cell starts the other walk: `animate` names it, half way the
  window is on screen in a box between the cell and its own, and at the end it
  is whole, in its box, and nothing is sliding.

With `animations = 0` both directions land on the frame they are asked on.

What it catches: no slide at all (the window is not drawn half way, or is not
reported), a slide that ends somewhere other than the cell (the half-way box is
not near the bar), a restore that does not start from the cell (nothing is
reported, or the window is whole on the press's frame), and `animations = 0`
sliding anyway.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 300, 200
DURATION = 200

BLUE = (0, 0, 255)
# The plate's colour: the one place a row of the bar starts
PLATE = (29, 32, 33)

# The bar's geometry, the same numbers `test/minimize.py` reads the cells with
ICON = 24
PADDING = ICON // 8
THICKNESS = ICON + 2 * PADDING
DOT = ICON // 3
DOT_GAP = ICON // 6
DOTS = 9 * DOT + 8 * DOT_GAP
BADGE = ICON // 2 + DOT
IDLE = ICON // 2 + DOT

BASE = """\
infobar = bottom
layout = float
placement = center
border = 0
titlebar = none
icon_size = %d
""" % ICON

MOVING = BASE + "animations = 0\nanimations[minimize] = %d\n" % DURATION
STILL = BASE + "animations = 0\n"


def taskbar_length(cells):
    """`infobar_taskbar_length()`: the row's own room, gaps and half-cells."""
    if cells == 0:
        return 0
    gap = max(2, ICON // 6)
    return ICON // 2 + cells * ICON + (cells - 1) * gap + ICON // 2


def plate_left(frame):
    y = HEIGHT - THICKNESS + 1
    for x in range(WIDTH):
        if pixel(frame, x, y) == PLATE:
            return x
    raise fx.ScenarioError("no infobar plate at the bottom: row %d is empty"
                           % y)


def cell_centre(plate):
    """The middle of the first cell: after the dots, then the half-cell gap."""
    x = plate + PADDING + DOTS + ICON // 2 + ICON // 2
    return x, HEIGHT - THICKNESS // 2


def blue_box(frame):
    """The box of the window's blue on a frame: (x, y, w, h) or None."""
    # The bar is not the window: the cell there carries a thumbnail of the
    # window, so its blue is the cell and not the window still being drawn
    left, right, top, bottom = WIDTH, -1, HEIGHT, -1
    for y in range(HEIGHT - THICKNESS):
        for x in range(WIDTH):
            if pixel(frame, x, y) != BLUE:
                continue
            left = min(left, x)
            right = max(right, x)
            top = min(top, y)
            bottom = max(bottom, y)
    if right < left or bottom < top:
        return None
    return left, top, right - left + 1, bottom - top + 1


def box_near(box, want, tolerance, what):
    if box is None:
        raise fx.ScenarioError("%s: nothing drawn" % what)
    for got, expected in zip(box, want):
        if abs(got - expected) > tolerance:
            raise fx.ScenarioError("%s: %r, not %r" % (what, box, want))


def sliding(compositor):
    return [line for line in compositor.ok("animate")
            if line.startswith("sliding ")]


def state_box(compositor, client):
    with open(os.path.join(compositor.runtime, "wet", "state")) as file:
        for line in file:
            if not line.startswith("client "):
                continue
            fields = line.split()
            if int(fields[1]) != client:
                continue
            at = fields.index("geom")
            x, y = fields[at + 1].split(",")
            width, height = fields[at + 2].split("x")
            return int(x), int(y), int(width), int(height)
    raise fx.ScenarioError("client %d is not in the state" % client)


def minimize_and_restore(compositor):
    """The two walks, read at their frames on a pinned clock."""
    compositor.ok("animation_clock 1000")
    compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("wait_mapped 1")
    compositor.ok("settle")
    compositor.ok("focus 1")
    box = state_box(compositor, 1)
    if box[2:] != (WIN_W, WIN_H):
        raise fx.ScenarioError("the float's box is %r, not the size it asked "
                               "for" % (box,))

    # The minimize starts on this clock: progress 0 is still the window's box
    compositor.ok("animation_clock 5000")
    compositor.ok("key super+n")
    compositor.ok("settle")
    frame = compositor.dump("-")
    box_near(blue_box(frame), box, 1,
             "the window on the frame it is minimized")
    if not sliding(compositor):
        raise fx.ScenarioError("minimize started no slide: %r"
                               % (compositor.ok("animate"),))

    # Half way: small, and down at the bar, on its way to the cell
    compositor.ok("animation_clock %d" % (5000 + DURATION // 2))
    compositor.ok("settle")
    half = blue_box(compositor.dump("-"))
    if half is None:
        raise fx.ScenarioError("the window is not drawn half way into the cell")
    x, y, width, height = half
    if width * height >= WIN_W * WIN_H // 4:
        raise fx.ScenarioError("the window is still %dx%d half way into the "
                               "cell" % (width, height))
    if x <= box[0] or y <= box[1]:
        raise fx.ScenarioError("the window half way is at %r, not on its way "
                               "to the bar" % (half,))
    if y + height < (box[1] + box[3] + HEIGHT) // 2:
        raise fx.ScenarioError("the window half way stops at %d, not down "
                               "towards the bar" % (y + height,))

    # The end: not drawn, nothing sliding, and the box the window keeps
    compositor.ok("animation_clock %d" % (5000 + DURATION))
    compositor.ok("settle")
    frame = compositor.dump("-")
    if blue_box(frame) is not None:
        raise fx.ScenarioError("the window is still drawn at the end of the "
                               "slide: %r" % (blue_box(frame),))
    if sliding(compositor):
        raise fx.ScenarioError("the minimize slide outlived its duration: %r"
                               % (compositor.ok("animate"),))
    if state_box(compositor, 1) != box:
        raise fx.ScenarioError("minimizing moved the window's own box")

    # The cell's icon answers the landing: nothing outside its rest square on
    # the frame it lands, something on the frame the pop is at its top, and the
    # plate again when the pop is over
    plate = plate_left(frame)
    centre = cell_centre(plate)
    side = (centre[0] - ICON // 2 - 2, centre[1])
    if pixel(frame, *side) != PLATE:
        raise fx.ScenarioError("the cell is popped before the window lands: "
                               "%s at %s" % (pixel(frame, *side), side))

    compositor.ok("animation_clock %d" % (5000 + DURATION + DURATION // 2))
    compositor.ok("settle")
    if pixel(compositor.dump("-"), *side) == PLATE:
        raise fx.ScenarioError("the cell did not pop when the window landed")

    compositor.ok("animation_clock %d" % (5000 + 2 * DURATION))
    compositor.ok("settle")
    if pixel(compositor.dump("-"), *side) != PLATE:
        raise fx.ScenarioError("the cell's pop did not settle back")

    # The cell brings it back, and the walk starts on the press's frame
    centre = cell_centre(plate_left(frame))
    compositor.ok("animation_clock 6000")
    compositor.ok("pointer_motion %d %d" % centre)
    compositor.ok("pointer_press %d %d left" % centre)
    compositor.ok("settle")
    if not sliding(compositor):
        raise fx.ScenarioError("the press on the cell started no slide: %r"
                               % (compositor.ok("animate"),))

    # Half way out: on screen, smaller than its box and larger than the cell
    compositor.ok("animation_clock %d" % (6000 + DURATION // 2))
    compositor.ok("settle")
    half = blue_box(compositor.dump("-"))
    if half is None:
        raise fx.ScenarioError("the window is not drawn half way out of the "
                               "cell")
    x, y, width, height = half
    if not (ICON < width < WIN_W and ICON < height < WIN_H):
        raise fx.ScenarioError("the window half way out is %dx%d, not between "
                               "the cell and its box" % (width, height))

    # The end: whole, in its box, nothing sliding
    compositor.ok("animation_clock %d" % (6000 + DURATION))
    compositor.ok("settle")
    box_near(blue_box(compositor.dump("-")), box, 1,
             "the window at the end of the restore")
    if sliding(compositor):
        raise fx.ScenarioError("the restore slide outlived its duration: %r"
                               % (compositor.ok("animate"),))
    if state_box(compositor, 1) != box:
        raise fx.ScenarioError("the window came back in another box")


def instant(compositor):
    """`animations = 0`: both directions land on the frame they are asked."""
    compositor.ok("animation_clock 1000")
    compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("wait_mapped 1")
    compositor.ok("settle")
    compositor.ok("focus 1")
    box = state_box(compositor, 1)

    compositor.ok("key super+n")
    compositor.ok("settle")
    frame = compositor.dump("-")
    if blue_box(frame) is not None:
        raise fx.ScenarioError("a window with no minimize animation is still "
                               "drawn: %r" % (blue_box(frame),))
    if sliding(compositor):
        raise fx.ScenarioError("`animations = 0` slid: %r"
                               % (compositor.ok("animate"),))

    centre = cell_centre(plate_left(frame))
    compositor.ok("pointer_motion %d %d" % centre)
    compositor.ok("pointer_press %d %d left" % centre)
    compositor.ok("settle")
    box_near(blue_box(compositor.dump("-")), box, 1,
             "the window with no restore animation")
    if sliding(compositor):
        raise fx.ScenarioError("`animations = 0` slid on the way back: %r"
                               % (compositor.ok("animate"),))


def run(extra, body):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(extra)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        body(compositor)
    return 0


def main():
    if run(MOVING, minimize_and_restore) != 0:
        return 1
    if run(STILL, instant) != 0:
        return 1
    print("minimize_animation: a window slides into its cell and grows back "
          "out of it, and 0 is the instant picture")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("minimize_animation", main))
