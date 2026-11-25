#!/usr/bin/env python3
"""Four workspaces, two tiled and two floating, and windows crossing between them.

`layout = float` on a workspace is the arrangement this WM has over dwl: a
workspace the tiling does not touch, so its windows keep the box they have. What
that means only shows when windows move across the line, because a window that
maps on a floating workspace is placed once and a window that arrives from a tiled
one is not placed at all. So the scene is the one a person builds without thinking
about it: windows tiled on 1 and 2, windows floating on 3 and 4, and then the two
keys that send a window somewhere else, `send` and `sendfollow`, in both
directions.

The properties, each of which is a way this goes wrong:

* a floating workspace arranges nothing: the two windows mapped on it keep the
  size they asked for (`300x200`) at the place the config gave them, and are not
  stretched into the tiling — the whole point of the layout;
* a window arriving from a tiled workspace keeps the box it had there, because
  `float` is the layout that does not place windows, not a layout that places
  them differently: the box it comes with is the tiling's, and it is what a
  person sees it in until they move it;
* `send` leaves the screen where it is and arranges the workspace the window
  left, so the window left behind takes the whole free area instead of half of
  it;
* a window from a floating workspace goes into the tiling of the workspace it is
  sent to, as an ordinary tile — its floating box is not what the tiling fills;
* and a float sent to another floating workspace is the same window in the same
  place as it was on the workspace it left: no second placement, no jump to the
  cascade.

The windows are told apart by colour, so every box here is read off the pixels:
the two tile columns of `mfact` 55% on an 800x600 output, the rows of a stack of
two, and the `placement = cascade` corner of a float. `state` is read for what
the pixels cannot say: the layout a workspace is in, which workspace a window is
on, whether it is floating, and the box a window that was configured has.

What it catches: `arrange()` placing the windows of a floating workspace (the
early return in its `LAYOUT_FLOAT` branch), a `send` or `sendfollow` that places
the window on arrival instead of leaving it where it is, and a workspace switch
that places the floats again — every one of those moves a window this scenario
compares.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 300, 200
STEP = 40

RED = (255, 0, 0)
BLUE = (0, 0, 255)
MAGENTA = (255, 0, 255)
ORANGE = (255, 136, 0)
YELLOW = (255, 255, 0)
CYAN = (0, 255, 255)
WHITE = (255, 255, 255)

# mfact 55% and nmaster 1 on 800x600, no gaps and no border: one master and one
# stack column, and the rows the stack has when two windows share it
MASTER = (0, 0, 440, 600)
STACK = (440, 0, 360, 600)
ROW_TOP = (440, 0, 360, 300)
ROW_BOTTOM = (440, 300, 360, 300)
WHOLE = (0, 0, 800, 600)

CONFIG = """\
layout = tile
layout 3 = float
layout 4 = float
gaps = 0
border = 0
titlebar = none
placement = cascade
bind super+shift+k = send 3
bind super+shift+l = send 4
bind super+shift+o = sendfollow 1
"""


def state(compositor):
    """`current workspace`, the workspace lines and the client lines, parsed."""
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        lines = file.read().splitlines()
    current, workspaces, windows = None, {}, {}
    for line in lines:
        fields = line.split()
        if fields[0] == "current":
            current = int(fields[2])
        elif fields[0] == "workspace":
            workspaces[int(fields[1])] = {
                "layout": fields[3],
                "windows": int(fields[fields.index("windows") + 1]),
            }
        elif fields[0] == "client":
            at = fields.index("geom")
            x, y = (int(v) for v in fields[at + 1].split(","))
            width, height = (int(v) for v in fields[at + 2].split("x"))
            windows[" ".join(fields[fields.index("title") + 1:])] = {
                "id": int(fields[1]),
                "workspace": int(fields[3]),
                "floating": fields[6] == "float",
                "box": (x, y, width, height),
            }
    return current, workspaces, windows


def spawn(compositor, colour, title):
    """A window, and the id its client got (`spawn_client` answers with it)."""
    reply = compositor.channel.line(
        "spawn_client %s --size %dx%d --color %s --title %s"
        % (CLIENT, WIN_W, WIN_H, colour, title))
    return int(reply.split()[-1])


def shot(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def bbox(image, colour):
    """The bounding box of one exact colour as (left, top, right, bottom)."""
    width, height = image["width"], image["height"]
    pixels = image["pixels"]
    target = bytes(colour)
    left, right, top, bottom = width, -1, height, -1
    for y in range(height):
        row = pixels[y * width * 3:(y + 1) * width * 3]
        start = 0
        while True:
            found = row.find(target, start)
            if found < 0:
                break
            if found % 3 == 0:
                x = found // 3
                left = min(left, x)
                right = max(right, x)
                top = min(top, y)
                bottom = max(bottom, y)
            start = found + 1
    if right < 0:
        return None
    return left, top, right, bottom


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def check_box(image, colour, want, what):
    """A window's box, as the pixels of its colour, exactly where it should be.

    `want` is (x, y, width, height), the way `state` writes a box; the bounding
    box of a colour is inclusive, which is the other way round by one.
    """
    x, y, width, height = want
    got = bbox(image, colour)
    expect(got == (x, y, x + width - 1, y + height - 1),
           "%s: the pixels of its colour are %r, not %r"
           % (what, got, (x, y, x + width - 1, y + height - 1)))


def check_gone(image, colour, what):
    expect(bbox(image, colour) is None,
           "%s: it is drawn on a workspace it is not on" % what)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # --- the two tiled workspaces ------------------------------------
        one = spawn(compositor, "ff0000", "one")
        two = spawn(compositor, "0000ff", "two")
        compositor.ok("wait_mapped 2")
        image = shot(compositor)
        current, workspaces, windows = state(compositor)
        expect(current == 1 and workspaces[1]["layout"] == "tile"
               and workspaces[1]["windows"] == 2,
               "the first workspace is not two tiled windows: %r"
               % (workspaces[1],))
        check_box(image, BLUE, MASTER, "the newest window of workspace 1")
        check_box(image, RED, STACK, "the other one, in the stack")
        expect(windows["two"]["box"] == MASTER
               and windows["one"]["box"] == STACK,
               "state has the two tiles at %r and %r, not %r and %r"
               % (windows["two"]["box"], windows["one"]["box"], MASTER, STACK))

        compositor.ok("workspace 2")
        three = spawn(compositor, "ff00ff", "three")
        four = spawn(compositor, "ff8800", "four")
        compositor.ok("wait_mapped 4")
        image = shot(compositor)
        current, workspaces, windows = state(compositor)
        expect(current == 2 and workspaces[2]["layout"] == "tile"
               and workspaces[2]["windows"] == 2,
               "the second workspace is not two tiled windows: %r"
               % (workspaces[2],))
        check_box(image, ORANGE, MASTER, "the newest window of workspace 2")
        check_box(image, MAGENTA, STACK, "the other one, in the stack")
        check_gone(image, RED, "a window of workspace 1")

        # --- the two floating workspaces ---------------------------------
        compositor.ok("workspace 3")
        five = spawn(compositor, "ffff00", "five")
        six = spawn(compositor, "00ffff", "six")
        compositor.ok("wait_mapped 6")
        # `--test` places nothing on its own, so the scenario asks for the place
        # a session gives a window that maps here
        compositor.ok("place %d" % five)
        compositor.ok("place %d" % six)
        image = shot(compositor)
        current, workspaces, windows = state(compositor)
        expect(current == 3 and workspaces[3]["layout"] == "float"
               and workspaces[3]["windows"] == 2,
               "the third workspace is not two floats: %r" % (workspaces[3],))
        yellow = ((five - 1) % 8 * STEP, (five - 1) % 8 * STEP, WIN_W, WIN_H)
        cyan = ((six - 1) % 8 * STEP, (six - 1) % 8 * STEP, WIN_W, WIN_H)
        check_box(image, YELLOW, yellow, "the first window mapped floating")
        check_box(image, CYAN, cyan, "the second one")
        check_gone(image, RED, "a window of workspace 1")
        # The box a float has is the surface's, not a configure's: `state` says
        # the same one the pixels show, for the windows nobody ever configured
        expect(windows["five"]["box"] == yellow
               and windows["six"]["box"] == cyan,
               "state has the floats at %r and %r, not %r and %r"
               % (windows["five"]["box"], windows["six"]["box"], yellow, cyan))

        compositor.ok("workspace 4")
        seven = spawn(compositor, "ffffff", "seven")
        compositor.ok("wait_mapped 7")
        compositor.ok("place %d" % seven)
        image = shot(compositor)
        current, workspaces, windows = state(compositor)
        expect(current == 4 and workspaces[4]["layout"] == "float"
               and workspaces[4]["windows"] == 1,
               "the fourth workspace is not one float: %r" % (workspaces[4],))
        white = ((seven - 1) % 8 * STEP, (seven - 1) % 8 * STEP, WIN_W, WIN_H)
        check_box(image, WHITE, white, "the window of the fourth workspace")
        check_gone(image, YELLOW, "a window of workspace 3")
        expect(windows["seven"]["box"] == white,
               "state has the float at %r, not %r"
               % (windows["seven"]["box"], white))

        # --- a tiled window sent into a floating workspace ---------------
        compositor.ok("workspace 1")
        compositor.ok("focus %d" % one)
        compositor.ok("key super+shift+k")
        image = shot(compositor)
        current, workspaces, windows = state(compositor)
        expect(current == 1, "`send` moved the screen: it is on %d" % current)
        expect(workspaces[1]["windows"] == 1 and workspaces[3]["windows"] == 3,
               "the window is not on workspace 3 and off workspace 1: %r %r"
               % (workspaces[1], workspaces[3]))
        # The window left behind was half the screen wide; alone it takes it all
        check_box(image, BLUE, WHOLE, "the window left on workspace 1")

        compositor.ok("workspace 3")
        image = shot(compositor)
        expect(compositor.ok("workspace") == ["workspace 3"],
               "the channel says the screen is not on workspace 3")
        # Floating places nothing: the arrival keeps the box the tiling gave it,
        # and the two windows that were here keep theirs, untouched by it
        check_pixel(image, 170, 170, "the first float, where it was",
                    want=YELLOW)
        check_pixel(image, 300, 250, "the second float, where it was",
                    want=CYAN)
        check_pixel(image, 600, 300, "the window that came over", want=RED)
        check_pixel(image, 450, 10, "the top of the box it came with", want=RED)
        current, workspaces, windows = state(compositor)
        expect(windows["one"]["workspace"] == 3
               and windows["one"]["box"] == STACK,
               "state has the window that came over at %r, not %r"
               % (windows["one"]["box"], STACK))
        expect(not windows["one"]["floating"],
               "the window from the tiling arrived floating")

        # --- and back into the tiling ------------------------------------
        compositor.ok("focus %d" % one)
        compositor.ok("key super+shift+o")
        image = shot(compositor)
        current, workspaces, windows = state(compositor)
        expect(current == 1 and workspaces[1]["windows"] == 2
               and workspaces[3]["windows"] == 2,
               "`sendfollow` left the screen or the window behind: %r %r"
               % (compositor.ok("workspace"), workspaces[1]))
        # The window arrived before the one that stayed, so that one is the
        # master and this one is the row beside it
        check_box(image, BLUE, MASTER, "the window that was already here")
        check_box(image, RED, STACK, "the one that came back")

        # --- a float from a floating workspace into the tiling -----------
        compositor.ok("workspace 3")
        compositor.ok("focus %d" % five)
        compositor.ok("key super+shift+o")
        image = shot(compositor)
        current, workspaces, windows = state(compositor)
        expect(current == 1 and workspaces[1]["windows"] == 3,
               "the float did not follow into the tiling: %r"
               % (compositor.ok("workspace"),))
        expect(windows["five"]["workspace"] == 1 and not windows["five"]["floating"],
               "the window from the float workspace is %r"
               % (windows["five"],))
        check_box(image, YELLOW, MASTER, "the window that came over, as a tile")
        check_box(image, BLUE, ROW_TOP, "the first row on the right")
        check_box(image, RED, ROW_BOTTOM, "the second one")

        # --- a float sent to another floating workspace ------------------
        compositor.ok("workspace 3")
        compositor.ok("focus %d" % six)
        compositor.ok("key super+shift+l")
        image = shot(compositor)
        current, workspaces, windows = state(compositor)
        expect(current == 3 and workspaces[3]["windows"] == 0
               and workspaces[4]["windows"] == 2,
               "the window is not on workspace 4 and off workspace 3: %r %r"
               % (workspaces[3], workspaces[4]))
        check_gone(image, CYAN, "the window that was sent away")

        compositor.ok("workspace 4")
        image = shot(compositor)
        # Its own size, where it was on workspace 3: a float that changes
        # workspace is the same window, not a newly placed one
        check_box(image, CYAN, cyan, "the float sent to the other floats")
        check_box(image, WHITE, white, "the float that was already here")
        expect(windows["six"]["box"] == cyan,
               "state has the float that changed workspace at %r, not %r"
               % (windows["six"]["box"], cyan))

        # --- and switching around places nothing again -------------------
        compositor.ok("workspace 3")
        compositor.ok("workspace 4")
        image = shot(compositor)
        check_box(image, CYAN, cyan, "the float after two switches")
        check_box(image, WHITE, white, "the other one, after two switches")

        compositor.ok("workspace 1")
        image = shot(compositor)
        check_box(image, YELLOW, MASTER, "the tiling, after the switches")
        check_box(image, BLUE, ROW_TOP, "the first row, after the switches")
        check_box(image, RED, ROW_BOTTOM, "the second row, after the switches")

        compositor.ok("workspace 4")
        image = shot(compositor)
        check_box(image, CYAN, cyan, "the float, back from the tiling")
        check_box(image, WHITE, white, "and the other float")

        if compositor.process.poll() is not None:
            raise fx.ScenarioError("the compositor exited: %s"
                                   % compositor.log_tail())

    print("float_mix: a floating workspace arranges nothing, and a window "
          "crossing between the two layouts keeps the box it has")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("float_mix", main))
