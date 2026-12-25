#!/usr/bin/env python3
"""Fullscreen, from a keybinding and from the client's own request.

A floating 200x150 window at the output's corner is the subject, and the pixels
say everything a fullscreen state has to do:

* the border is on its right edge before it, and gone when it covers the screen —
  a fullscreen window draws no frame, so the pixel that was the focused colour is
  the window's own red;
* the window reaches the output's corners, which a window that was only raised
  would not;
* unfullscreening puts it back at 200x150 where it was, border included — the
  state is undone, not re-laid-out;
* the box in `state` is the same after every round trip: a return that takes
  the bar's height off the restore box a second time would shrink it, which
  the first round trip alone did not make visible.

Then the same two moves from the other side: the client asks through
`xdg_toplevel.set_fullscreen` (its control channel's `fullscreen on|off`, the way
a video player does), and the compositor answers with a configure either way.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 200, 150

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
FOCUSED = (0, 84, 120)

CONFIG = """\
bind super+shift+f = fullscreen
# A frame and rounded corners to lose when the window becomes the screen. The
# window is the only tiled one, so the frame has to be asked for
border = 4
radius = 24
smart_border = 0
"""


def pump(compositor, x, y, want, what):
    """The settled frame in which one pixel is what the scenario means."""
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        compositor.ok("settle")
        frame = compositor.dump("-")
        if pixel(frame, x, y) == tuple(want):
            return frame
    raise fx.ScenarioError("%s: (%d, %d) never became %r" % (what, x, y, want))


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError("fullscreen: " + message)


def state_box(compositor):
    """Client 1's box in `state`; `layout float` forces the arrange that writes
    the file, since a fullscreen toggle alone writes it through the state path
    but a fresh map may not have arranged yet."""
    compositor.ok("layout float")
    compositor.ok("settle")
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        lines = file.read().splitlines()
    for line in lines:
        fields = line.split()
        if len(fields) > 2 and fields[0] == "client" and fields[1] == "1":
            at = fields.index("geom")
            x, y = (int(v) for v in fields[at + 1].split(","))
            width, height = (int(v) for v in fields[at + 2].split("x"))
            return x, y, width, height
    raise fx.ScenarioError("fullscreen: client 1 is not in state: %s"
                           % "\n".join(lines))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff0000"
                                % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 1")

        box_before = state_box(compositor)
        before = pump(compositor, 100, 75, RED, "the window before fullscreen")
        check_pixel(before, WIN_W + 3, 75, "its border before fullscreen",
                    want=FOCUSED)
        check_pixel(before, 400, 300, "the backdrop beside it",
                    want=BACKGROUND)

        # Super+Shift+f: the window becomes the screen
        compositor.ok("key super+shift+f")
        full = pump(compositor, 400, 300, RED, "the fullscreen window")
        check_pixel(full, WIN_W + 3, 75, "no border when fullscreen", want=RED)
        check_pixel(full, 2, 2, "the fullscreen window's corner", want=RED)
        check_pixel(full, WIDTH - 3, HEIGHT - 3, "the output's far corner",
                    want=RED)

        # ...and back: the box it had, with its frame
        compositor.ok("key super+shift+f")
        undone = pump(compositor, 400, 300, BACKGROUND,
                      "the window after unfullscreening")
        check_pixel(undone, 100, 75, "the window back where it was", want=RED)
        check_pixel(undone, WIN_W + 3, 75, "its border is back", want=FOCUSED)
        box = state_box(compositor)
        expect(box == box_before,
               "the first return from fullscreen changed the box: %r, was %r"
               % (box, box_before))

        # The client's own request, and its own way out of it
        compositor.client_command("fullscreen on")
        asked = pump(compositor, 400, 300, RED,
                     "the window the client made fullscreen")
        check_pixel(asked, WIN_W + 3, 75, "no border after the client asked",
                    want=RED)

        compositor.client_command("fullscreen off")
        left = pump(compositor, 400, 300, BACKGROUND,
                    "the window after the client left fullscreen")
        check_pixel(left, 100, 75, "back where it was again", want=RED)
        check_pixel(left, WIN_W + 3, 75, "its border came back with it",
                    want=FOCUSED)
        box = state_box(compositor)
        expect(box == box_before,
               "the client's return changed the box: %r, was %r"
               % (box, box_before))

        # Two more round trips on the key: the bar's room is taken once and the
        # restore box keeps it, not once per return
        for round in range(2):
            compositor.ok("key super+shift+f")
            pump(compositor, 400, 300, RED,
                 "the window fullscreen again (%d)" % (round + 2))
            compositor.ok("key super+shift+f")
            pump(compositor, 400, 300, BACKGROUND,
                 "the window back again (%d)" % (round + 2))
            box = state_box(compositor)
            expect(box == box_before,
                   "return %d from fullscreen changed the box: %r, was %r"
                   % (round + 2, box, box_before))

    print("fullscreen: a keybinding and the client's request both cover and "
          "restore")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("fullscreen", main))
