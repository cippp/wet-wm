#!/usr/bin/env python3
"""The warp mesh follows a rotated or flipped output instead of being skipped.

The model lives on the window's own node, in logical coordinates, and the
scene turns the mesh into the physical buffer's orientation; both renderers
then map the undeformed box point to the texture. A warp on an output with a
transform used to be skipped (the window snapped back to its box on the drag),
so the rotated run checks that:

* the dragged content is deformed, not a plain rectangle moved with the box;
* the blue is drawn outside the box the window settles into;
* the release settles exactly on that box;
* the decorated frame and title bar, which are rects on the same mesh, keep
  their area mid-drag.

The window starts at logical (0, 0) (the float placement leaves it there) and
is dragged from its top-left corner by +100,+100 in logical coordinates; the
pointer commands use logical coordinates even when the output is rotated.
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
BACKGROUND = (0, 255, 0)
PLATE = (0, 84, 120)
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
DECORATED = (BASE.replace("border = 0", "border = 6")
             .replace("titlebar = none", "titlebar = float")
             .replace("radius = 0", "radius = 8")
             + "titlebar_height = 24\nsmart_border = 0\nwarp = %d\n"
             % AMPLITUDE)

# (transform, rest box of the 300x200 content, box after a logical +100,+100
# move) — the physical box of the window before and after the drag.
CASES = [
    ("90", (0, 300, 200, 300), (100, 200, 200, 300)),
    ("270", (600, 0, 200, 300), (500, 100, 200, 300)),
    ("flipped-90", (0, 0, 200, 300), (100, 100, 200, 300)),
]


def blue(frame):
    """(count, box) of the window's blue pixels on a frame."""
    left, right, top, bottom = WIDTH, -1, HEIGHT, -1
    count = 0
    for y in range(HEIGHT):
        for x in range(WIDTH):
            if pixel(frame, x, y) != BLUE:
                continue
            count += 1
            left = min(left, x)
            right = max(right, x)
            top = min(top, y)
            bottom = max(bottom, y)
    if count == 0:
        return 0, None
    return count, (left, top, right - left + 1, bottom - top + 1)


def outside(box, frame):
    """Blue pixels outside `box`."""
    count = 0
    for y in range(HEIGHT):
        for x in range(WIDTH):
            if box[0] <= x < box[0] + box[2] and \
                    box[1] <= y < box[1] + box[3]:
                continue
            if pixel(frame, x, y) == BLUE:
                count += 1
    return count


def plate_area(frame):
    count = 0
    for y in range(HEIGHT):
        for x in range(WIDTH):
            if pixel(frame, x, y) == PLATE:
                count += 1
    return count


def open_bare(compositor):
    compositor.ok("animation_clock 1000")
    compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("wait_mapped 1")
    compositor.ok("settle")
    compositor.ok("focus 1")


def grow(compositor, ms):
    compositor.ok("animation_clock %d" % ms)
    compositor.ok("settle")


def rotated(compositor, transform, rest, moved):
    open_bare(compositor)
    compositor.ok("output_transform %s" % transform)
    compositor.ok("settle")

    count, box = blue(compositor.dump("-"))
    if box != rest:
        raise fx.ScenarioError(
            "on %s the window at rest is %r, not %r"
            % (transform, box, rest))

    # Drag from the logical top-left corner: the window is at logical (0, 0),
    # so the press and motion are (10, 10) and (110, 110) in logical pixels.
    compositor.ok("pointer_press 10 10 left super")
    compositor.ok("pointer_motion 110 110")
    compositor.ok("settle")
    frame = compositor.dump("-")
    dragged, hull = blue(frame)
    if hull is None:
        raise fx.ScenarioError("on %s the dragged window is not drawn"
                               % transform)
    if hull == moved:
        raise fx.ScenarioError(
            "on %s the drag draws the plain box %r: the mesh is skipped"
            % (transform, hull))
    hull_area = hull[2] * hull[3]
    # A plain rectangle moved with the box fills its bounding box. The warp
    # bends the shape, so it leaves a corner of the bounding box green.
    if dragged >= hull_area - AMPLITUDE * AMPLITUDE:
        raise fx.ScenarioError(
            "on %s the drag draws %d of %d hull pixels: the shape is not "
            "deformed" % (transform, dragged, hull_area))
    if dragged < hull_area * 3 // 4:
        raise fx.ScenarioError(
            "on %s the drag is cut: %d of %d hull pixels"
            % (transform, dragged, hull_area))
    if outside(moved, frame) < AMPLITUDE * AMPLITUDE:
        raise fx.ScenarioError(
            "on %s the drag draws %d blue pixels outside the moved box"
            % (transform, outside(moved, frame)))

    # Let the springs settle: the blue must be exactly the moved box again.
    compositor.ok("pointer_release left")
    compositor.ok("settle")
    ms = 1100
    for _ in range(80):
        grow(compositor, ms)
        ms += 50
        _, settled = blue(compositor.dump("-"))
        if settled == moved:
            break
    if settled != moved:
        raise fx.ScenarioError(
            "on %s the window settled at %r, not on its box %r"
            % (transform, settled, moved))
    print("warp_rotated: %s trails at %r and settles at %r"
          % (transform, hull, settled))


def decorated(compositor):
    open_bare(compositor)
    compositor.ok("move 1 200 200")
    compositor.ok("output_transform 90")
    compositor.ok("settle")

    frame = compositor.dump("-")
    rest_area = plate_area(frame)
    if rest_area < 100:
        raise fx.ScenarioError("the decorated frame is not drawn at rest: "
                               "%d plate pixels" % rest_area)
    # The bar is above the content: the 200 px the client asked for on the
    # rotated output's height is the frame's, so the content is 24 px shorter
    count, rest = blue(frame)
    if rest is None or rest[2:] != (WIN_H - 24, WIN_W):
        raise fx.ScenarioError("the rotated decorated content is %r" % (rest,))

    compositor.ok("pointer_press 210 210 left super")
    compositor.ok("pointer_motion 310 310")
    compositor.ok("settle")
    frame = compositor.dump("-")
    mid_area = plate_area(frame)
    mid_count, hull = blue(frame)
    if hull is None:
        raise fx.ScenarioError("the dragged decorated content is not drawn")
    if mid_area * 4 < rest_area * 3:
        raise fx.ScenarioError(
            "the rotated frame is cut mid-drag: %d plate pixels, %d at rest"
            % (mid_area, rest_area))
    print("warp_rotated: the rotated decorated frame keeps %d of %d plate "
          "pixels mid-drag" % (mid_area, rest_area))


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
                print("warp_rotated: skipped the %s run, this compositor did "
                      "not open that renderer on this machine" % renderer)
                return 0
        body(compositor)
    return 0


def main():
    for transform, rest, moved in CASES:
        for renderer in (None, "vulkan"):
            def body(compositor, transform=transform, rest=rest,
                     moved=moved):
                rotated(compositor, transform, rest, moved)
            if run(WOBBLY, body, renderer) != 0:
                return 1
    for renderer in (None, "vulkan"):
        if run(DECORATED, decorated, renderer) != 0:
            return 1
    print("warp_rotated: rotated and flipped outputs warp the content and "
          "the frame")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("warp_rotated", main))
