#!/usr/bin/env python3
"""A screenshot of one window, asked for over the socket.

`wlr-screencopy` can name one thing — an output — so a program that wants a
window has always had to photograph the screen and crop it, and be told which
window by hand. `ext-image-copy-capture-v1` names the window itself, and `grim
-T <identifier>` is the client that does it: `ext-foreign-toplevel-list-v1` hands
out the identifier, `ext-foreign-toplevel-image-capture-source-v1` turns it into
a source, and the capture photographs that source.

The property worth holding is that the source is the window's scene node and not
a crop of the screen, so the scenario checks the two things that only a render of
the node can do:

* the picture is the window and its ring, and its pixels agree with the frame
  the compositor drew at the same place — a capture that re-rendered the scene
  somewhere else would pass a size check and fail this;
* a window dragged half off the output comes out whole, because nothing in the
  path knows where the output's edge is. The compositor's own `shoot window`
  crops the frame, so there the same window comes out cut in half: the two are
  different answers on purpose;
* `capture_scale = 0.5` makes the source render the same window into half the
  pixels — the recorder's setting, and the source is the same node, so the
  picture is the window's at half the size (0 is the window's own size, and the
  session above is that).

The identifier is a token of the compositor's and exists nowhere else, so the
test client prints it (`--log-toplevels`); the scenario reads it out of the
compositor's log, because a spawned client's output goes there.

The scenario is registered only when grim is installed, like `screencopy`: there
is no other client here that speaks the protocol.
"""

import os
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])
GRIM = os.path.abspath(sys.argv[3])

WIDTH, HEIGHT = 800, 600

BACKGROUND = (0, 255, 0)
MAGENTA = (255, 0, 255)
FOCUSED = (0, 84, 120)

BORDER = 8
WIN_W, WIN_H = 300, 200
WIN_X, WIN_Y = 200, 150
# The source is the window's group, so the ring is in the picture
SHOT_W, SHOT_H = WIN_W + 2 * BORDER, WIN_H + 2 * BORDER

CONFIG = """\
layout = float
# The bar is tested on its own (test/titlebar.py): these pixels are the frame's
titlebar = none
border = %d
background = #00ff00
""" % BORDER


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def wayland_display(compositor, timeout=10):
    """The socket the compositor made, as it says in its own log."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        with open(compositor.log_path, "r", errors="replace") as log:
            match = re.search(r"wayland (\S+),", log.read())
        if match is not None:
            return match.group(1)
        time.sleep(0.05)
    raise fx.ScenarioError("the compositor never named its socket: %s"
                           % compositor.log_tail())


def toplevel_identifier(compositor, timeout=10):
    """The name ext-foreign-toplevel-list gave the client's window.

    The client prints it as it hears it, and a spawned client's output is the
    compositor's log. Nothing else in the session could tell the scenario.
    """
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        with open(compositor.log_path, "r", errors="replace") as log:
            match = re.search(r"umbrella: toplevel identifier (\S+)",
                              log.read())
        if match is not None:
            return match.group(1)
        time.sleep(0.05)
    raise fx.ScenarioError("no identifier was announced: %s"
                           % compositor.log_tail())


def wait_for_log(compositor, needle, timeout=10):
    """Waits for a line a client printed, which lands in the compositor's log."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        with open(compositor.log_path, "r", errors="replace") as log:
            if needle in log.read():
                return
        time.sleep(0.05)
    raise fx.ScenarioError("never saw %r: %s"
                           % (needle, compositor.log_tail()))


def capture(compositor, identifier, path):
    """What grim writes for one window, as one of the harness's images."""
    env = dict(os.environ)
    env["XDG_RUNTIME_DIR"] = compositor.runtime
    env["WAYLAND_DISPLAY"] = wayland_display(compositor)
    # grim keeps its complaints on stderr and still exits 0, so the file is the
    # answer, not the code
    subprocess.run([GRIM, "-t", "ppm", "-T", identifier, path], env=env,
                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL, timeout=20)
    expect(os.path.exists(path), "grim wrote no file for %r" % identifier)
    return fx.read_ppm(path)


def check(frame, x, y, want, what):
    got = pixel(frame, x, y)
    if got != want:
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff00ff --log-toplevels"
                                % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 1")
        # Floated, because a lone tiled window has no frame under
        # `smart_border`, and the frame is half of what is being photographed
        compositor.ok("key f")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")
        identifier = toplevel_identifier(compositor)
        dump = compositor.dump()

        # The window and its ring, with the compositor's own pixels where the
        # window is on the output
        shot = capture(compositor, identifier,
                       os.path.join(directory, "window.ppm"))
        expect((shot["width"], shot["height"]) == (SHOT_W, SHOT_H),
               "the window capture is %dx%d, not %dx%d"
               % (shot["width"], shot["height"], SHOT_W, SHOT_H))
        left, top = WIN_X - BORDER, WIN_Y - BORDER
        for (x, y, what) in ((2, 2, "the ring's corner"),
                             (SHOT_W // 2, SHOT_H // 2, "the window")):
            check(shot, x, y, pixel(dump, left + x, top + y),
                  "%s in the capture, against the frame" % what)
        check(shot, 2, 2, FOCUSED, "the ring's corner colour")
        check(shot, SHOT_W // 2, SHOT_H // 2, MAGENTA, "the window's colour")

        # The list follows the window: a title and an app_id set after the map
        # reach the same entries the bar's list has, which is the same
        # `capture_toplevel_update()` and not a second place to keep in step
        compositor.client_command("title renamed")
        compositor.client_command("app_id renamed.app")
        compositor.ok("settle")
        wait_for_log(compositor, "umbrella: toplevel title renamed")
        wait_for_log(compositor, "umbrella: toplevel app_id renamed.app")

        # Half off the screen: the source renders the node, so the whole window
        # comes out. The compositor's own shot crops the frame it drew, so the
        # same window there would be the 208px that are on the output
        compositor.ok("move 1 %d %d" % (WIDTH - 100, WIN_Y))
        compositor.ok("settle")
        edge = capture(compositor, identifier,
                       os.path.join(directory, "edge.ppm"))
        expect((edge["width"], edge["height"]) == (SHOT_W, SHOT_H),
               "the capture of a window half off the screen is %dx%d, not the "
               "whole window's %dx%d"
               % (edge["width"], edge["height"], SHOT_W, SHOT_H))
        # The content ends where the ring starts: the window is the shot less
        # the ring on both sides
        check(edge, SHOT_W - BORDER - 4, SHOT_H // 2, MAGENTA,
              "the part of the window past the screen's edge")
        check(edge, SHOT_W - 2, SHOT_H // 2, FOCUSED,
              "the ring past the screen's edge")

        # A window that is gone has no source: grim is told so and writes
        # nothing, instead of hanging on a session nobody will ever answer
        compositor.ok("signal_client 1 TERM")
        compositor.ok("settle")
        stale = os.path.join(directory, "gone.ppm")
        subprocess.run([GRIM, "-t", "ppm", "-T", identifier, stale],
                       env=dict(os.environ, XDG_RUNTIME_DIR=compositor.runtime,
                                WAYLAND_DISPLAY=wayland_display(compositor)),
                       stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=20)
        expect(not os.path.exists(stale),
               "grim wrote a picture of a window that is closed")

    # The session's resolution for a window's picture: half, which is a recorder
    # that takes many windows at once paying a quarter of the pixels
    with open(path, "w") as file:
        file.write(CONFIG + "capture_scale = 0.5\n")
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff00ff --log-toplevels"
                                % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("key f")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")
        identifier = toplevel_identifier(compositor)
        half = capture(compositor, identifier,
                       os.path.join(directory, "half.ppm"))
        expect((half["width"], half["height"]) == (SHOT_W // 2, SHOT_H // 2),
               "capture_scale = 0.5 made a %dx%d picture, not %dx%d"
               % (half["width"], half["height"], SHOT_W // 2, SHOT_H // 2))
        # The same node, at half the pixels: the window's colour in the middle
        # and the ring's at the corner, which is what a crop of the screen at
        # these coordinates would not be
        check(half, 1, 1, FOCUSED, "the ring's corner at half size")
        check(half, SHOT_W // 4, SHOT_H // 4, MAGENTA,
              "the window at half size")

    print("capture_protocol: grim names a window and photographs its node, "
          "whole even when the window is off the screen, at the session's "
          "capture_scale")
    return 0


if __name__ == "__main__":
    sys.exit(main())
