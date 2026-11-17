#!/usr/bin/env python3
"""`border_unfocused`: the colour of the ring on the window nobody is using.

The border is what says which window has the focus, so the focused one has had a
colour of its own from the start — `gradient_from`/`gradient_to` when the gradient
is on, `#005577` when it is not. The other side was a constant in the code, the
same `#444444` the gradient's resting stop defaults to, and a session could not
say what "not the window in use" looks like. It is one solid colour and not a
second gradient: the focus is what the ring is for.

* the default is the grey it always was, so a file that says nothing keeps the
  picture it had;
* `border_unfocused = #ff8800` moves the resting ring and leaves the focused one
  alone — a colour that painted both sides would say nothing about the focus;
* the live file does it too: the same key edited in
  `$XDG_RUNTIME_DIR/wet/settings` repaints the windows that are already on screen.
  A colour is not a thing a window is arranged for, so nothing about it may wait
  for the next window to map.

What it catches: a key that parses and does nothing, a colour applied to both
sides of the focus, a repaint that only reaches windows mapped afterwards, a
default that moved, and a `settings` file that drops a key the struct has.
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

FOCUSED = (0, 84, 120)
GREY = (68, 68, 68)
ORANGE = (255, 136, 0)
BLUE = (0, 136, 255)

# `border = 8` is wide enough to read in a pixel. The two windows are tiled side
# by side: the newest is the master column and has the focus, so its ring is at
# x=4 and the stack's is at x=443 — the same numbers `smart_border` reads, and for
# the same layout
CONFIG = """\
border = 8
"""


def write_config(path, text=CONFIG):
    with open(path, "w") as file:
        file.write(text)


def near(got, want, tolerance):
    return all(abs(a - b) <= tolerance for a, b in zip(got, want))


def pump(compositor, x, y, want, what, timeout=10, tolerance=0):
    deadline = time.monotonic() + timeout
    frame = None
    while time.monotonic() < deadline:
        compositor.ok("settle")
        frame = compositor.dump("-")
        if near(pixel(frame, x, y), want, tolerance):
            return frame
    raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                           % (what, x, y, pixel(frame, x, y), want))


def settings_lines(compositor):
    path = os.path.join(compositor.runtime, "wet", "settings")
    with open(path) as file:
        return [line for line in file.read().splitlines()
                if not line.startswith("#")]


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    write_config(path)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for size in ("300x200", "200x150"):
            compositor.spawn_client("%s --size %s --color ff00ff"
                                    % (CLIENT, size), control=True)
        compositor.ok("wait_mapped 2")
        compositor.ok("layout tile")

        # The picture this compositor has always drawn: blue for the window in
        # use, grey for the other one
        frame = pump(compositor, 4, HEIGHT // 2, FOCUSED,
                     "the master's border", tolerance=2)
        if not near(pixel(frame, 443, HEIGHT // 2), GREY, 2):
            raise fx.ScenarioError("the default resting border is %r, not %r"
                                   % (pixel(frame, 443, HEIGHT // 2), GREY))

        # A file that names another colour: the resting ring moves and the
        # focused one does not. The config file is read by `reload`
        write_config(path, CONFIG + "border_unfocused = #ff8800\n")
        compositor.ok("reload")
        frame = pump(compositor, 443, HEIGHT // 2, ORANGE,
                     "the resting border the file named", tolerance=2)
        if not near(pixel(frame, 4, HEIGHT // 2), FOCUSED, 2):
            raise fx.ScenarioError("the focused border followed the resting "
                                   "colour: %r" % (pixel(frame, 4, HEIGHT // 2),))
        # ...and the settings file, which is the dump of what is in effect, says
        # so: the value is one of the fields copied into that dump by hand
        lines = settings_lines(compositor)
        if "border_unfocused = #ff8800" not in lines:
            raise fx.ScenarioError("the settings do not carry the colour: %s"
                                   % lines)

        # The live file: an edit repaints the windows that are already there, and
        # not only the next one that maps
        live = os.path.join(compositor.runtime, "wet", "settings")
        # Read first and write after: opening the file for writing truncates it,
        # and a generator reading it from inside the write would see nothing
        lines = settings_lines(compositor)
        with open(live, "w") as file:
            file.write("\n".join("border_unfocused = #0088ff"
                                 if line == "border_unfocused = #ff8800"
                                 else line for line in lines) + "\n")
        pump(compositor, 443, HEIGHT // 2, BLUE,
             "the resting border of a live edit", tolerance=2, timeout=15)

    print("border_unfocused: the resting ring is grey by default, takes the "
          "colour the file names, and repaints on a live edit")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("border_unfocused", main))
