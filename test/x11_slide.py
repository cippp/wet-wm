#!/usr/bin/env python3
"""An X11 window drawn at the animated box while the spring slides it.

A Wayland client's content is clipped by the scene's subsurface tree; an X11
window has one surface and no tree to clip. The slide therefore has to fit its
surface buffer itself, like it does for the smaller buffer an xdg client
answers a configure with: an xterm toggled from its tile to its float is
configured to the float's smaller height, answers with the smaller buffer, and
while the frame is still springing from the tile's box the content is drawn at
the animated size instead of ending at the top with the backdrop inside the
frame.

The check is the far corner of the box `scene_dump` reports for the first step
after the client has taken the float's size. Without the X11 fit that corner is
the red backdrop; with it, it is the terminal's white background. The settled
float is then checked against the backdrop outside its box, so the buffer is
not left stretched past the frame at the end of the arc either.

Skipped when the machine has no Xwayland or xterm.
"""

import os
import re
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600
STEP = 16

RED = (255, 0, 0)
WHITE = (255, 255, 255)

KEEP = """\
#!/bin/sh
cat > /dev/null
"""

CONFIG = """\
layout = tile
gaps = 0
border = 0
titlebar = none
shadow = 0
radius = 0
placement = center
animations = 200
tile_spring = 1
background = #ff0000
"""


def check(frame, x, y, want, what, tol=8):
    got = pixel(frame, x, y)
    if any(abs(a - b) > tol for a, b in zip(got, want)):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def main():
    for program in ("Xwayland", "xterm"):
        if shutil.which(program) is None:
            print("x11_slide: skipped, %s is not on this machine" % program)
            return

    directory = tempfile.mkdtemp()
    keep = os.path.join(directory, "keep.sh")
    with open(keep, "w") as file:
        file.write(KEEP)
    os.chmod(keep, 0o755)
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        compositor.ok("spawn_client xterm -T wetx11 -fa monospace -fs 12 -e %s"
                      % keep)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        compositor.ok("animation_clock 10000")
        compositor.ok("settle")

        compositor.ok("key f")
        first = None
        for k in range(1, 200):
            compositor.ok("animation_clock %d" % (10000 + k * STEP))
            # The first dump advances the spring, the second draws what it
            # advanced to
            compositor.dump("-")
            frame = compositor.dump("-")
            text = "\n".join(compositor.ok("scene_dump 1"))
            pos = re.search(r"client 1 at (-?\d+),(-?\d+)", text)
            shown = re.search(r"shown=(\d+)x(\d+)", text)
            surface = re.search(r"surface=(\d+)x(\d+)", text)
            if pos is None or shown is None or surface is None:
                raise fx.ScenarioError("the scene dump has no box: %r"
                                       % (text,))
            x, y = int(pos.group(1)), int(pos.group(2))
            width, height = int(shown.group(1)), int(shown.group(2))
            if k == 1:
                first = (x, y, width, height)
                deadline = time.monotonic() + 2.0
                while (int(surface.group(1)), int(surface.group(2))) \
                        == (WIDTH, HEIGHT):
                    if time.monotonic() > deadline:
                        raise fx.ScenarioError(
                            "the X11 client did not take the float's size in "
                            "the first step of the arc")
                    frame = compositor.dump("-")
                    text = "\n".join(compositor.ok("scene_dump 1"))
                    pos = re.search(r"client 1 at (-?\d+),(-?\d+)", text)
                    shown = re.search(r"shown=(\d+)x(\d+)", text)
                    surface = re.search(r"surface=(\d+)x(\d+)", text)
                    x, y = int(pos.group(1)), int(pos.group(2))
                    width, height = int(shown.group(1)), int(shown.group(2))
                check(frame, x + width - 6, y + height - 6, WHITE,
                      "the X11 content fills the animated box at its far "
                      "corner")
            sliding = [line for line in compositor.ok("animate")
                       if line.startswith("sliding ")]
            if not sliding:
                break
        if first is None:
            raise fx.ScenarioError("the X11 window did not start its arc")
        if sliding:
            raise fx.ScenarioError("the arc has not ended: %r" % (sliding,))

        # The settled float is the X11 client's own box, and the backdrop is
        # outside it: the stretched content did not outlive the slide
        frame = compositor.dump("-")
        check(frame, x + width - 6, y + height - 6, WHITE,
              "the X11 content on its settled box")
        check(frame, x + width // 2, y - 8, RED,
              "the backdrop above the settled float")
        check(frame, x + width // 2, y + height + 8, RED,
              "the backdrop below the settled float")

    os.environ.pop("WET_CONFIG", None)
    print("x11_slide: the X11 content is drawn at the animated box and the "
          "settled float is its own box")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("x11_slide", main))
