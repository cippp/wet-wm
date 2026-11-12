#!/usr/bin/env python3
"""dwl's `setmfact`, `incnmaster` and `zoom`, seen as where the pixels are.

Three windows, three colours, one column: the layout is a function from the
master column's share of the width to which window owns a pixel, so the
assertions are pixels at fixed points and each one names the window that should
be there. The master is the newest window — the list the layout reads is newest
first — and the stack is the rest in order, so a scenario that spawns red, green
and blue knows which is where before it looks.

* the default 0.55: blue in the master column, green above red on the right;
* `key l` (+5%): the point that was green is blue, the column moved;
* `key h` twice: 0.50, and the point that was blue is green — the step is
  symmetric and the fraction is a fraction of the output, not a pixel count;
* twenty `key l`: the column stops at dwl's 0.90 and the stack keeps its width,
  which is the clamp and not a column that ate the screen;
* `key i`: two windows in the master column, one above the other, and the stack
  full height beside it;
* `key d`: back to one;
* `key return` on the bottom of the stack (`focus 1`): red takes the master
  column, and the second press passes it on to blue — the key walks the stack,
  as dwl's zoom() does.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 300, 200

RED = (255, 0, 0)
GREEN = (0, 255, 0)
BLUE = (0, 0, 255)


def window(compositor, colour, what):
    """Spawns a window of one colour and tiles it with the others."""
    compositor.spawn_client("%s --size %dx%d --color %s"
                            % (CLIENT, WIN_W, WIN_H, colour))
    compositor.ok("layout tile")
    compositor.ok("settle")
    return compositor.dump("-")


def press(compositor, key, times=1):
    for _ in range(times):
        compositor.ok("key %s" % key)
    compositor.ok("settle")
    return compositor.dump("-")


def expect(frame, points, what):
    """Every (x, y, colour) in one picture, named by what it should be."""
    for x, y, colour in points:
        try:
            check_pixel(frame, x, y, what, want=colour)
        except fx.ScenarioError as error:
            raise fx.ScenarioError("%s: %s" % (what, error))


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = os.path.join(directory, "config")
    with open(os.environ["NEW_WM_CONFIG"], "w") as file:
        file.write("# the defaults: mfact 0.55, nmaster 1\n")

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        window(compositor, "ff0000", "red")
        window(compositor, "00ff00", "green")
        frame = window(compositor, "0000ff", "blue")

        # 0.55 of 800: the master column is 440 px wide
        expect(frame, [(100, 100, BLUE), (500, 100, GREEN), (500, 400, RED)],
               "the default split")

        # +5%: 480, so the pixel at 460 changed hands
        frame = press(compositor, "l")
        expect(frame, [(460, 100, BLUE), (500, 100, GREEN)],
               "setmfact +5")

        # -5% twice: 400
        frame = press(compositor, "h", 2)
        expect(frame, [(390, 100, BLUE), (410, 100, GREEN)],
               "setmfact -5 twice")

        # The clamp: dwl's 0.90, which leaves 80 px of stack
        frame = press(compositor, "l", 20)
        expect(frame, [(700, 100, BLUE), (740, 100, GREEN)],
               "setmfact clamps at 0.90")

        # ...and back to 0.50, eight steps down from the clamp
        frame = press(compositor, "h", 8)
        expect(frame, [(410, 100, GREEN)],
               "setmfact back to 0.50")

        # Two windows in the master column: blue above green, red beside them
        frame = press(compositor, "i")
        expect(frame, [(100, 100, BLUE), (100, 400, GREEN), (500, 300, RED)],
               "incnmaster +1")

        frame = press(compositor, "d")
        expect(frame, [(100, 100, BLUE), (100, 400, BLUE), (500, 100, GREEN),
                       (500, 400, RED)],
               "incnmaster -1")

        # zoom: the bottom of the stack takes the master column, and the press
        # after it passes the column on instead of doing nothing
        compositor.ok("focus 1")
        frame = press(compositor, "return")
        expect(frame, [(100, 100, RED), (500, 100, BLUE), (500, 400, GREEN)],
               "zoom on the stack")
        frame = press(compositor, "return")
        expect(frame, [(100, 100, BLUE), (500, 100, RED), (500, 400, GREEN)],
               "zoom again, from the master")

    print("master: mfact, nmaster and zoom move the column, and the pixels say "
          "where it is")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("master", main))
