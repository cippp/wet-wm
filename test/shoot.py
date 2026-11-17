#!/usr/bin/env python3
"""A screenshot of one window, taken by the compositor on a key.

There is a protocol for the screen — wlr-screencopy, and `grim` binds it — but
none here for a single window: `grim` can only ask for an output or a region, so
a window shot today is a full capture plus something else to crop it, and the
something else has to be told which window. The compositor already knows: it has
the focused window, it has the frame it drew, and it can read that frame back.
So the key asks for the next committed frame and writes the part of it the window
covers.

What the file holds is that frame, cropped — the window as it looks, ring
included, and whatever is over it, because that is what the screen had. The
scenario holds three properties:

* the window shot is the window's box plus its ring, and its pixels are the
  compositor's own frame at the same place: a shot that re-rendered the window
  somewhere else would pass a size check and fail this;
* the screen shot is the whole output, and agrees with the dump too;
* the key writes a name of its own — `shot-<second>-window.png` in `shot_dir` —
  which is what a person pressing Print gets, with nothing to configure but a
  directory;
* and a window half off its screen is cut to the half that is on it, because the
  pixels past the edge do not exist.
"""

import glob
import os
import struct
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

BACKGROUND = (0, 255, 0)
MAGENTA = (255, 0, 255)
FOCUSED = (0, 84, 120)

BORDER = 8
WIN_W, WIN_H = 300, 200
WIN_X, WIN_Y = 200, 150
# The ring is drawn outside the window, so the shot is the window grown by it
SHOT_W, SHOT_H = WIN_W + 2 * BORDER, WIN_H + 2 * BORDER


def write_config(path, shot_dir):
    with open(path, "w") as file:
        file.write("layout = float\nborder = %d\nbackground = #00ff00\n"
                   "shot_dir = %s\n" % (BORDER, shot_dir))


def png_size(path):
    with open(path, "rb") as file:
        head = file.read(24)
    if head[:8] != b"\x89PNG\r\n\x1a\n" or head[12:16] != b"IHDR":
        raise fx.ScenarioError("%s is not a PNG" % path)
    return struct.unpack(">II", head[16:24])


def check(frame, x, y, want, what):
    got = pixel(frame, x, y)
    if got != want:
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def wait_for_shot(directory, target, timeout=10):
    """The file a key wrote: the name has the second it was taken in."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        found = glob.glob(os.path.join(directory, "shot-*-%s.png" % target))
        if found:
            return found[0]
        time.sleep(0.05)
    raise fx.ScenarioError("no shot appeared in %s" % directory)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    write_config(path, directory)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff00ff"
                                % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 1")
        # Floated, because a lone tiled window has no frame at all under
        # `smart_border`, and this is about the frame that is there
        compositor.ok("key f")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")
        dump = compositor.dump()

        # The window, the ring, and the compositor's own pixels
        shot_path = os.path.join(directory, "window.ppm")
        compositor.ok("shoot window %s" % shot_path)
        shot = fx.read_ppm(shot_path)
        if (shot["width"], shot["height"]) != (SHOT_W, SHOT_H):
            raise fx.ScenarioError("the window shot is %dx%d, not %dx%d"
                                   % (shot["width"], shot["height"], SHOT_W,
                                      SHOT_H))
        # Where the frame is on the output: the window moved back by the ring
        left, top = WIN_X - BORDER, WIN_Y - BORDER
        for (x, y, what) in ((2, 2, "the ring's corner"),
                             (SHOT_W // 2, 2, "the ring's top edge"),
                             (SHOT_W // 2, SHOT_H // 2, "the window")):
            check(shot, x, y, pixel(dump, left + x, top + y),
                  "%s in the shot, against the frame" % what)
        check(shot, 2, 2, FOCUSED, "the ring's corner colour")
        check(shot, SHOT_W // 2, SHOT_H // 2, MAGENTA, "the window's colour")

        # The screen: the whole output, and again the same pixels
        full_path = os.path.join(directory, "full.ppm")
        compositor.ok("shoot screen %s" % full_path)
        full = fx.read_ppm(full_path)
        if (full["width"], full["height"]) != (WIDTH, HEIGHT):
            raise fx.ScenarioError("the screen shot is %dx%d, not %dx%d"
                                   % (full["width"], full["height"], WIDTH,
                                      HEIGHT))
        for (x, y, what) in ((2, 2, "the backdrop"),
                             (WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2,
                              "the window on the screen")):
            check(full, x, y, pixel(dump, x, y),
                  "%s in the screen shot, against the frame" % what)

        # The key: the same shot under a name of its own, in `shot_dir`
        shot_path = os.path.join(directory, "window.png")
        compositor.ok("shoot window %s" % shot_path)
        if png_size(shot_path) != (SHOT_W, SHOT_H):
            raise fx.ScenarioError("the PNG is %dx%d, not %dx%d"
                                   % (png_size(shot_path) + (SHOT_W, SHOT_H)))

        # The two bindings the defaults put on Print: Super+Print is the screen
        # and Super+Shift+Print the window. The name comes from `shot_dir` and
        # the second it was taken, which is what a person pressing the key gets
        for stale in glob.glob(os.path.join(directory, "shot-*")):
            os.unlink(stale)
        compositor.ok("key super+shift+print")
        named = wait_for_shot(directory, "window")
        if png_size(named) != (SHOT_W, SHOT_H):
            raise fx.ScenarioError("%s is %dx%d, not the window's %dx%d"
                                   % ((os.path.basename(named),)
                                      + png_size(named) + (SHOT_W, SHOT_H)))
        compositor.ok("key super+print")
        named = wait_for_shot(directory, "screen")
        if png_size(named) != (WIDTH, HEIGHT):
            raise fx.ScenarioError("%s is %dx%d, not the screen's %dx%d"
                                   % ((os.path.basename(named),)
                                      + png_size(named) + (WIDTH, HEIGHT)))

        # A window dragged off the screen: the pixels past the edge do not exist,
        # so the shot is the part of the window that is on it
        compositor.ok("move 1 %d %d" % (WIDTH - 100, WIN_Y))
        compositor.ok("settle")
        edge_path = os.path.join(directory, "edge.ppm")
        compositor.ok("shoot window %s" % edge_path)
        edge = fx.read_ppm(edge_path)
        want = WIDTH - (WIDTH - 100 - BORDER)
        if edge["width"] != want:
            raise fx.ScenarioError("the shot of a window %dpx past the edge is "
                                   "%d wide, not %d"
                                   % (100, edge["width"], want))
        check(edge, edge["width"] - 1, SHOT_H // 2, MAGENTA,
              "the window at the edge of the shot")

    print("shoot: the key writes the window and its ring, and the screen, out "
          "of the frame the compositor drew")
    return 0


if __name__ == "__main__":
    sys.exit(main())
