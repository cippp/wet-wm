#!/usr/bin/env python3
"""Sloppy focus: the pointer entering a window gives it the keyboard.

`sloppy_focus = 1` is dwl's `sloppyfocus`: no click, and no raising — the pointer
says what the keys type into, and nothing about which window covers which. Off
is the default, and it is the rule that a pointer crossing a window is not a
decision about the keyboard.

Two floats, one over the other, so both halves of that are visible at once: the
one underneath has a strip of its own on the left, and every pixel of the overlap
belongs to the one on top. The keyboard is read the way a person reads it — the
window paints a colour when a key reaches it (`--key-color` of the test client) —
so what is asserted is where the key went and not what a command answered. The
window that has the focus is also the one `focused` names, which is what catches
a focus that moved without the keyboard following it.

What it also covers, each a way this goes wrong:

* `sloppy_focus = 0` is the same pointer and the same windows, and the focus does
  not move: the file's line is the whole difference;
* a title bar is the frame this WM draws and not the window under the pointer:
  hovering the bar of the float underneath leaves the focus where it was, while
  its body is a hover like any other;
* a launcher that has the keyboard keeps it — the pointer crossing a window
  underneath it does not take the keyboard out of a menu;
* and the hover never raises: the float that takes the focus stays under the one
  it was under, which is the pixel in the overlap.

What it catches: a `process_cursor_motion_at()` that gives the focus through
`wm_set_focus()` (the raise shows up as the overlap changing colour), a hover
that ignores `titlebar_at()` or `focus_layer`, and a `sloppy_focus` that is read
from the file and never acted on.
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

# Two floats of the same size, the second overlapping the first by a corner
WIN_W, WIN_H = 300, 300
A_X, A_Y = 60, 60
B_X, B_Y = 260, 260

# A point of A the window on top does not cover, the middle of the overlap, and a
# point of B alone
A_ONLY = (A_X + 90, A_Y + 140)
OVERLAP = (B_X + 40, B_Y + 40)
B_ONLY = (B_X + 240, B_Y + 240)

RED = (0xff, 0x00, 0x00)
GREEN = (0x00, 0xff, 0x00)
YELLOW = (0xff, 0xff, 0x00)
WALLPAPER = (0xff, 0xff, 0xff)

# The launcher in the bottom-right corner: 50 px off both edges
LAYER_W, LAYER_H, MARGIN = 200, 100, 50
LAYER_X = WIDTH - MARGIN - LAYER_W
LAYER_Y = HEIGHT - MARGIN - LAYER_H
LAYER_MID = (LAYER_X + LAYER_W // 2, LAYER_Y + LAYER_H // 2)
LAYER = (0x40, 0x40, 0x40)
LAYER_KEY = (0xff, 0x00, 0xff)

TITLEBAR_HEIGHT = 30
# A third window, mapped while the title bars are on: the bar is built when the
# window is, and a reload does not build one
C_X, C_Y, C_W, C_H = 450, 60, 200, 200
C_TITLEBAR = (C_X + C_W // 2, C_Y - TITLEBAR_HEIGHT // 2)
C_BODY = (C_X + C_W // 2, C_Y + C_H // 2)

# Escape, in the evdev codes the seat carries: the WM binds nothing to it, so a
# key that arrives is a key the client sees
ESCAPE = 1

CONFIG = """\
layout = float
border = 0
gaps = 0
sloppy_focus = 1
"""

# The same file with the one line taken out: the default is a focus the click
# decides. It is the config the scenario starts from, because a client keeps the
# colour its key painted, and each colour below is checked once
CLICK_TO_FOCUS = CONFIG.replace("sloppy_focus = 1\n", "")

# ...and the one with the title bars, so the frame of a float is a place to hover
# ...and the one with the title bars: a window that floats from the map is the one
# a bar is for, and a reload does not build one for a window that is already there
WITH_TITLEBARS = """\
layout = float
rule = umbrella-toplevel * float
border = 0
gaps = 0
sloppy_focus = 1
titlebar = float
titlebar_height = %d
""" % TITLEBAR_HEIGHT


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def write_config(path, text=CONFIG):
    with open(path, "w") as file:
        file.write(text)


def focused(compositor):
    """The window the keyboard is on, as the compositor says."""
    for line in compositor.ok("focused"):
        if line.startswith("focused "):
            return int(line.split()[1])
    raise fx.ScenarioError("the compositor did not say what has the focus: %s"
                           % compositor.log_tail())


def press_key(compositor):
    """A key, and the frame the surface that has the keyboard drew for it.

    `commit` answers at that surface's next commit, and it is armed before the
    key goes out, so the wait cannot miss the commit the key produces.
    """
    compositor.ok("key_send %d commit" % ESCAPE)
    compositor.ok("settle")
    return compositor.dump("-")


def layer_command():
    return ("%s --layer-shell --layer overlay --anchor bottom-right"
            " --margin %d --size %dx%d --color %02x%02x%02x"
            " --key-color %02x%02x%02x --keyboard-interactive exclusive"
            % ((CLIENT, MARGIN, LAYER_W, LAYER_H) + LAYER + LAYER_KEY))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    write_config(path, CLICK_TO_FOCUS)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("set_wallpaper solid ffffff")
        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      " --key-color 00ff00" % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (A_X, A_Y))
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                      " --key-color ffff00" % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        compositor.ok("move 2 %d %d" % (B_X, B_Y))
        compositor.ok("focus 2")
        compositor.ok("settle")

        # --- the default: the pointer crossing a window decides nothing --
        expect(focused(compositor) == 2,
               "the focus does not start on the window on top, it is on %d"
               % focused(compositor))
        compositor.ok("pointer %d %d" % B_ONLY)
        compositor.ok("pointer %d %d" % A_ONLY)
        expect(focused(compositor) == 2,
               "a pointer alone moved the focus with sloppy_focus at its "
               "default 0: it is on %d" % focused(compositor))
        keys = press_key(compositor)
        check_pixel(keys, A_ONLY[0], A_ONLY[1],
                    "the window the pointer crossed", want=RED)
        check_pixel(keys, B_ONLY[0], B_ONLY[1],
                    "the window the click had put in use", want=YELLOW)

        # --- a hover gives the keyboard, and does not raise --------------
        write_config(path)
        compositor.ok("reload")
        compositor.ok("focus 2")
        compositor.ok("settle")
        # The overlap as the hover finds it: the window on top has been painted
        # by the key above, and a raise is what would change this pixel
        top = fx.pixel(compositor.dump("-"), *OVERLAP)
        compositor.ok("pointer %d %d" % A_ONLY)
        compositor.ok("settle")
        expect(fx.pixel(compositor.dump("-"), *OVERLAP) == top,
               "the window the pointer entered came over the one it was under: "
               "the overlap is %r, not %r"
               % (fx.pixel(compositor.dump("-"), *OVERLAP), top))
        expect(focused(compositor) == 1,
               "the pointer over the window underneath left the focus on %d"
               % focused(compositor))
        keys = press_key(compositor)
        check_pixel(keys, A_ONLY[0], A_ONLY[1],
                    "the window the pointer entered", want=GREEN)

        # --- a title bar is not a hover over the window -----------------
        write_config(path, WITH_TITLEBARS)
        compositor.ok("reload")
        compositor.ok("spawn_client %s --size %dx%d --color ff00ff"
                      % (CLIENT, C_W, C_H))
        compositor.ok("wait_mapped 3")
        compositor.ok("move 3 %d %d" % (C_X, C_Y))
        compositor.ok("focus 2")
        compositor.ok("settle")
        # The bar is what has to be under this point, so it is read before the
        # hover: a window with no bar there would make the step below empty
        expect(fx.pixel(compositor.dump("-"), *C_TITLEBAR) != WALLPAPER,
               "the title bar is not drawn at %r: the step below would be empty"
               % (C_TITLEBAR,))
        compositor.ok("pointer %d %d" % C_TITLEBAR)
        expect(focused(compositor) == 2,
               "the pointer on the frame of a window took the keyboard: it is "
               "on %d" % focused(compositor))
        compositor.ok("pointer %d %d" % C_BODY)
        expect(focused(compositor) == 3,
               "the body of the same window did not take the keyboard: it is "
               "on %d" % focused(compositor))

        # --- a launcher keeps the keyboard it has -----------------------
        compositor.ok("focus 2")
        compositor.ok("spawn_client " + layer_command())
        compositor.ok("wait_mapped 4")
        compositor.ok("settle")
        crossed = fx.pixel(compositor.dump("-"), *A_ONLY)
        compositor.ok("pointer %d %d" % A_ONLY)
        expect(focused(compositor) == 2,
               "the pointer over a window took the keyboard out of the "
               "launcher: the focus is on %d" % focused(compositor))
        keys = press_key(compositor)
        check_pixel(keys, LAYER_MID[0], LAYER_MID[1],
                    "the launcher that opened", want=LAYER_KEY)
        check_pixel(keys, A_ONLY[0], A_ONLY[1],
                    "the window the pointer crossed under it", want=crossed)

        compositor.ok("signal_client 4 TERM")
        if compositor.process.poll() is not None:
            raise fx.ScenarioError("the compositor exited: %s"
                                   % compositor.log_tail())

    print("sloppy_focus: a hover gives the keyboard without a click and "
          "without raising, and the frames, menus and the default keep theirs")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("sloppy_focus", main))
