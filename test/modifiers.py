#!/usr/bin/env python3
"""`mod = alt`, and a binding is the modifiers it names and no others.

dwl has one `MODKEY` macro over the whole key table, and the fork's user config
takes it as Alt with every key still written in full. This scenario is that
shape: the file moves the WM's modifier to Alt, and the defaults move with it,
while a binding the file writes keeps the modifiers it wrote — including a
binding with no WM modifier at all, which is how dwl spells a key that only
works with Ctrl.

The assertions are each one property of the match:

* `key 2` is Alt+2, so the defaults followed `mod` (they are written with Super);
* `key shift+2` is refused: the modifiers are matched as a whole, so Alt+Shift+2
  is a key and Shift+2 is not — a lookup that ignored the modifiers would take
  the workspace here;
* `key alt+ctrl+t` reaches the file's `bind alt+ctrl+t`;
* `key ctrl+t` is refused, the same binding without the Alt it asked for;
* `key ctrl+shift+e` runs the file's `bind ctrl+shift+e`, and the window is on
  screen — a binding that needs no WM modifier is still a binding;
* and the file's `bind alt+Return` is the key on Alt+Return, not the default
  `Return = zoom` the `mod` line moved onto it — the file is read before `mod`
  moves the defaults, so the two are the same key only afterwards, and a default
  that kept the key would be the binding a person thinks is broken.

A second compositor is started from a file that names a modifier no keyboard
has: the whole file is refused with a line naming the word, and the compositor
runs on its defaults, which is what makes a typo a message instead of a key that
quietly does nothing.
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
WIN_W, WIN_H = 120, 100

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
BLUE = (0, 0, 255)


def write_config(directory, lines):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("".join(line + "\n" for line in lines))
    return path


def find(frame, colour):
    """Whether the capture has this colour anywhere: a window the WM spawned is
    somewhere in the layout, and where is the layout's business."""
    for y in range(0, HEIGHT, 2):
        for x in range(0, WIDTH, 2):
            if pixel(frame, x, y) == colour:
                return True
    return False


def refused(compositor, key, what):
    """The channel refuses this key, and says so instead of doing something."""
    try:
        compositor.ok("key %s" % key)
    except fx.ScenarioError as error:
        if "is not handled" not in str(error):
            raise
        return
    raise fx.ScenarioError("%s: `key %s` was handled" % (what, key))


def workspace(compositor):
    for line in compositor.ok("workspace"):
        if line.startswith("workspace "):
            return int(line.split()[1])
    raise fx.ScenarioError("workspace: no answer")


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = write_config(directory, [
        "mod = alt",
        # The spawned window is found by its border, and it is the only one
        "smart_border = 0",
        "bind ctrl+shift+e = spawn %s --size %dx%d --color ff0000"
        % (CLIENT, WIN_W, WIN_H),
        # The default `Return = zoom` is on this key once `mod` has moved it
        "bind alt+Return = spawn %s --size 90x70 --color 0000ff" % CLIENT,
        "bind alt+ctrl+t = workspace 4",
        # A key with no modifier at all: the channel cannot press it (its `key`
        # always starts from the WM's modifier unless it names the modifiers),
        # but the file is applied as a whole, so a parser that refused a bare
        # key would take every other key in this file with it
        "bind XF86AudioMute = workspace 5",
    ])

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # The defaults, moved to Alt by `mod`
        compositor.ok("key 2")
        if workspace(compositor) != 2:
            raise fx.ScenarioError("key 2: the defaults did not follow `mod`")
        compositor.ok("key 1")
        if workspace(compositor) != 1:
            raise fx.ScenarioError("key 1: no way back")
        refused(compositor, "shift+2",
                "Shift+2 is not Alt+Shift+2, and not a key on its own")

        # A file binding, with the modifiers it asked for and only those
        compositor.ok("key alt+ctrl+t")
        if workspace(compositor) != 4:
            raise fx.ScenarioError("key alt+ctrl+t: not the file's binding")
        refused(compositor, "ctrl+t", "the file's binding without its Alt")
        compositor.ok("key 1")

        # A binding with no WM modifier at all
        compositor.ok("key ctrl+shift+e")
        frame = None
        for _ in range(100):
            compositor.ok("settle")
            frame = compositor.dump("-")
            if pixel(frame, 100, 75) == RED:
                break
        else:
            raise fx.ScenarioError("key ctrl+shift+e: nothing was drawn")
        check_pixel(frame, 100, 75, "the window ctrl+shift+e ran", want=RED)
        # The border is outside the window, and the window is at the output's
        # corner, so the focused colour is on its right edge
        check_pixel(frame, WIN_W + 1, 50, "the spawned window's border",
                    want=(0, 84, 120))

        # A file line on a key the defaults have too: `mod = alt` moves the default
        # `Return = zoom` onto Alt+Return, and the file binds that key itself. The
        # file wins, so what comes up is its spawn and not a zoom
        compositor.ok("key return")
        for _ in range(100):
            compositor.ok("settle")
            frame = compositor.dump("-")
            if find(frame, BLUE):
                break
        else:
            raise fx.ScenarioError("key return: the file's binding did not run, "
                                   "so the default `Return = zoom` still has the "
                                   "key `mod` moved it to")

    # A file that names a modifier no keyboard has: refused, and the compositor
    # keeps its defaults (Super+Escape is still a key, Alt+Escape is not)
    os.environ["NEW_WM_CONFIG"] = write_config(directory, [
        "mod = hyper",
        "bind hyper+q = quit",
    ])
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        with open(compositor.log_path, "r", errors="replace") as log:
            text = log.read()
        if "unknown modifier 'hyper'" not in text:
            raise fx.ScenarioError("the bad modifier was not reported: %s"
                                   % compositor.log_tail())
        # The defaults survived the refused file: Super+q is a key, Alt+q is not
        compositor.ok("key q")
        refused(compositor, "alt+q", "the file's modifier was applied anyway")
        check_pixel(compositor.dump("-"), 100, 75, "the fixture after the "
                    "refused file", want=BACKGROUND)

    print("modifiers: `mod` moves the defaults, and a binding is the "
          "modifiers it names")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("modifiers", main))
