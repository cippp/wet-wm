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
# The wobble with a shadow, which is the one decoration it cannot carry
SHADOWED = BASE.replace("shadow = 0", "shadow = 12") + "warp = %d\n" % AMPLITUDE
# The wobble with the window's own frame and bar, which are rects drawn through
# the same model: they sit outside the model's box and are read through it
DECORATED = (BASE.replace("border = 0", "border = 6")
             .replace("titlebar = none", "titlebar = float")
             .replace("radius = 0", "radius = 8")
             # A decorated window, not the "smart" bare one a single window
             # would get: the bar and the ring are what this run is about
             + "titlebar_height = 24\nsmart_border = 0\nwarp = %d\n"
             % AMPLITUDE)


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


def bar_rows(frame, content):
    """How many rows of frame/bar the window draws above its content."""
    x = content[0] + content[2] // 2
    rows = 0
    y = content[1] - 1
    while y >= 0:
        px = pixel(frame, x, y)
        if px == (0, 255, 0) or px == BLUE:
            break
        rows += 1
        y -= 1
    return rows


def decorated(compositor):
    """The frame and the bar bend with the window, and stay bars.

    They are rects outside the model's own box: the bar above it, the ring around
    it. Read through the wrong part of the field, or clipped to the box, they come
    out as a line — which is what a drag of a decorated window did on a live
    session while the same drag headless was clean."""
    open_window(compositor)
    # A decorated window is bigger than its content, so centring can push it off
    # the top of the output: put it somewhere with room for its bar
    compositor.ok("move 1 200 200")
    compositor.ok("settle")
    box = blue_box(compositor.dump("-"))
    if box is None:
        raise fx.ScenarioError("the window is not drawn")
    frame = compositor.dump("-")
    at_rest = bar_rows(frame, box)
    print("warp: the decorated window draws %d rows above its content at rest"
          % at_rest)
    if at_rest < 4:
        raise fx.ScenarioError("the frame is not drawn at rest: %d rows" % at_rest)

    drag(compositor, box)
    box = blue_box(compositor.dump("-"))
    if box is None:
        raise fx.ScenarioError("the dragged window is not drawn")
    mid = bar_rows(compositor.dump("-"), box)
    print("warp: mid-drag it draws %d rows above its content" % mid)
    if mid < at_rest - 2:
        raise fx.ScenarioError(
            "the bar is cut mid-drag: %d rows above the content, %d at rest"
            % (mid, at_rest))


def rebuilt(compositor):
    """The frame is rebuilt in the middle of the drag: the model survives it.

    `set_effects shadow 0` destroys the shadow's node while the model is still
    drawing, and `border`/`corner_radii` change the frame under it. The drag
    draws through the window's current nodes, so this is where a pointer kept
    from before the rebuild writes to freed memory — the shadow's node was the
    one that segfaulted a live session — and where a drop that does not hand the
    warp back leaves the frame deformed after the window is at rest."""
    box = open_window(compositor)
    drag(compositor, box)
    moved = (box[0] + 100, box[1] + 100, WIN_W, WIN_H)

    compositor.ok("set_effects shadow 0")
    compositor.ok("border 6")
    compositor.ok("corner_radii 12 12 12 12")
    compositor.ok("settle")
    # The drag is still running and the window is still being drawn: the ring is
    # a new node, on the same model
    compositor.ok("pointer_motion %d %d" % (box[0] + 160, box[1] + 140))
    compositor.ok("settle")

    # Let go and settle. The blue is the window's own pixels, so the box it
    # settles on is the same one the drag took it to — the ring is a colour of
    # its own and sits outside it
    compositor.ok("pointer_release left")
    compositor.ok("settle")
    ms = 1030
    settled = None
    for _ in range(100):
        ms += 50
        grow(compositor, ms)
        settled = blue_box(compositor.dump("-"))
        if settled is not None and settled[2:] == (WIN_W, WIN_H) \
                and settled[0] >= moved[0] + 50:
            break
    if settled is None:
        raise fx.ScenarioError("the window is not drawn once it settled")
    print("warp: after a rebuild mid-drag it settles at %r" % (settled,))
    if settled[2:] != (WIN_W, WIN_H):
        raise fx.ScenarioError("the window settled as %r, not the %dx%d box it "
                               "was dragged as" % (settled, WIN_W, WIN_H))

    # The compositor is still here and the drag is over: the warp is off the
    # window, so nothing is drawn where the deformation was
    frame = compositor.dump("-")
    box_after = blue_box(frame)
    if box_after != settled:
        raise fx.ScenarioError("the window moved on the frames after the "
                               "release: %r, then %r" % (settled, box_after))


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
    if run(DECORATED, decorated) != 0:
        return 1
    if run(SHADOWED, rebuilt) != 0:
        return 1
    if run(STILL, still) != 0:
        return 1
    print("warp: a dragged window trails behind its box and settles, and 0 is "
          "the box it always was")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("warp", main))
