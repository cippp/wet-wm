#!/usr/bin/env python3
"""A layer surface takes the pointer and the keyboard: a launcher, not a picture.

`fuzzel` is a layer surface with `keyboard_interactivity = exclusive`: it opens,
it takes the keyboard, and typing in it is the whole point. Nothing of that was
wired up. `client_at()` only ever found a window, so a point over a layer surface
cleared the pointer focus — a click on a menu went to nothing at all — and the
keyboard stayed on the window behind it. The menu drew, and no key or button
reached it: it could not be typed in, clicked, or closed.

Three ways a layer surface gets the keyboard, one per phase:

- `exclusive`: it takes the keyboard as it maps, which is what a launcher
  announces with its first commit (`arrange_layers()`, as at the end of dwl's
  `arrangelayers()`), and a key the WM does not bind arrives in it;
- `on-demand`: it waits for a click. The first key still goes to the window, the
  click gives the surface the keyboard, and the key after the click arrives
  there — which is also how the pointer proves it reached a surface that is not a
  window;
- and when the surface goes away the window has the keyboard again.

The pixels are the assertion. Each surface paints the colour of the input it
received (`--key-color`, `--click-color`), so the wrong recipient is a surface
still in its own colour. What it catches: a `layer_surface_at()` that finds
nothing (the click lands on the wallpaper, the surface stays grey and the focus
never moves), an exclusive focus that is not taken at map (the key goes to the
window and the menu stays grey), a focus that is not given back when the surface
goes (the last key goes nowhere, and the window never turns blue), and a click
that does not move the keyboard (the on-demand surface never turns red).
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_X, WIN_Y, WIN_W, WIN_H = 100, 200, 300, 200
WIN_MID = (WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2)
# A launcher in the bottom-right corner: 50 px off both edges
LAYER_W, LAYER_H, MARGIN = 200, 100, 50
LAYER_X = WIDTH - MARGIN - LAYER_W
LAYER_Y = HEIGHT - MARGIN - LAYER_H
LAYER_MID = (LAYER_X + LAYER_W // 2, LAYER_Y + LAYER_H // 2)

WINDOW = (0x20, 0x20, 0x20)
WINDOW_KEY = (0x00, 0x00, 0xff)
LAYER = (0x40, 0x40, 0x40)
LAYER_KEY = (0xff, 0x00, 0x00)
LAYER_CLICK = (0x00, 0xff, 0xff)
WALLPAPER = (0xff, 0xff, 0xff)

# Escape, in the evdev codes the seat carries: the WM binds nothing to it, so a
# key that arrives is a key the client sees
ESCAPE = 1


def layer_command(interactivity):
    return ("%s --layer-shell --layer overlay --anchor bottom-right"
            " --margin %d --size %dx%d --color %02x%02x%02x --key-color %02x%02x%02x"
            " --click-color %02x%02x%02x --keyboard-interactive %s"
            % ((CLIENT, MARGIN, LAYER_W, LAYER_H) + LAYER + LAYER_KEY
               + LAYER_CLICK + (interactivity,)))


def settle_until(compositor, point, want, what, tries=200):
    """Frames until the pixel is what the frame after the change has to show.

    A client that leaves is noticed when the compositor reads its disconnect,
    which is a moment after the signal: the picture is what says it happened.
    """
    for _ in range(tries):
        compositor.ok("settle")
        image = compositor.dump("-")
        got = fx.pixel(image, *point)
        if got == want:
            return image
        time.sleep(0.01)
    raise fx.ScenarioError("%s: %r is %r, never %r"
                           % (what, point, got, want))


def press_key(compositor, client_id, what):
    """A key, and the frame the surface that has the keyboard drew for it.

    `commit` answers at that surface's next commit, and the compositor arms the
    wait *before* it sends the key: a separate `wait_committed` is the race the
    channel's own note describes — the commit the key produces can reach the
    compositor between the reply and the next command, and the wait would then be
    for a commit that has already happened (on a loaded machine, for one that
    never comes). `client_id` is not sent: it is the assertion's subject, and the
    keyboard is what decides who the key reaches.
    """
    compositor.ok("key_send %d commit" % ESCAPE)
    compositor.ok("settle")
    return compositor.dump("-")


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = os.path.join(directory, "config")
    with open(os.environ["NEW_WM_CONFIG"], "w") as file:
        file.write("# the defaults: floating windows\n")

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("set_wallpaper solid ffffff")
        # The window paints blue when a key reaches it, and grey otherwise
        compositor.ok("spawn_client %s --size %dx%d --color %02x%02x%02x"
                      " --key-color %02x%02x%02x"
                      % ((CLIENT, WIN_W, WIN_H) + WINDOW + WINDOW_KEY))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("focus 1")
        compositor.ok("settle")

        # The launcher takes the keyboard as it opens, with no click first
        compositor.ok("spawn_client " + layer_command("exclusive"))
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        exclusive = press_key(compositor, 2, "the launcher")

        # It closes: the keyboard goes back to the window it was opened over
        compositor.ok("signal_client 2 TERM")
        settle_until(compositor, LAYER_MID, WALLPAPER,
                     "the launcher that closed")
        back = press_key(compositor, 1, "the window")

        # A panel that asks for the keyboard on demand: not before the click
        compositor.ok("spawn_client " + layer_command("on-demand"))
        compositor.ok("wait_mapped 3")
        compositor.ok("settle")
        before_click = press_key(compositor, 1, "the window")

        # The click: the pointer reaches the surface, and with it the keyboard
        reply = compositor.channel.line("pointer %d %d" % LAYER_MID)
        if reply.strip() != "OK pointer 0 surface 1 layer 3":
            raise fx.ScenarioError("the pointer over the panel: %r"
                                   % reply.strip())
        # The click arms the wait the same way: the panel's own commit is the
        # frame, and it is armed before the button goes out
        compositor.ok("pointer_press %d %d left commit" % LAYER_MID)
        compositor.ok("pointer_release left")
        compositor.ok("settle")
        clicked = compositor.dump("-")
        typed = press_key(compositor, 3, "the panel")

    # The launcher, in the corner, red: the key arrived in it
    check_pixel(exclusive, LAYER_MID[0], LAYER_MID[1],
                "the launcher that took the keyboard", want=LAYER_KEY)
    check_pixel(exclusive, WIN_MID[0], WIN_MID[1],
                "the window behind it, which kept the key", want=WINDOW)

    # The window has the keyboard again, and the corner is wallpaper again
    check_pixel(back, WIN_MID[0], WIN_MID[1],
                "the window after the launcher closed", want=WINDOW_KEY)
    check_pixel(back, LAYER_MID[0], LAYER_MID[1],
                "where the launcher was", want=WALLPAPER)

    # The panel was not given the keyboard by merely opening: the window was
    # still typing. Both are what the first key left them
    check_pixel(before_click, LAYER_MID[0], LAYER_MID[1],
                "the panel before the click", want=LAYER)
    check_pixel(before_click, WIN_MID[0], WIN_MID[1],
                "the window before the click", want=WINDOW_KEY)

    # The click arrived in the panel, and the key after it too
    check_pixel(clicked, LAYER_MID[0], LAYER_MID[1],
                "the panel the pointer clicked", want=LAYER_CLICK)
    check_pixel(typed, LAYER_MID[0], LAYER_MID[1],
                "the panel that took the keyboard from the click", want=LAYER_KEY)

    print("layer_input: a layer surface takes the pointer and the keyboard")


sys.exit(fx.run("layer_input", main))
