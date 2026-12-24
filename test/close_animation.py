#!/usr/bin/env python3
"""A window that closes fades out, which needs a copy of it to fade.

The open animation runs on the window's own node, and that node goes away with
the surface: the frame after an unmap has no window in it to fade. The close
half therefore copies the window at the moment it leaves
(`wlr_scene_node_snapshot()`, the buffers locked, the border's rects re-created)
and fades the copy.

The clock is pinned, so the progress is not a matter of how long the last command
took: the window maps and its open fade is ended by moving the clock past its
duration, the client is killed with the clock standing still, and the fade is
then half way and finished at two known times. What is asserted is the pixel the
window was on:

* at half the fade it is the window's red halved (`(128, 0, 0)`) — the frame
  between the window and the backdrop, and the only one a fade has;
* at the end it is the wallpaper, and nothing is animating any more;
* with `animations = 0` the first frame after the close is already the
  wallpaper, which is the other half of the option: a compositor that keeps a
  copy around without a fade to run on it leaves the window on screen;
* with a second window under it, the copy fades over that window (the pixel is
  the closing window's red at half), and the committed buffer, read with `peek`
  after the frame that destroys the copy, shows the window below and not the
  last black frame of the fade.

What it catches: no copy (the pixel is the wallpaper at half the fade, and
`animate` never reports the fade), a copy that is never destroyed (still there
at the end), and `animations = 0` copying anyway.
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
WIN_W, WIN_H = 200, 150
# Where the window's middle is: it maps floating and cascades to (0, 0)
MID_X, MID_Y = WIN_W // 2, WIN_H // 2

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
BLUE = (0, 0, 255)
HALF = (128, 0, 0)
DURATION = 200

CONFIG = """\
border = 0
titlebar = none
animations = %d
""" % DURATION
STILL = """\
border = 0
titlebar = none
animations = 0
"""


def write_config(path, text):
    with open(path, "w") as file:
        file.write(text)


def check(frame, x, y, want, what, tolerance=0):
    got = pixel(frame, x, y)
    if any(abs(a - b) > tolerance for a, b in zip(got, want)):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def animations(compositor):
    """The `animate` probe, as a list of lines."""
    return compositor.ok("animate")


def wait_for_fading(compositor, want, what, tries=40):
    """Frames until the probe's reply does (or does not) name a fading window."""
    for _ in range(tries):
        compositor.ok("settle")
        lines = animations(compositor)
        has = any(line.startswith("fading ") for line in lines)
        if has == want:
            return lines
    raise fx.ScenarioError("%s: the fade %s (animate says %r)"
                           % (what, "never started" if want else "never ended",
                              animations(compositor)))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    write_config(path, CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        try:
            compositor.ok("animation_clock 0")
        except fx.ScenarioError as error:
            if "no animation pass" not in str(error) and \
                    "cannot" not in str(error):
                raise
            print("close animation: the renderer has no animation pass, the "
                  "fade is not checked")
            return 0

        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        # The window maps with the file's fade, at progress 0: the clock ends it
        compositor.ok("animation_clock %d" % (DURATION * 2))
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, MID_X, MID_Y, RED, "the window before it closes")

        # The client leaves with the clock standing still: the fade starts at
        # that clock, and the copy is what there is to fade
        compositor.ok("signal_client 1 TERM")
        wait_for_fading(compositor, True, "the window that closed")

        compositor.ok("animation_clock %d" % (DURATION * 2 + DURATION // 2))
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, MID_X, MID_Y, HALF, "the window half way out", tolerance=8)

        compositor.ok("animation_clock %d" % (DURATION * 2 + DURATION))
        wait_for_fading(compositor, False, "the window that closed")
        frame = compositor.dump("-")
        check(frame, MID_X, MID_Y, BACKGROUND, "the wallpaper where it was")

        # No `animations`: the window leaves, and nothing keeps a copy of it
        write_config(path, STILL)
        compositor.ok("reload")
        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        compositor.ok("signal_client 2 TERM")
        for _ in range(10):
            compositor.ok("settle")
        if animations(compositor):
            raise fx.ScenarioError("the probe still reports an animation with "
                                   "`animations = 0`: %r"
                                   % (animations(compositor),))
        frame = compositor.dump("-")
        check(frame, MID_X, MID_Y, BACKGROUND,
              "the wallpaper with no animations")

        # A window closing over another one: the copy fades above the window
        # that takes the focus, and the frame that removes it asks for the
        # pixels back. `peek` reads the committed buffer without a full-damage
        # render, which is the only way a leftover of the fade would show: a
        # node covered by the window above it used to have no visible region,
        # so its slot reworked that window's pixels and its destroy damaged
        # nothing, leaving the last frame of the fade on screen.
        write_config(path, CONFIG)
        compositor.ok("reload")
        compositor.ok("animation_clock 0")
        compositor.ok("spawn_client %s --size 300x220 --color 0000ff"
                      % CLIENT)
        compositor.ok("wait_mapped 3")
        compositor.ok("spawn_client %s --size 250x180 --color ff0000"
                      % CLIENT)
        compositor.ok("wait_mapped 4")
        compositor.ok("animation_clock %d" % (DURATION * 2))
        compositor.ok("settle")
        check(compositor.dump("-"), 10, 10, RED,
              "the top window over the one below")

        compositor.ok("signal_client 4 TERM")
        wait_for_fading(compositor, True, "the overlapping window")
        compositor.ok("animation_clock %d" % (DURATION * 2 + DURATION // 2))
        compositor.dump_partial("-")
        time.sleep(0.05)
        peek_path = os.path.join(directory, "peek-half.ppm")
        compositor.ok("peek - %s" % peek_path)
        frame = fx.read_ppm(peek_path)
        check(frame, 10, 10, HALF, "the fade over the window below",
              tolerance=8)
        check(frame, 280, 210, BLUE, "the window below beside the fade")

        compositor.ok("animation_clock %d" % (DURATION * 2 + DURATION))
        compositor.dump_partial("-")
        time.sleep(0.05)
        peek_path = os.path.join(directory, "peek-end.ppm")
        compositor.ok("peek - %s" % peek_path)
        frame = fx.read_ppm(peek_path)
        check(frame, 10, 10, BLUE, "the window below where the copy was",
              tolerance=8)
        if any(line.startswith("fading ") for line in animations(compositor)):
            raise fx.ScenarioError("the copy outlived the end of the fade: %r"
                                   % (animations(compositor),))


    print("close animation: a window that leaves fades out on a copy of "
          "itself, and `animations = 0` leaves nothing behind")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("close_animation", main))
