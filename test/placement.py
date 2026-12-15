#!/usr/bin/env python3
"""Where a floating window appears, and that it appears whole.

`placement` is the file's answer to a question dwl never asks: a window that
floats on its own — a video, a calculator, a program that sets a size it cannot
give up — appears where? dwl cascades it, 40 px off the last one, from the
output's corner. That is one answer, and it is the one this WM keeps as the
default; the others are about a screen that already has windows on it.

    cascade    the corner, one step per window (dwl's placement)
    cursor     the top-left corner at the pointer
    center     the middle of the output's usable area
    automatic  the emptiest place a 20 px grid has, ties going to the middle

Whatever the answer, the window is on the screen: the placement is clamped into
the output's usable area, frame included, and a window bigger than that area is
asked for the size that fits before it is placed. Half a window off the edge is
not a window a person can use, and nothing moves it back later.

A dialog is not one of these: it is centred on its parent's output and stepped
off the dialogs already there, which `test/dialog.py` measures.

What the scenario asserts, one property each:

* `center` puts a 300x200 window at (250, 200) in an 800x600 output, exactly:
  the four pixels just inside the box are the window's, the four just outside
  it are the backdrop;
* `cursor` puts its corner at the pointer (100, 120), and at (700, 500) the
  same window is moved back to (500, 400) so that nothing of it is off screen —
  the pixel in the output's bottom-right corner is its colour, not the backdrop;
* `automatic` on a screen with one window in the middle puts the next one
  somewhere it does not cover it at all, found by the colour of each;
* a window bigger than the output (900x700 on 800x600) is asked for the size
  that fits and covers the output: its colour is in all four corners, and it is
  not hanging off any of them.

Mutations caught: ignoring the key (every placement is the cascade, and `center`
is at (0, 0)); the clamp left out (the pointer case is cut off at the edge); the
fit left out (the 900x700 window covers the middle and the corners are backdrop);
`automatic` answering the middle (the second window covers the first one's centre).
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

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
BLUE = (0, 0, 255)
CYAN = (0, 255, 255)

WIN_W, WIN_H = 300, 200

# No effects: the box a window is given is the box it draws, which is what makes
# a placement readable as pixels. The border is off for every step where the box
# is checked exactly, and on for the one window that has to be made to fit —
# there the border is what says the window was *configured* smaller instead of
# just being drawn inside the output
CONFIG = """\
layout = float
# No bar: the pixel checks read the box the window is given, and a bar would
# sit above it
titlebar = none
# A border is drawn on this test's window whatever else is on the screen:
# `smart_border` takes the frame off the lone tiled window, and this scenario
# wants the frame to see
smart_border = 0
border = %d
gaps = 0
out_gaps = 0
blur = 0 0
shadow = 0
radius = 0
placement = %s
"""


FOCUSED = (0, 84, 120)


def config(path, placement, border=0):
    with open(path, "w") as file:
        file.write(CONFIG % (border, placement))
    os.environ["WET_CONFIG"] = path


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def bbox(image, colour):
    """The bounding box of one exact colour, as (left, top, right, bottom), or
    None when there is none. Found through the capture's own bytes, so a full
    output is one pass and not 480 000 calls."""
    width, height = image["width"], image["height"]
    pixels = image["pixels"]
    target = bytes(colour)
    left, right, top, bottom = width, -1, height, -1
    for y in range(height):
        row = pixels[y * width * 3:(y + 1) * width * 3]
        start = 0
        while True:
            found = row.find(target, start)
            if found < 0:
                break
            # A pixel is three bytes: a match that starts inside a pixel is not
            # one, and the search moves on by a byte to find the next
            if found % 3 == 0:
                x = found // 3
                left = min(left, x)
                right = max(right, x)
                top = min(top, y)
                bottom = max(bottom, y)
            start = found + 1
    if right < 0:
        return None
    return (left, top, right, bottom)


def check_box(image, box, colour, what):
    """The pixels just inside a box are the window's and the ones just outside it
    are the backdrop: a box placed exactly, with no frame to blur the edges."""
    left, top, right, bottom = box
    check_pixel(image, left, top, "%s: its top-left" % what, want=colour)
    check_pixel(image, right, bottom, "%s: its bottom-right" % what, want=colour)
    if left > 0:
        check_pixel(image, left - 1, top, "%s: left of it" % what,
                    want=BACKGROUND)
    if top > 0:
        check_pixel(image, left, top - 1, "%s: above it" % what,
                    want=BACKGROUND)
    if right + 1 < WIDTH:
        check_pixel(image, right + 1, bottom, "%s: right of it" % what,
                    want=BACKGROUND)
    if bottom + 1 < HEIGHT:
        check_pixel(image, left, bottom + 1, "%s: below it" % what,
                    want=BACKGROUND)


def main():
    directory = tempfile.mkdtemp(prefix="wet-placement-")
    path = os.path.join(directory, "config")

    # Centred: 300x200 in 800x600 is (250, 200) to (549, 399)
    config(path, "center")
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        # `--test` places nothing on its own: a scenario puts the window where a
        # session would, through the same call the map handler makes
        compositor.ok("place 1")
        left = (WIDTH - WIN_W) // 2
        top = (HEIGHT - WIN_H) // 2
        check_box(frame(compositor), (left, top, left + WIN_W - 1,
                                      top + WIN_H - 1),
                  RED, "a window placed in the middle")

        # At the pointer, which the scenario moves first
        config(path, "cursor")
        compositor.ok("reload")
        compositor.ok("pointer_motion 100 120")
        compositor.ok("place 1")
        check_box(frame(compositor), (100, 120, 399, 319), RED,
                  "a window placed at the pointer")

        # And near the edge, where the corner it would start in does not fit:
        # the window is moved back onto the screen instead of hanging off it
        compositor.ok("pointer_motion 700 500")
        compositor.ok("place 1")
        image = frame(compositor)
        check_box(image, (WIDTH - WIN_W, HEIGHT - WIN_H, WIDTH - 1, HEIGHT - 1),
                  RED, "a window placed at the pointer near the edge")

        # `automatic` on a screen with one window in the middle: the next one
        # takes a place that does not cover it at all
        config(path, "automatic")
        compositor.ok("reload")
        compositor.ok("place 1")
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        compositor.ok("place 2")
        image = frame(compositor)
        first = bbox(image, RED)
        second = bbox(image, BLUE)
        if first is None or second is None:
            raise fx.ScenarioError(
                "automatic: a window is not on the screen: red %r, blue %r"
                % (first, second))
        overlap_x = min(first[2], second[2]) - max(first[0], second[0]) + 1
        overlap_y = min(first[3], second[3]) - max(first[1], second[1]) + 1
        if overlap_x > 0 and overlap_y > 0:
            raise fx.ScenarioError(
                "automatic put the second window over the first: red %r, blue"
                " %r, %dx%d pixels in common"
                % (first, second, overlap_x, overlap_y))

        # A window bigger than the output: asked for the size that fits and then
        # given the whole output, frame and all. The border is 4 here, so the
        # window's own pixels are the output less that ring — a window that was
        # only clipped by the output would have its colour in the corners
        config(path, "center", border=4)
        compositor.ok("reload")
        compositor.ok("spawn_client %s --size 900x700 --color 00ffff" % CLIENT)
        compositor.ok("wait_mapped 3")
        compositor.ok("place 3")
        image = frame(compositor)
        for x, y in ((0, 0), (WIDTH - 1, 0), (0, HEIGHT - 1),
                     (WIDTH - 1, HEIGHT - 1)):
            check_pixel(image, x, y,
                        "a window bigger than the output, its frame at (%d, %d)"
                        % (x, y), want=FOCUSED)
        cyan = bbox(image, CYAN)
        fitted = (4, 4, WIDTH - 5, HEIGHT - 5)
        if cyan != fitted:
            raise fx.ScenarioError(
                "a 900x700 window in an %dx%d output draws %r instead of %r:"
                " it was not asked for the size that fits"
                % (WIDTH, HEIGHT, cyan, fitted))

    print("placement: a floating window appears where the file says, and whole")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("placement", main))
