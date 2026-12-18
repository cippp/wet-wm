#!/usr/bin/env python3
"""A resize wobbles only the edge that moves, like KWin's resizeWobble.

`warp` puts a spring model on a window a drag bends (`wlr/types/fx/warp.h`).
A move drags the whole window; a resize changes one or more of its edges. KWin's
wobbly windows pin every edge at the start of a resize and unpin an edge once
the frame geometry has moved it, so only the side the pointer pulls trails and
the other sides stay straight. This is the same rule here: wet compares the
buffer box with the box the press started from, pins every edge that has not
moved (`wlr_fx_warp_set_pinned_edges()`) and lets the moved edge wobble.

The clock is pinned, so the motion frame is a known one:

* dragging the right edge 80 px right draws the right side trailing behind the
  new box (its blue stops short of the new right edge), while the left, top and
  bottom sides are still the box's own lines;
* the springs take the edge to the new box and past it, and it settles exactly
  on the new box;
* dragging the left edge 60 px right moves the left side over the old picture
  and leaves the right side exactly where it was;
* `warp = 0` leaves the resized window as its box on every frame.

What it catches: no model on a resize (the window is its new box at once), a
model that lets every edge swing (the fixed side moves), a resize that snaps
the grid to the new box instead of letting it trail, and an effect that runs
at `0`.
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
BLUE = (0, 0, 255)
AMPLITUDE = 24

BASE = """\
layout = float
placement = center
border = 0
titlebar = none
radius = 0
shadow = 0
background = #00ff00
animations = 0
"""

WOBBLY = BASE + "warp = %d\n" % AMPLITUDE
STILL = BASE + "warp = 0\n"
NO_RESIZE = BASE + "warp = %d\nwarp_resize_wobble = 0\n" % AMPLITUDE


def blue_box(frame):
    """The box of the window's blue on a frame: (x, y, w, h) or None."""
    left, right, top, bottom = WIDTH, -1, HEIGHT, -1
    for y in range(HEIGHT):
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


def grown(compositor, ms):
    """Advance the pinned clock and let the frames run."""
    compositor.ok("animation_clock %d" % ms)
    compositor.ok("settle")


def open_window(compositor):
    compositor.ok("animation_clock 1000")
    compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("wait_mapped 1")
    compositor.ok("settle")
    compositor.ok("focus 1")
    box = blue_box(compositor.dump("-"))
    if box is None or box[2:] != (WIN_W, WIN_H):
        raise fx.ScenarioError("the float draws %r, not the %dx%d box it asked "
                               "for" % (box, WIN_W, WIN_H))
    return box


def resize(compositor, x, y, dx, dy, button, mod=" super"):
    compositor.ok("pointer_press %d %d %s%s" % (x, y, button, mod))
    compositor.ok("pointer_motion %d %d" % (x + dx, y + dy))
    compositor.ok("settle")


def outside(box, frame):
    """How many pixels outside `box` are not the backdrop."""
    count = 0
    for y in range(HEIGHT):
        for x in range(WIDTH):
            if box[0] <= x < box[0] + box[2] and box[1] <= y < box[1] + box[3]:
                continue
            if pixel(frame, x, y) != (0, 255, 0):
                count += 1
    return count


def settle_on(compositor, want, what, ms=1000):
    """Let the springs settle without drawing the frame whole: the committed
    buffer is read with `peek`, so a damage that misses the deformed shape is
    seen as pixels the frame the scene repainted left behind."""
    for _ in range(100):
        ms += 16
        grown(compositor, ms)
    peeked = os.path.join(tempfile.mkdtemp(), "peek.ppm")
    compositor.ok("peek - %s" % peeked)
    frame = fx.read_ppm(peeked)
    box = blue_box(frame)
    if box != want:
        raise fx.ScenarioError("%s: the window settled at %r, not %r"
                               % (what, box, want))
    left = outside(want, frame)
    if left:
        raise fx.ScenarioError(
            "%s: %d pixels outside the box are not the backdrop: the damage "
            "left the shape behind" % (what, left))


def right_edge(compositor):
    box = open_window(compositor)
    want = (box[0], box[1], box[2] + 80, box[3])
    new_right = box[0] + want[2]
    resize(compositor, box[0] + box[2] - 2, box[1] + box[3] // 2, 80, 0,
           "right")
    drawn = blue_box(compositor.dump("-"))
    if drawn is None:
        raise fx.ScenarioError("the window is not drawn while resized")
    print("warp_resize: right edge grows to %r and draws %r" % (want, drawn))
    # The left, top and bottom sides are pinned: still the box's own lines
    if drawn[0] != box[0] or drawn[1] != box[1] or drawn[3] != box[3]:
        raise fx.ScenarioError("the fixed sides moved: %r, the box was %r"
                               % (drawn, box))
    # The right edge trails behind the new box: the grabbed point follows the
    # pointer, the rest of the edge is pulled after it
    drawn_right = drawn[0] + drawn[2]
    if drawn_right >= new_right - 8:
        raise fx.ScenarioError("the right edge snapped to the pointer: blue "
                               "ends at %d, the new box at %d"
                               % (drawn_right, new_right))
    if drawn_right <= box[0] + box[2] + 8:
        raise fx.ScenarioError("the right edge did not follow the pointer: "
                               "blue ends at %d, the old box at %d"
                               % (drawn_right, box[0] + box[2]))

    # The springs pull it past the new box and back; release lets them settle
    grown(compositor, 1030)
    mid = blue_box(compositor.dump("-"))
    if mid == want:
        raise fx.ScenarioError("the edge was already its box 30 ms in")
    compositor.ok("pointer_release right")
    compositor.ok("settle")
    settle_on(compositor, want, "right edge", 1030)


def left_edge(compositor):
    box = open_window(compositor)
    old_right = box[0] + box[2]
    want = (box[0] + 60, box[1], box[2] - 60, box[3])
    resize(compositor, box[0] + 2, box[1] + box[3] // 2, 60, 0, "right")
    drawn = blue_box(compositor.dump("-"))
    if drawn is None:
        raise fx.ScenarioError("the window is not drawn while resized")
    print("warp_resize: left edge shrinks to %r and draws %r" % (want, drawn))
    if drawn[0] + drawn[2] != old_right:
        raise fx.ScenarioError("the fixed right edge moved: blue ends at %d, "
                               "the old box at %d"
                               % (drawn[0] + drawn[2], old_right))
    if drawn[1] != box[1] or drawn[3] != box[3]:
        raise fx.ScenarioError("the fixed top or bottom moved: %r, the box was "
                               "%r" % (drawn, box))
    if drawn[0] >= want[0] - 4:
        raise fx.ScenarioError("the left edge snapped to the pointer: blue "
                               "starts at %d, the new box at %d"
                               % (drawn[0], want[0]))
    compositor.ok("pointer_release right")
    compositor.ok("settle")
    settle_on(compositor, want, "left edge")


def still(compositor):
    box = open_window(compositor)
    want = (box[0], box[1], box[2] + 80, box[3])
    resize(compositor, box[0] + box[2] - 2, box[1] + box[3] // 2, 80, 0,
           "right")
    drawn = blue_box(compositor.dump("-"))
    if drawn != want:
        raise fx.ScenarioError("`warp = 0` drew %r for the %r box"
                               % (drawn, want))
    grown(compositor, 1100)
    if blue_box(compositor.dump("-")) != want:
        raise fx.ScenarioError("`warp = 0` moved the window on a later frame")
    compositor.ok("pointer_release right")
    compositor.ok("settle")


def resize_off(compositor):
    box = open_window(compositor)
    want = (box[0], box[1], box[2] + 80, box[3])
    resize(compositor, box[0] + box[2] - 2, box[1] + box[3] // 2, 80, 0,
           "right")
    drawn = blue_box(compositor.dump("-"))
    if drawn != want:
        raise fx.ScenarioError("`warp_resize_wobble = 0` drew %r for the %r box"
                               % (drawn, want))
    grown(compositor, 1100)
    if blue_box(compositor.dump("-")) != want:
        raise fx.ScenarioError("`warp_resize_wobble = 0` moved the resized "
                               "window on a later frame")
    compositor.ok("pointer_release right")
    compositor.ok("settle")


def run(extra, body, renderer=None):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(extra)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer=renderer) as compositor:
        if renderer is not None:
            with open(compositor.log_path, errors="replace") as file:
                log = file.read()
            if "Loading WLR_RENDERER option: %s" % renderer not in log:
                print("warp_resize: skipped the %s run, this compositor did not "
                      "open that renderer on this machine" % renderer)
                return 0
        body(compositor)
    return 0


def main():
    if run(WOBBLY, right_edge) != 0:
        return 1
    if run(WOBBLY, right_edge, renderer="vulkan") != 0:
        return 1
    if run(WOBBLY, left_edge) != 0:
        return 1
    if run(WOBBLY, left_edge, renderer="vulkan") != 0:
        return 1
    if run(STILL, still) != 0:
        return 1
    if run(NO_RESIZE, resize_off) != 0:
        return 1
    print("warp_resize: a resized edge trails and settles, the others stand "
          "still, and 0 is the box it always was")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("warp_resize", main))
