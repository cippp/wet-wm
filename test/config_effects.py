#!/usr/bin/env python3
"""The effects in the config file: `border`, `radius`, `shadow`, `blur`,
`animations`, `blur_cache`, and `reload` turning them off again.

The effects are the compositor's own drawing, so they are asserted twice: in the
pixels where they are visible, and through `set_effects` with no arguments, which
is the compositor reporting the numbers it is drawing with. Blur and shadow are
only in that report here — their pixels are renderer-dependent and the scenarios
that own them (`blur_resample`, `shadow_falloff`) measure them on both renderers
— while the border and the radius are exact in a capture: this compositor draws
the border outside the window, so a 12 px border reaches 12 px past it, and a
24 px radius cuts the window's own corner away, which shows the border's colour
where the window's content would be.

Then the same file with everything at zero: the report says zeroes, the pixels
say no border and no rounding, and the window's content starts at the corner.
`animations` is checked on its own, with the clock pinned, because a fade is
timing by definition.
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
WIN_W, WIN_H = 200, 150
BORDER = 12
RADIUS = 24

BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)
RED = (255, 0, 0)
FOCUSED = (0, 84, 120)

ON = """\
# No bar: the checks read the window's own corners and the border around it
titlebar = none
border = %d
radius = %d
shadow = 16
blur = 2 6
blur_cache = 1
# The window is drawn in the default floating layout; its frame is what is
# looked at
smart_border = 0
""" % (BORDER, RADIUS)

OFF = """\
titlebar = none
border = 0
radius = 0
shadow = 0
blur = 0 0
"""

ANIMATED = """\
titlebar = none
animations = 400
"""


def query(compositor):
    """What the compositor says it is drawing with, from `set_effects`."""
    lines = compositor.ok("set_effects")
    if len(lines) != 3:
        raise fx.ScenarioError("set_effects answered %r" % (lines,))
    return dict(line.split(" ", 1) for line in lines)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(ON)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        state = query(compositor)
        if state != {"blur": "2 6", "shadow": "16", "radius": str(RADIUS)}:
            raise fx.ScenarioError("the effects were not applied: %r" % (state,))
        # The cache changes what a blur samples, not what the screen shows: the
        # compositor's own report is the observable state
        if compositor.ok("blur_cache") != ["blur_cache 1"]:
            raise fx.ScenarioError("blur_cache = 1 was not applied")

        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        on = compositor.dump("-")

        # The window is at the output's corner and the border is outside it: 12
        # px of border reach (210, 75), where a 4 px border (the default) stops
        check_pixel(on, 210, 75, "the border's width from the config",
                    want=FOCUSED)
        # The radius cuts the window's corner, and what shows through is the
        # border's ring behind it; with no radius this is the window's content
        check_pixel(on, 2, 2, "the rounded corner", want=FOCUSED)
        check_pixel(on, 8, 8, "the window's content past the corner", want=WHITE)

        # Everything off, in a file that is otherwise the same kind
        with open(path, "w") as file:
            file.write(OFF)
        compositor.ok("reload")
        state = query(compositor)
        if state != {"blur": "0 0", "shadow": "0", "radius": "0"}:
            raise fx.ScenarioError("the reload did not clear the effects: %r"
                                   % (state,))
        if compositor.ok("blur_cache") != ["blur_cache 0"]:
            raise fx.ScenarioError("the reload kept the blur cache on")
        compositor.ok("settle")
        off = compositor.dump("-")
        check_pixel(off, 210, 75, "past the window with no border",
                    want=BACKGROUND)
        check_pixel(off, 203, 75, "the border that is gone", want=BACKGROUND)
        check_pixel(off, 2, 2, "the corner with no radius", want=WHITE)

        # `animations = 400`: a window that maps fades in, which needs the clock
        # pinned to see. A renderer without the pass ignores the value (and says
        # so in its log), so there is nothing to assert there and the part is
        # skipped — the command that reads the value refuses for the same reason
        # The clock is pinned first: an animation started on the real clock and
        # then ended by pinning it would compare against the wrong one
        compositor.ok("animation_clock 0")
        try:
            compositor.ok("animate 1 open 100")
        except fx.ScenarioError as error:
            if "no animation pass" not in str(error):
                raise
            print("config effects: the renderer has no animation pass, the "
                  "animations value is not checked")
            return 0
        # End that one before the fade under test starts
        compositor.ok("animation_clock 100")
        compositor.ok("settle")
        if compositor.ok("animate"):
            raise fx.ScenarioError("the probe's animation did not end")

        with open(path, "w") as file:
            file.write(ANIMATED)
        compositor.ok("animation_clock 0")
        compositor.ok("reload")
        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        start = compositor.dump("-")
        check_pixel(start, WIN_W // 2, WIN_H // 2,
                    "the window that maps with the config's fade",
                    low=(0, 0, 0), high=(24, 24, 24))

        compositor.ok("animation_clock 400")
        end = compositor.dump("-")
        check_pixel(end, WIN_W // 2, WIN_H // 2,
                    "the same window at the end of the fade", want=RED)

    print("config effects: border, radius, shadow, blur, blur cache and "
          "animations, from the file and from a reload")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("config_effects", main))
