#!/usr/bin/env python3
"""The compositor says which edges of a window are tiled, and stops saying it.

xdg-shell's tiled state is the compositor's half of "you are in a layout": the
client learns that its box is the layout's and not its own to choose. It is not
decoration. foot is the client this was found on: `resize-by-cells` in foot.ini
rounds a window down to its own cell grid, and the option "only applies to
floating windows" — so a window that is never told it is tiled draws a surface up
to a cell short of its tile and leaves the wallpaper showing inside the border.
With the state it fills the tile exactly (test/foot_tiled.py is the capture).

The state is what the *last configure* said, because it lives on the toplevel and
a client acts on the configure it is sent, not on a history. The assertions are
each one transition, and each is the opposite of the one before it, so a state
that is never sent is a failure and not a stale pass:

* a window that takes its place in the layout is told all four edges;
* Super+f floats it, and a floating window is adjacent to nothing: none;
* Super+f again puts it back in the layout: all four again;
* maximize and fullscreen say so with their own states, so the edges are none —
  and a window that fills the screen is not in a grid;
* so does a workspace laid out floating, for every window on it;
* and back to the tiled layout: all four;
* Super and the left button is the other way out of the layout: the press
  floats the window, so the same configure says none — the drag moves it and
  never resizes it, so nothing else would say it.

The client prints what it was told (`--log-states`, umbrella's test client) into
the compositor's log, so the assertions read the protocol and not the pixels.

The mutation is any of the five senders: with `place()` not sending the state the
first assertion reads `none`, and with the floating window not clearing it (or
`arrange()`'s float branch, or the one in `client_set_state`, or the press in
`begin_drag()`) the transition that should say `none` keeps saying
`top bottom left right` — wlroots keeps a configure's state until it is told
otherwise, so nothing clears on its own.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

CONFIG = "border = 4\ngaps = 0\nshadow = 0\nlayout = tile\n"

ALL = "top bottom left right"
NONE = "none"


def last_tiled(compositor):
    """The tiled edges the client was told by the last configure it printed."""
    with open(compositor.log_path, "r", errors="replace") as log:
        lines = [line for line in log.read().splitlines()
                 if "toplevel tiled" in line]
    if not lines:
        raise fx.ScenarioError("the client was never told: %s"
                               % compositor.log_tail())
    return lines[-1].split("toplevel tiled", 1)[1].strip()


def expect(compositor, want, what):
    """Waits for the configure to be delivered: the client reads its socket on
    its own time, so the answer to the command before this one can arrive first.
    """
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        seen = last_tiled(compositor)
        if seen == want:
            return
        compositor.ok("settle")
    raise fx.ScenarioError("%s: the client was told %r, expected %r"
                           % (what, last_tiled(compositor), want))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("spawn_client %s --size 300x200 --color ff0000 "
                      "--log-states" % CLIENT)
        compositor.ok("wait_mapped 1")

        # It maps into the layout, and the configure that places it says so
        expect(compositor, ALL, "a window in the tile layout")

        # Super+f: out of the layout, and nothing is adjacent to it
        compositor.ok("key super+f")
        expect(compositor, NONE, "a floating window")

        # ...and back in
        compositor.ok("key super+f")
        expect(compositor, ALL, "a window back in the layout")

        # Maximize and fullscreen are states of their own: a window that fills
        # the screen is not in a grid, and the edges say nothing about it
        compositor.ok("key super+shift+m")
        expect(compositor, NONE, "a maximized window")
        compositor.ok("key super+shift+m")
        expect(compositor, ALL, "a window back from maximize")

        compositor.ok("key super+shift+f")
        expect(compositor, NONE, "a fullscreen window")
        compositor.ok("key super+shift+f")
        expect(compositor, ALL, "a window back from fullscreen")

        # A floating workspace keeps the boxes the windows have, so nothing is
        # placed — but every window on it is floating, which is worth saying
        compositor.ok("layout float")
        expect(compositor, NONE, "the float layout")

        compositor.ok("layout tile")
        expect(compositor, ALL, "the tile layout again")

        # Super, `drag_float_mod` and the left button: the press takes the
        # window out of the layout, and the drag that follows moves it without
        # ever resizing it, so this configure is the only one that can say it
        compositor.ok("pointer_press 300 300 left super shift")
        expect(compositor, NONE, "a window dragged out of the layout")
        compositor.ok("pointer_motion 320 340")
        compositor.ok("pointer_release left")
        expect(compositor, NONE, "the window after the drag")

    print("tiled_state: the tiled edges are sent with the layout and taken "
          "back with it")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("tiled_state", main))
