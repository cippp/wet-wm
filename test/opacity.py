#!/usr/bin/env python3
"""A window at less than full strength, and the frame around it.

`opacity = <percent>` draws every buffer of a window with that alpha: 100 is
opaque, which is what a file that says nothing gets, and 50 is a window you see
the backdrop through. What it is blended with is the scene under it, which is the
wallpaper — nothing keeps a copy of the layers below a window, so a translucent
window over another window shows the backdrop, not the window underneath.

The scene blends premultiplied, so half of a red window over the green backdrop
is half of each: (127, 127, 0), not a red that brightened what was under it.

`opacity_effects` decides whether the ring, the bar and the shadow go down with
the window. Off (the default) they stay opaque, because a bar at 50% is a bar you
cannot read; on, they take the same alpha, which is the picture `theater mode`
wants when it dims what is not in use.

What the scenario asserts, one property each:

* a window at 50% over the green backdrop is half of each;
* the bar over it is still the resting grey, not the grey blended with the
  backdrop;
* `opacity_effects = 1`, reloaded, takes the bar down with the window: the same
  grey at half strength, blended;

Mutations caught: the alpha applied to the colour instead of to the buffers (the
window stays red); the channels not premultiplied (a brighter grey, not a
quieter one); `opacity_effects` read backwards (the bar fades in the first
picture and stays solid in the second).

Not covered here: the blur under a translucent window being dropped. `blur` is a
node whose absence is the assertion, and the fixture's backdrop is a flat colour,
which blurring does not change — the code path is `client_apply_effects()`'s
`wm->opacity >= 100`.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

BACKGROUND = (0, 255, 0)
# Half of the red window over the green backdrop, and half of the resting grey
# over it — the scene's premultiplied blend, rounded
HALF_RED = (127, 127, 0)
# The focused bar's colour (effects.c's BORDER_FOCUSED) and half of it over the
# backdrop: (0, 42, 60) premultiplied over (0, 255, 0), the green channel alone
# showing the backdrop through
FOCUSED = (0, 84, 120)
HALF_FOCUSED = (0, 169, 60)

WIN_W, WIN_H = 300, 200
WIN_X, WIN_Y = 100, 100
BAR = 30

CONFIG = """\
layout = float
rule = umbrella-toplevel * float
border = 4
gaps = 0
out_gaps = 0
blur = 0 0
shadow = 0
radius = 0
background = #00ff00
titlebar = float
titlebar_height = %d
opacity = 50
opacity_effects = %d
"""


def write_config(path, effects):
    with open(path, "w") as file:
        file.write(CONFIG % (BAR, effects))
    os.environ["WET_CONFIG"] = path


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    write_config(path, 0)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff0000"
                                % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        image = frame(compositor)
        check_pixel(image, WIN_X + 150, WIN_Y + 100,
                    "a window at half strength over the backdrop",
                    want=HALF_RED)
        check_pixel(image, WIN_X + 150, WIN_Y - BAR // 2,
                    "the bar stays opaque without opacity_effects",
                    want=FOCUSED)

        # The same file with the effects following the window down: the bar is
        # the resting grey at half strength, over the backdrop
        write_config(path, 1)
        compositor.ok("reload")
        image = frame(compositor)
        check_pixel(image, WIN_X + 150, WIN_Y + 100,
                    "the window after the reload",
                    want=HALF_RED)
        check_pixel(image, WIN_X + 150, WIN_Y - BAR // 2,
                    "the bar goes down with the window",
                    want=HALF_FOCUSED)

    print("opacity: a window at 50% is half of each, the bar stays opaque by "
          "default and follows the window when opacity_effects asks")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("opacity", main))
