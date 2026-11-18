#!/usr/bin/env python3
"""An X11 program is a window like any other.

Before this the compositor was a Wayland one without XWayland: an X11 program had
nowhere to connect, and a session could not run one at all. What Xwayland gives is
a second shell for the same windows — an X11 window arrives as a `wlr_surface` on
a `wlr_xwayland_surface`, with no xdg toplevel to ask for a size, an app_id or a
title — and the question here is whether this WM treats it as a window instead of
a special case.

So the scenario is the one a person runs: start an xterm, see it take the layout's
box, type into it, close it. One property each:

* it is a window the WM knows: `state` has it on workspace 1, tiled, focused, with
  the class as its app_id and the title it was given — the same three words a
  Wayland client shows;
* it is drawn where the layout put it, at the size the layout gave it: the tile is
  the whole output, and the capture is the terminal's background from corner to
  corner;
* the keyboard reaches it: the three keys typed come out of the terminal's own
  pty, in order, which is only possible if the seat's focus is the X11 surface and
  Xwayland was told which X window that surface is (ICCCM's focus is a message,
  not a state the X server can read);
* closing it closes it: `Super+q` is this WM's close, and an X11 window gets
  WM_DELETE_WINDOW from it and exits.

The keys are the evdev codes `key_send` takes (h, i, Return). The xterm runs a
script that reads one line and writes it where the scenario can see it, because
what proves the typing arrived is the text, not the pixels an echo would leave.

Mutations caught: a client that is never made for an X11 surface (the window never
appears, and `wait_mapped` fails); a focus that never activates the X window (the
keys arrive at the surface and the X server's focus is still the root window, so
nothing is typed); a close that goes to the xdg path only (the terminal stays up).

Skipped when the machine has no Xwayland or no xterm: this is the one scenario
that needs a program outside the tree.
"""

import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600

BACKGROUND = (0, 255, 0)
TERMINAL = (255, 0, 0)

# The whole output is the tile: one window, a tiling layout, nothing around it
CONFIG = "layout = tile\nborder = 0\ngaps = 0\nout_gaps = 0\n"

# The keys, as the evdev codes `key_send` takes: h, i, Return
TYPED = (35, 23, 28)
TEXT = "hi"

# A terminal that types one line into a file: the pty's reader, and the proof that
# what was typed arrived in the X11 window
READER = """\
#!/bin/sh
read line
printf %s "$line" > "$1"
cat > /dev/null
"""


def state(compositor):
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        return file.read().splitlines()


def client_line(compositor, id):
    for line in state(compositor):
        if line.startswith("client %d " % id):
            return line
    return None


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def wait_for_text(path):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        if os.path.exists(path):
            with open(path) as file:
                return file.read()
        time.sleep(0.02)
    raise fx.ScenarioError("the terminal never typed: %s does not exist" % path)


def wait_for_close(compositor, id):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        compositor.ok("settle")
        if client_line(compositor, id) is None:
            return
        time.sleep(0.02)
    raise fx.ScenarioError("the closed window is still in the state: %r"
                           % client_line(compositor, id))


def main():
    if shutil.which("Xwayland") is None or shutil.which("xterm") is None:
        print("xwayland: skipped, no Xwayland or xterm on this machine")
        return

    directory = tempfile.mkdtemp()
    reader = os.path.join(directory, "read.sh")
    with open(reader, "w") as file:
        file.write(READER)
    os.chmod(reader, 0o755)
    typed = os.path.join(directory, "typed")

    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # `-bg red` so that the capture says where the window is: the terminal's
        # background and nothing else is that colour on this screen. `-fa` is the
        # font: an xterm without one wants the bitmap fonts of the X11 core font
        # path, which a machine with fontconfig alone does not have
        compositor.spawn_client("xterm -T wetx11 -bg red -fa monospace -fs 12"
                                " -e %s %s" % (reader, typed))
        compositor.ok("wait_mapped 1")

        line = client_line(compositor, 1)
        if line is None:
            raise fx.ScenarioError("the X11 window is not a client: %s"
                                   % state(compositor))
        # By the words and not their positions: the line gained an output and will
        # gain other fields (dialog.py's rule)
        parts = line.split()
        app_id = parts[parts.index("app_id") + 1]
        title = parts[parts.index("title") + 1]
        if app_id.lower() != "xterm" or title != "wetx11":
            raise fx.ScenarioError("the X11 window has the wrong names: %r"
                                   % line)
        if not (" tile " in line and " focused " in line):
            raise fx.ScenarioError("the X11 window is not the tiled, focused "
                                   "one: %r" % line)

        # The layout's box, corner to corner: the tile is the output. Not the
        # first cell of the terminal, which holds its cursor and is drawn in the
        # other colour
        shot = frame(compositor)
        for x, y in ((100, 5), (WIDTH - 5, 5), (WIDTH // 2, HEIGHT // 2),
                     (5, HEIGHT - 5), (WIDTH - 5, HEIGHT - 5)):
            check_pixel(shot, x, y, "the terminal at %d,%d" % (x, y), TERMINAL)

        # The typing arrives in the terminal, which means the seat's focus is the
        # X11 surface and the X server's is the window
        for keycode in TYPED:
            compositor.ok("key_send %d" % keycode)
        got = wait_for_text(typed)
        if got != TEXT:
            raise fx.ScenarioError("the terminal read %r, expected %r"
                                   % (got, TEXT))

        # And the WM's close is the window's: WM_DELETE_WINDOW, which xterm takes
        compositor.ok("key super+q")
        wait_for_close(compositor, 1)

        # The screen is the background again, with nothing left of the window
        check_pixel(frame(compositor), WIDTH // 2, HEIGHT // 2,
                    "the screen after the terminal closed", BACKGROUND)

    print("xwayland: an X11 window is a tiled, focused, closable window")


sys.exit(fx.run("xwayland", main))
