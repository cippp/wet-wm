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
  corner — *and the X server agrees*, which is a different claim: `xwininfo` reads
  the window's own geometry, so this is the configure arriving and not only the
  scene drawing the surface where it looks good;
* it is the active window as X11 means it: `xprop -root _NET_ACTIVE_WINDOW` names
  it, which is the property the WM sets from the focus it gave the window;
* the keyboard reaches it: the three keys typed come out of the terminal's own
  pty, in order, which is only possible if the seat's focus is the X11 surface and
  Xwayland was told which X window that surface is (ICCCM's focus is a message,
  not a state the X server can read);
* a move is a move for X too: out of the layout and placed at (100, 50), both the
  capture and `xwininfo` say (100, 50) — the window the server has is the window
  on the screen, not a picture of it;
* the box it asks for itself is granted where the window is its own: once
  floating, xterm resizes and moves itself (its window operations, `CSI 8 ; rows ;
  cols t` and `CSI 3 ; x ; y t`), the X server has the new box, the screen has the
  window at the corner it asked for with the background below its new bottom
  edge, and it is still floating rather than back in the layout;
* a state owns the box: maximized, the same asks are refused — the window is the
  output, and a second line typed into it (the escapes were live a moment ago,
  so this is the ask arriving) leaves it there, still maximized. A tiled window's
  ask is refused the same way, by the layout;
* and it appears at once: an X11 window asks for its geometry before it maps
  (a ConfigureRequest, which ICCCM says the WM answers), and a client that is
  not answered waits for the ConfigureNotify that never comes — libXt gives up
  after five seconds, which is what a bare `xterm` spent before its window was
  there. The bound below is three, so a compositor that drops the request is not
  a slow pass.

The keys are the evdev codes `key_send` takes (h, i, Return). The xterm runs a
script that reads one line and writes it where the scenario can see it, because
what proves the typing arrived is the text, not the pixels an echo would leave.

Mutations caught: a client that is never made for an X11 surface (the window never
appears, and `wait_mapped` fails); a focus that never activates the X window (the
active window is still whatever X had, and `_NET_ACTIVE_WINDOW` names nothing); a
place that is only moved in the scene and not configured (the capture moves and
`xwininfo` does not); a floating window whose own geometry is dropped
(`wait_for_size` fails: it keeps the box the layout gave it, and the X server
keeps its corner); a maximized window that takes the box it asks for (it is at
(40, 60) with a window's size instead of the output); a close that goes to the
xdg path only (the terminal stays up).

The one thing the keys do not prove is the activation: with
`wlr_xwayland_surface_activate()` removed they still arrive, because the seat
hands them to the surface and Xwayland routes them. `_NET_ACTIVE_WINDOW` is what
that call is measured by.

Skipped when the machine has no Xwayland, no xterm or no x11-utils: this is the one
scenario that needs programs outside the tree.
"""

import os
import shutil
import subprocess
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
CONFIG = ("layout = tile\nborder = 0\ngaps = 0\nout_gaps = 0\n"
          # The title bar has a scenario of its own; these boxes are the frame's
          "titlebar = none\n")

# The keys, as the evdev codes `key_send` takes: h, i, Return
TYPED = (35, 23, 28)
TEXT = "hi"

# The box the xterm asks for itself, once per typed line: 20 rows by 100 columns,
# at (40, 60). The size is the client's, so the pixel checks below are done against
# the box `xwininfo` reports rather than a number computed here
ASKED_X, ASKED_Y = 40, 60

# A terminal that types one line into a file: the pty's reader, and the proof that
# what was typed arrived in the X11 window. The escapes after the write are xterm's
# own geometry requests (XTWINOPS): `CSI 8 ; rows ; cols t` resizes and `CSI 3 ; x ;
# y t` moves, both as a ConfigureRequest to the WM. The line has been read by then,
# so the scenario knows the window is about to ask — and it asks once per line, so
# the same asks can be repeated under another state
READER = """\
#!/bin/sh
for i in 1 2; do
	read line
	printf %s "$line" > "$1"
	printf '\\033[8;20;100t\\033[3;40;60t'
done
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


def x_tool(compositor, program, *args):
    """A tool from x11-utils, against this session's Xwayland.

    The display name is the compositor's, asked for on the channel: it is the
    answer to the question a person would ask with `echo $DISPLAY`, and this
    process does not share that environment. No `XAUTHORITY`: the server is
    started without one (measured: `xwininfo` connects with `DISPLAY` alone).
    """
    display = compositor.ok("xwayland")[0].split()[1]
    env = dict(os.environ, DISPLAY=display,
               XDG_RUNTIME_DIR=compositor.runtime)
    result = subprocess.run([program] + list(args), capture_output=True,
                            text=True, env=env, timeout=20)
    if result.returncode != 0:
        raise fx.ScenarioError("%s failed: %s"
                               % (program, result.stderr.strip()))
    return result.stdout


def window_box(compositor, title):
    """Where the X server has the window, and its id: what a WM has told X."""
    out = x_tool(compositor, "xwininfo", "-name", title)
    fields = {}
    for line in out.splitlines():
        # The first line is `xwininfo: Window id: 0x... "title"`; the rest are
        # `Key: value`
        if line.startswith("xwininfo: "):
            line = line[len("xwininfo: "):]
        key, _, value = line.partition(":")
        fields[key.strip()] = value.strip()
    try:
        box = tuple(int(fields[key]) for key in (
            "Absolute upper-left X", "Absolute upper-left Y", "Width",
            "Height"))
        # `0x40000c "wetx11"`: the id and the name it was found by
        return box, fields["Window id"].split()[0]
    except KeyError:
        raise fx.ScenarioError("xwininfo did not say where the window is: %r"
                               % out)


def active_window(compositor):
    """The WM's own focus, written where X11 clients read it."""
    out = x_tool(compositor, "xprop", "-root", "_NET_ACTIVE_WINDOW")
    if "#" not in out:
        raise fx.ScenarioError("xprop did not say which window is active: %r"
                               % out)
    return out.rsplit("#", 1)[1].strip()


def wait_for_size(compositor, title, old):
    """The window's box once its size is no longer `old`: the client's own ask."""
    box = None
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        compositor.ok("settle")
        box, _ = window_box(compositor, title)
        if box[2:] != old:
            return box
        time.sleep(0.02)
    raise fx.ScenarioError("the X11 window never took the size it asked for, "
                           "still at %r" % (box,))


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
    for program in ("Xwayland", "xterm", "xwininfo", "xprop"):
        if shutil.which(program) is None:
            print("xwayland: skipped, %s is not on this machine" % program)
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
        started = time.monotonic()
        # `allowWindowOps` is off by default in xterm, and the resize below is one
        # of those window operations
        compositor.spawn_client("xterm -T wetx11 -bg red -fa monospace -fs 12"
                                " -xrm XTerm*allowWindowOps:true"
                                " -e %s %s" % (reader, typed))
        compositor.ok("wait_mapped 1")
        appeared = time.monotonic() - started
        # Five seconds is what a client that is never answered spends: this is
        # the only measurement of the ConfigureRequest's answer that does not
        # depend on a debug log
        if appeared > 3.0:
            raise fx.ScenarioError("the X11 window took %.1fs to appear: the "
                                   "ConfigureRequest it sends before mapping "
                                   "was not answered" % appeared)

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

        # And the box is not only where the scene drew it: the X server has the
        # window at the tile, which is what a configure is for — an X11 window
        # that was never configured keeps the size it asked for
        box, window = window_box(compositor, "wetx11")
        if box != (0, 0, WIDTH, HEIGHT):
            raise fx.ScenarioError("the X server has the window at %r, expected"
                                   " (0, 0, %d, %d)" % (box, WIDTH, HEIGHT))

        # The window is the active one as X11 means it: _NET_ACTIVE_WINDOW, which
        # is set from the focus this WM gave it. Typing works without it (the seat
        # hands the keys to the surface), so this is the measurement the
        # activation has
        if active_window(compositor) != window:
            raise fx.ScenarioError("the active window is %s, expected %s"
                                   % (active_window(compositor), window))

        # A move is a ConfigureWindow for an X11 window: out of the layout and
        # somewhere else, the window the server knows moves with it — this is the
        # call a drag makes, and X is told from the same place the scene moves
        compositor.ok("key super+f")
        compositor.ok("move 1 100 50")
        if not (" float " in (client_line(compositor, 1) or "")):
            raise fx.ScenarioError("the window is not floating after Super+f: %r"
                                   % client_line(compositor, 1))
        # Out of the layout the window has its own size — the one it asked for,
        # less what does not fit the screen — and the xterm's natural 100 columns
        # do not: the width is the output's. The size is read from `state` rather
        # than computed here, so what the server holds is compared with what this
        # WM said
        line = client_line(compositor, 1)
        asked = (0, 0)
        if " geom " in (line or ""):
            fields = line.split()
            at = fields.index("geom")
            asked = tuple(int(value) for value in fields[at + 2].split("x"))
        box, _ = window_box(compositor, "wetx11")
        if box[:2] != (100, 50) or box[2:] != asked:
            raise fx.ScenarioError("the X server has the moved window at %r,"
                                   " expected (100, 50, %d, %d)"
                                   % ((box,) + asked))
        # Not the window's top-left corner: that is the terminal's first cell, the
        # one with the cursor in it
        moved = frame(compositor)
        check_pixel(moved, 300, 200, "the window where it was moved", TERMINAL)
        check_pixel(moved, 5, 5, "the screen where it was", BACKGROUND)

        # The typing arrives in the terminal, which means the seat's focus is the
        # X11 surface and the X server's is the window. It is typed now that the
        # window is floating: the reader asks for a new size right after it reads
        # the line
        for keycode in TYPED:
            compositor.ok("key_send %d" % keycode)
        got = wait_for_text(typed)
        if got != TEXT:
            raise fx.ScenarioError("the terminal read %r, expected %r"
                                   % (got, TEXT))

        # A floating window's geometry is its own, so both the size and the
        # position it asks for are granted: xterm resizes and moves itself, the X
        # server has the new box, and the window is still floating instead of
        # rejoining the layout. The position is the half a configure can grant
        # without the scene following it, so it is measured where the screen has
        # the window and not only where the client thinks it is
        box = wait_for_size(compositor, "wetx11", (WIDTH, HEIGHT))
        if box[:2] != (ASKED_X, ASKED_Y):
            raise fx.ScenarioError("the window asked to move to (%d, %d) and the"
                                   " X server has %r" % (ASKED_X, ASKED_Y, box))
        if " float " not in (client_line(compositor, 1) or ""):
            raise fx.ScenarioError("the window left the layout after applying "
                                   "its own box: %r" % client_line(compositor, 1))
        # And the screen has it at the box it asked for: the corner it moved to
        # (not its first cell, which holds the cursor — the second row is empty),
        # and below its new bottom edge the background it used to cover
        resized = frame(compositor)
        below = box[1] + box[3] + 10
        check_pixel(resized, box[0] + 30, box[1] + 30, "the window at the corner "
                    "it asked for", TERMINAL)
        check_pixel(resized, box[0] + 10, below, "the screen below the resized "
                    "window", BACKGROUND)
        check_pixel(resized, box[0] + box[2] // 2, box[1] + box[3] // 2,
                    "the resized window", TERMINAL)

        # A state owns the box, so the same asks from a maximized window are
        # refused: the window fills the output, and a second line typed into it
        # makes it ask again — the escapes were live a moment ago, so what
        # follows is the ask arriving and not the escape being ignored
        compositor.ok("key super+shift+m")
        box, _ = window_box(compositor, "wetx11")
        if box != (0, 0, WIDTH, HEIGHT):
            raise fx.ScenarioError("the maximized window is at %r, expected "
                                   "(0, 0, %d, %d)" % (box, WIDTH, HEIGHT))
        for keycode in TYPED:
            compositor.ok("key_send %d" % keycode)
        compositor.ok("settle")
        time.sleep(0.3)
        box, _ = window_box(compositor, "wetx11")
        if box != (0, 0, WIDTH, HEIGHT):
            raise fx.ScenarioError("a maximized window took the box it asked "
                                   "for: the X server has %r" % (box,))
        if " maximized " not in (client_line(compositor, 1) or ""):
            raise fx.ScenarioError("the window left its state after asking for "
                                   "a box: %r" % client_line(compositor, 1))

        # And the WM's close is the window's: WM_DELETE_WINDOW, which xterm takes
        compositor.ok("key super+q")
        wait_for_close(compositor, 1)

        # The screen is the background again, with nothing left of the window
        check_pixel(frame(compositor), WIDTH // 2, HEIGHT // 2,
                    "the screen after the terminal closed", BACKGROUND)

    print("xwayland: an X11 window is a tiled, focused, closable window")


sys.exit(fx.run("xwayland", main))
