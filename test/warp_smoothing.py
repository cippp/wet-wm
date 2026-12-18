#!/usr/bin/env python3
"""`warp_smoothing = 1` turns on KWin's spatial smoothing of the warp model.

KWin's wobbly windows average each point's acceleration and velocity with its
3x3 neighbours before stepping the grid, so the cells move together instead of
against each other (`heightRingLinearMean` in `wobblywindows.cpp`). Our model
does the same when `warp_smoothing = 1`; `0` (the default) keeps the springs
alone. The smoothing is in the model and not the renderer, so one renderer is
enough to read the frames:

* with the option absent the drag frame is exactly the frame with
  `warp_smoothing = 0` — the default is off;
* with `warp_smoothing = 1` the drag frame differs from the smooth-free one,
  by more than a pixel or two, and it is still the deformed window and not the
  plain box;
* after the release it settles on the box with nothing left outside it.

What it catches: the option not read from the config, not passed to
`wlr_fx_warp_set_smoothing()`, or a model that ignores the flag.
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
OFF = WOBBLY + "warp_smoothing = 0\n"
ON = WOBBLY + "warp_smoothing = 1\n"

CAPTURED = {}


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


def grow(compositor, ms):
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


def drag(compositor, box):
    compositor.ok("pointer_press %d %d left super"
                  % (box[0] + 10, box[1] + 10))
    compositor.ok("pointer_motion %d %d" % (box[0] + 110, box[1] + 110))
    compositor.ok("settle")


def capture(compositor, key):
    box = open_window(compositor)
    drag(compositor, box)
    # The motion frame is the model just shifted, before a single tick has run
    # (the pinned clock did not move). Smoothing acts in the step, so let two
    # ticks run before reading the frame.
    grow(compositor, 1030)
    moved = (box[0] + 100, box[1] + 100, WIN_W, WIN_H)
    frame = compositor.dump("-")
    CAPTURED[key] = frame
    drawn = blue_box(frame)
    if drawn is None:
        raise fx.ScenarioError("the dragged window is not drawn")
    if drawn == moved:
        raise fx.ScenarioError("%s: the drag drew the plain box %r, not a "
                               "deformed window" % (key, drawn))
    if drawn[0] > moved[0] - AMPLITUDE // 2 \
            or drawn[1] > moved[1] - AMPLITUDE // 2:
        raise fx.ScenarioError("%s: nothing trails behind the window: blue at "
                               "%r, box at %r" % (key, drawn, moved))

    compositor.ok("pointer_release left")
    compositor.ok("settle")
    ms = 1080
    settled = drawn
    for _ in range(40):
        ms += 50
        grow(compositor, ms)
        settled = blue_box(compositor.dump("-"))
        if settled == moved:
            break
    if settled != moved:
        raise fx.ScenarioError("%s: the window settled at %r, not on its box "
                               "%r" % (key, settled, moved))


def differ(first, second):
    """Pixels whose colour differs by more than a channel rounding step."""
    count = 0
    a, b = first["pixels"], second["pixels"]
    for offset in range(0, len(a), 3):
        if max(abs(a[offset] - b[offset]),
               abs(a[offset + 1] - b[offset + 1]),
               abs(a[offset + 2] - b[offset + 2])) > 2:
            count += 1
    return count


def run(extra, key, renderer=None):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(extra)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer=renderer) as compositor:
        capture(compositor, key)
    return 0


def main():
    if run(WOBBLY, "default") != 0:
        return 1
    if run(OFF, "off") != 0:
        return 1
    if run(ON, "on") != 0:
        return 1
    default, off, on = CAPTURED["default"], CAPTURED["off"], CAPTURED["on"]
    if default["pixels"] != off["pixels"]:
        raise fx.ScenarioError("`warp_smoothing` is not off by default: the "
                               "default frame differs from `warp_smoothing = 0`")
    changed = differ(off, on)
    if changed == 0:
        raise fx.ScenarioError("`warp_smoothing = 1` drew the same frame as 0: "
                               "the option did not reach the model")
    print("warp_smoothing: on vs off differs in %d pixels" % changed)
    print("warp_smoothing: off is the default and `1` changes the drag frame")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("warp_smoothing", main))
