#!/usr/bin/env python3
"""A dragged window wobbles: its own pixels trail behind its box, and settle.

`warp` puts a spring model on the window a move drags (the model is wlrain's,
`wlr/types/fx/warp.h`; the choreography is wet's, here). The window keeps going
where the pointer says, and the point the press took is left behind by the
distance the window has gone — up to `warp` px. The springs pull the rest of the
grid after it, which is the couple of frames of lag a window has when it is
thrown. `0`, the default, is no model at all: the window is the box it always
was.

The clock is pinned, so the frames are named ones and the wobble is the same at
any refresh rate. One float, dragged from its top-left corner to the right and
down:

* on the frame of the motion the patch is already deformed: blue pixels outside
  the window's box, on the trailing side (the corner the press took is 24 px the
  other way from where the window went);
* the next frames move that deformation on — the springs are still pulling — and
  the box of what is drawn changes from frame to frame;
* the release lets it settle: after enough frames the blue is exactly the
  window's box again, with nothing drawn outside it;
* with `warp = 0` the same drag leaves the box as it was on every frame.

The mesh is drawn by both renderers, so the wobble runs twice: on GLES2 and on
Vulkan (skipped, with a line, where the compositor did not open Vulkan). `0` is
checked once — it is the compositor not making a model, which is the same
renderer or not.

What it catches: a model that is made but never drawn (the box is the box on the
motion's frame), a mesh that is drawn without the springs stepped (the window
never comes back to its box, or never leaves it on the release), and an effect
that is not off at `0`.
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


def drag(compositor, box):
    """The press on the top-left corner and the motion away from it."""
    compositor.ok("pointer_press %d %d left super"
                  % (box[0] + 10, box[1] + 10))
    compositor.ok("pointer_motion %d %d" % (box[0] + 110, box[1] + 110))
    compositor.ok("settle")


def grow(compositor, ms):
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
    # The box a window at rest draws: the whole of it, since the bar and the
    # decorations are off
    box = blue_box(compositor.dump("-"))
    if box is None or box[2:] != (WIN_W, WIN_H):
        raise fx.ScenarioError("the float draws %r, not the %dx%d box it asked "
                               "for" % (box, WIN_W, WIN_H))
    return box


def wobbles(compositor):
    box = open_window(compositor)
    drag(compositor, box)
    # The pointer went 100 px right and down, and the window with it: where its
    # box is now, whatever the model is drawing
    moved = (box[0] + 100, box[1] + 100, WIN_W, WIN_H)

    frame = compositor.dump("-")
    drawn = blue_box(frame)
    if drawn is None:
        raise fx.ScenarioError("the dragged window is not drawn")
    print("warp: on the motion's frame the window's box is %r and its blue is "
          "%r" % (moved, drawn))
    if drawn[0] > moved[0] - AMPLITUDE // 2:
        raise fx.ScenarioError("nothing trails behind the window: its blue "
                               "starts at %d, the box at %d"
                               % (drawn[0], moved[0]))
    if drawn[1] > moved[1] - AMPLITUDE // 2:
        raise fx.ScenarioError("the top of the window does not trail: its blue "
                               "starts at %d, the box at %d"
                               % (drawn[1], moved[1]))
    if drawn[2] * drawn[3] <= WIN_W * WIN_H:
        raise fx.ScenarioError("the window is not deformed at all: %r drawn "
                               "over a %dx%d box" % (drawn, WIN_W, WIN_H))

    # Let go: the anchor goes back to its corner, and the springs take the rest
    # of the grid back to the box. The frames in between are neither the box
    # nor the shape the drag left
    compositor.ok("pointer_release left")
    compositor.ok("settle")
    ms = 1030
    grow(compositor, ms)
    mid = blue_box(compositor.dump("-"))
    if mid is None:
        raise fx.ScenarioError("the window is not drawn after the release")
    if mid == moved:
        raise fx.ScenarioError("the window snapped to its box on the release "
                               "frame: the springs did not settle it")
    if mid == drawn:
        raise fx.ScenarioError("the release changed nothing: %r" % (mid,))

    # ...and on the frames after that it closes on the box, until the blue is
    # exactly it: the bar and the decorations are off, so the blue is the whole
    # of what the window draws, and 2 s is twice the springs' own settling time
    settled = mid
    for _ in range(100):
        ms += 50
        grow(compositor, ms)
        settled = blue_box(compositor.dump("-"))
        if settled == moved:
            break
    if settled is None:
        raise fx.ScenarioError("the window is not drawn once it settled")
    if settled != moved:
        raise fx.ScenarioError("the window settled at %r, not on its box %r"
                               % (settled, moved))
    print("warp: it trails at %r, was %r after the release, and settles at %r"
          % (drawn, mid, settled))


def still(compositor):
    box = open_window(compositor)
    drag(compositor, box)
    moved = (box[0] + 100, box[1] + 100, WIN_W, WIN_H)
    drawn = blue_box(compositor.dump("-"))
    if drawn != moved:
        raise fx.ScenarioError("`warp = 0` drew %r for the %r box"
                               % (drawn, moved))
    grow(compositor, 1200)
    if blue_box(compositor.dump("-")) != moved:
        raise fx.ScenarioError("`warp = 0` moved the window on the next frame")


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
                print("warp: skipped the %s run, this compositor did not open "
                      "that renderer on this machine" % renderer)
                return 0
        body(compositor)
    return 0


def main():
    if run(WOBBLY, wobbles) != 0:
        return 1
    if run(WOBBLY, wobbles, renderer="vulkan") != 0:
        return 1
    if run(STILL, still) != 0:
        return 1
    print("warp: a dragged window trails behind its box and settles, and 0 is "
          "the box it always was")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("warp", main))
