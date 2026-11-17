#!/usr/bin/env python3
"""A screenshot is the picture this compositor drew.

wlr-screencopy is the one way a client asks for the frame over the wayland
socket instead of the control channel, and it is what `grim` binds. The pixels
come out of the buffer the output committed, which is the render that already
happened — effects included — so the property worth holding is agreement: grim
and the compositor's own dump see the same screen.

* the capture is the output's size. Without xdg-output a screengrab guesses the
  layout, guesses 0x0, and writes an empty file with exit code 0 — a screenshot
  that "worked" and shows nothing;
* the colours are where the scene has them: the backdrop the gaps leave free,
  and each window's own colour;
* a capture taken after a live edit of `settings` carries the new colour. A
  frame from before the change, or a capture that re-rendered with its own idea
  of the scene, would not.

The scenario is only registered when grim is installed (meson looks for it):
there is no other client here that speaks the protocol.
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

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])
GRIM = os.path.abspath(sys.argv[3])

WIDTH, HEIGHT = 800, 600

BACKGROUND = (0, 255, 0)
MAGENTA = (255, 0, 255)
CYAN = (0, 255, 255)
BLUE = (0, 0, 255)

# Two tiles, no border, and 40px of outer gap so that there is backdrop on
# screen to sample: with no gap the tiles cover the output and a screenshot of
# the backdrop would be a screenshot of a window
GAPS = 40
CONFIG = """\
layout = tile
border = 0
gaps = 0
out_gaps = %d
background = #00ff00
""" % GAPS


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def wayland_display(compositor, timeout=10):
    """The socket the compositor made, as it says in its own log.

    The name is the compositor's to pick (`wl_display_add_socket_auto()`), and a
    scenario that assumed `wayland-0` would pass on a machine where nothing else
    had taken it.
    """
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        with open(compositor.log_path, "r", errors="replace") as log:
            match = re.search(r"wayland (\S+),", log.read())
        if match is not None:
            return match.group(1)
        time.sleep(0.05)
    raise fx.ScenarioError("the compositor never named its socket: %s"
                           % compositor.log_tail())


def capture(compositor, path):
    """What grim writes, as one of the harness's images."""
    env = dict(os.environ)
    env["XDG_RUNTIME_DIR"] = compositor.runtime
    env["WAYLAND_DISPLAY"] = wayland_display(compositor)
    # grim keeps its complaints on stderr and still exits 0, so the file is the
    # answer, not the code
    subprocess.run([GRIM, "-t", "ppm", path], env=env,
                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL, timeout=20)
    expect(os.path.exists(path), "grim wrote no file")
    return fx.read_ppm(path)


def settings_lines(compositor):
    path = os.path.join(compositor.runtime, "wet", "settings")
    with open(path) as file:
        return [line for line in file.read().splitlines()
                if not line.startswith("#")]


def set_setting(compositor, name, value):
    """Writes one key into the live settings file, the way a session does."""
    path = os.path.join(compositor.runtime, "wet", "settings")
    # Read first and write after: opening the file for writing truncates it, and
    # a generator reading it from inside the write would see nothing
    lines = settings_lines(compositor)
    prefix = name + " ="
    expect(any(line.startswith(prefix) for line in lines),
           "%s is not in the settings file" % name)
    replaced = ["%s = %s" % (name, value) if line.startswith(prefix) else line
                for line in lines]
    with open(path, "w") as file:
        file.write("\n".join(replaced) + "\n")


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for colour in ("ff00ff", "00ffff"):
            compositor.spawn_client("%s --size %dx%d --color %s"
                                    % (CLIENT, 200, 150, colour), control=True)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")

        # The right half of each tile is the tile: the gap is at the edges, so a
        # pixel in the middle of a tile is its window, and the one in the gap is
        # the backdrop. Which of the two is the master is the layout's business,
        # so the tiles are checked for "a window, and a different one from the
        # other tile" instead of for a particular colour in a particular place
        tiles = [(WIDTH // 2 - 100, HEIGHT // 2),
                 (WIDTH // 2 + 100, HEIGHT // 2)]
        backdrop = (GAPS // 2, HEIGHT // 2)

        image = capture(compositor, os.path.join(directory, "shot.ppm"))
        expect(image["width"] == WIDTH and image["height"] == HEIGHT,
               "the capture is %dx%d, not the output's %dx%d"
               % (image["width"], image["height"], WIDTH, HEIGHT))
        dump = compositor.dump()
        colours = [fx.pixel(image, x, y) for x, y in tiles]
        for (x, y), got in zip(tiles, colours):
            expect(got in (MAGENTA, CYAN),
                   "the tile at (%d, %d) is %s, not a window" % (x, y, got))
            # ...and the compositor's own frame says the same thing, which is
            # the property: the capture is not a second renderer
            expect(fx.pixel(dump, x, y) == got,
                   "(%d, %d) is %s in the capture and %s in the dump"
                   % (x, y, got, fx.pixel(dump, x, y)))
        expect(colours[0] != colours[1],
               "both tiles are %s: one window was captured twice"
               % (colours[0],))
        got = fx.pixel(image, backdrop[0], backdrop[1])
        expect(got == BACKGROUND,
               "the backdrop is %s, not %s" % (got, BACKGROUND))
        expect(fx.pixel(dump, backdrop[0], backdrop[1]) == got,
               "the backdrop is %s in the capture and %s in the dump"
               % (got, fx.pixel(dump, backdrop[0], backdrop[1])))

        # A live edit, and a capture after it: the scene changed under the
        # protocol, so a frame cached at startup would show the old colour
        set_setting(compositor, "background", "#0000ff")
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            image = capture(compositor, os.path.join(directory, "after.ppm"))
            if fx.pixel(image, backdrop[0], backdrop[1]) == BLUE:
                break
            time.sleep(0.2)
        got = fx.pixel(image, backdrop[0], backdrop[1])
        expect(got == BLUE,
               "the backdrop is still %s after the edit" % (got,))
        for (x, y), want in zip(tiles, colours):
            expect(fx.pixel(image, x, y) == want,
                   "(%d, %d) is %s after the edit, not %s"
                   % (x, y, fx.pixel(image, x, y), want))


if __name__ == "__main__":
    main()
