#!/usr/bin/env python3
"""Two screens: a second output arrives, takes windows, and goes away.

A compositor with one output can be right by accident, because \"the output\" and
\"the layout\" are the same box. The second one is where that stops being true,
and this scenario is the things a session does with it, each read in pixels or in
the layout the compositor reports:

* it arrives (`add_output`, the headless way of plugging a cable in): the layout
  puts it beside the first one, not on top of it, and it draws the wallpaper
  where nothing covers it — an output nothing sized a backdrop for is black.
* a window placed with the pointer on it appears there, and the window on the
  first screen stays where it was: this is dwl's selmon, and what a person means
  by \"start a terminal on that screen\".
* a click focuses what is under the pointer whichever screen it is on, and the
  keyboard goes with the focus: the clicked window on the second output is the
  one `super+shift+f` makes fullscreen, and it covers its own screen.
* it changes size (`output_mode`, a monitor that comes up at a fallback mode and
  is set to its own): the windows on it are laid out again to the new box and the
  wallpaper reaches the new edge instead of stopping where the old one did.
* it goes away (`remove_output`, the cable out): the windows it had come back to
  the screen that is left and are tiled there, instead of staying off the layout.

What it catches: an output added without an arrange (nothing placed on it), a
window's output taken from a box that is a configure behind its position (the
window drifts to the other screen), a size change that keeps the old box
(windows too small for the screen, wallpaper stopping at the old edge), a click
that does not move the focus across outputs, and a hot-unplug that leaves its
windows where they were.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
SECOND = (640, 480)
WIDER = (1024, 640)

BACKGROUND = (0, 255, 0)
MAGENTA = (255, 0, 255)
BLUE = (0, 0, 255)
YELLOW = (255, 255, 0)

# No border and no gaps: every pixel an assertion reads is either the wallpaper
# or the whole of a window, so the numbers are the layout's and not the frame's
CONFIG = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
"""


def write_config(path):
    with open(path, "w") as file:
        file.write(CONFIG)


def near(got, want, tolerance=0):
    return all(abs(a - b) <= tolerance for a, b in zip(got, want))


def check(frame, x, y, want, what):
    got = pixel(frame, x, y)
    if not near(got, want):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def pump(compositor, output, x, y, want, what, timeout=10):
    """Renders `output` until the pixel is right, or says what it stayed at."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        frame = compositor.dump(output)
        if near(pixel(frame, x, y), want):
            return frame
    raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                           % (what, x, y, pixel(compositor.dump(output), x, y),
                              want))


def outputs(compositor):
    return compositor.ok("outputs")


def output_line(compositor, name):
    for line in outputs(compositor):
        if line.startswith("output %s " % name):
            return line
    raise fx.ScenarioError("the compositor does not know an output %s: %r"
                           % (name, outputs(compositor)))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    write_config(path)
    os.environ["NEW_WM_CONFIG"] = path

    first = "HEADLESS-1"

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        if [line.split()[1] for line in outputs(compositor)] != [first]:
            raise fx.ScenarioError("the fixture is not one output: %r"
                                   % outputs(compositor))

        compositor.spawn_client("%s --size 300x200 --color ff00ff" % CLIENT)
        compositor.ok("wait_mapped 1")
        pump(compositor, first, WIDTH // 2, HEIGHT // 2, MAGENTA,
             "the first window on the first screen")

        # The second output: beside the first one, and with a backdrop of its own
        reply = compositor.ok("add_output %d %d" % SECOND)
        second = [line for line in reply if line.startswith("output ")][0].split()[1]
        line = output_line(compositor, second)
        if line != "output %s %dx%d at %d,0 enabled" % (second, SECOND[0],
                                                        SECOND[1], WIDTH):
            raise fx.ScenarioError("the second output is %r, not beside the first "
                                   "one at %d,0" % (line, WIDTH))

        # ...the wallpaper, not black: a bare scene is black, the backdrop is what
        # says something drew this output at all
        pump(compositor, second, SECOND[0] - 2, SECOND[1] - 2, BACKGROUND,
             "the wallpaper on the second output")
        check(compositor.dump(second), 1, 1, BACKGROUND,
              "the corner of the second output")

        # A window placed with the pointer over the second output lands there and
        # fills it, because it is the only window on that screen
        compositor.ok("pointer %d %d" % (WIDTH + 100, 100))
        compositor.spawn_client("%s --size 200x150 --color 0000ff" % CLIENT)
        compositor.ok("wait_mapped 2")
        # `place` is the rule a new window goes through in a session; under the
        # fixture the scenario asks for it, because there the client picks its
        # own geometry
        compositor.ok("place 2")
        screen = pump(compositor, second, SECOND[0] - 4, 4, BLUE,
                      "the window placed on the second output")
        check(screen, 4, SECOND[1] - 4, BLUE,
              "the same window at the far corner of its screen")
        check(compositor.dump(first), WIDTH // 2, HEIGHT // 2, MAGENTA,
              "the first window, with the second one on the other screen")

        # A third window joins it: the newest arrival is the master column, the
        # window before it the stack, and each of them is one colour
        compositor.spawn_client("%s --size 200x150 --color ffff00" % CLIENT)
        compositor.ok("wait_mapped 3")
        compositor.ok("place 3")
        master = 352  # 0.55 of the second output's width, the default mfact
        tiled = pump(compositor, second, 4, SECOND[1] // 2, YELLOW,
                     "the master column on the second output")
        check(tiled, master + 4, SECOND[1] // 2, BLUE,
              "the stacked window beside it")
        check(compositor.dump(first), WIDTH // 2, HEIGHT // 2, MAGENTA,
              "the first screen, with two windows on the second")

        # Click to focus, across the seam, both ways
        compositor.ok("pointer_press %d %d left" % (WIDTH + master + 100,
                                                    SECOND[1] // 2))
        if compositor.ok("focused")[-1].strip() != "focused 2":
            raise fx.ScenarioError("a click on the second screen does not focus "
                                   "the window under it: %r"
                                   % compositor.ok("focused"))
        compositor.ok("pointer_press %d %d left" % (WIDTH + 10, 10))
        if compositor.ok("focused")[-1].strip() != "focused 3":
            raise fx.ScenarioError("a second click on the second screen does not "
                                   "move the focus: %r"
                                   % compositor.ok("focused"))

        # ...and the keys go where the click went: fullscreen covers the screen
        # the window is on, so the stack's blue goes with it
        compositor.ok("key super+shift+f")
        full = pump(compositor, second, master + 4, SECOND[1] // 2, YELLOW,
                    "the focused window fullscreen on the second output")
        check(full, SECOND[0] - 4, SECOND[1] - 4, YELLOW,
              "fullscreen over the whole second output")
        check(compositor.dump(first), WIDTH // 2, HEIGHT // 2, MAGENTA,
              "the first screen while the second one is fullscreen")
        compositor.ok("key super+shift+f")
        pump(compositor, second, master + 4, SECOND[1] // 2, BLUE,
             "the stacked window back, out of fullscreen")

        # The monitor is set to its own mode: the tiling follows the new box, and
        # the wallpaper reaches the new edge (a backdrop made for the old box
        # leaves the strip it did not cover black)
        reply = compositor.ok("output_mode %s %d %d" % (second, WIDER[0], WIDER[1]))
        line = [line for line in reply if line.startswith("output ")][0]
        if line != "output %s %dx%d at %d,0" % (second, WIDER[0], WIDER[1], WIDTH):
            raise fx.ScenarioError("the mode set gives %r, not %dx%d beside the "
                                   "first output" % (line, WIDER[0], WIDER[1]))
        wider = pump(compositor, second, WIDER[0] - 4, WIDER[1] - 4, BLUE,
                     "the stacked window in the wider box")
        check(wider, 4, WIDER[1] - 4, YELLOW,
              "the master column in the wider box")
        check(compositor.dump(first), WIDTH // 2, HEIGHT // 2, MAGENTA,
              "the first screen, the second one wider")

        compositor.ok("workspace 3")
        empty = pump(compositor, second, WIDER[0] - 4, WIDER[1] - 4, BACKGROUND,
                     "the wallpaper at the new edge of the second output")
        check(empty, 4, 4, BACKGROUND, "the wallpaper at its old corner")
        compositor.ok("workspace 1")
        pump(compositor, second, WIDER[0] - 4, WIDER[1] - 4, BLUE,
             "the windows back after the empty workspace")

        # The cable out: the windows it had are tiled on the screen that is left,
        # the newest still the master and the other two stacked in their order
        compositor.ok("remove_output %s" % second)
        if len(outputs(compositor)) != 1:
            raise fx.ScenarioError("the removed output is still there: %r"
                                   % outputs(compositor))
        back = pump(compositor, first, WIDTH - 4, HEIGHT - 4, MAGENTA,
                    "the window from the second output, back on the first")
        check(back, 4, 4, YELLOW, "the master column of the first screen")
        check(back, WIDTH - 4, 4, BLUE, "the first stacked row")
        check(back, WIDTH - 4, HEIGHT // 2, MAGENTA,
              "the second stacked row")

        # ...and the keyboard still reaches the window that has the focus
        compositor.ok("key super+shift+f")
        if pixel(compositor.dump(first), 4, 4) != YELLOW:
            raise fx.ScenarioError("the focused window does not go fullscreen "
                                   "after the output it was on went away: %r"
                                   % pixel(compositor.dump(first), 4, 4))

    print("multi_output: a second output gets its own wallpaper and windows, "
          "follows a mode change, and gives its windows back when it goes away")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("multi_output", main))
