#!/usr/bin/env python3
"""`mod` and the left button on a tile reorders the tiles, and the window stays
one.

`drag_tiling.py` is the other drag: `mod` with the file's `drag_float_mod` takes
the window out of the layout and leaves it where the pointer let go. This one is
what `mod` alone says on a tiled window — the layout's own gesture. The window is
lifted out for the length of the drag, so the neighbours close the gap at once
(the picture a float drag has), and the release puts it back into the tiling
order where the pointer is: before or after the tile under it, or — dropped on
nothing — into a free place in the master column, and the end of the list when
there is none. That is `mwc`'s rule, and the release that did nothing is the one
this test is not about: the layout has already made room for it.

Three windows, `tile`, so the master is the left column and the stack the two
rows on the right:

    before                     after the master is dropped on the bottom row
    +-------+-------+          +-------+-------+
    |   A   |   B   |          |   B   |   C   |
    |       +-------+          |       +-------+
    |       |   C   |          |       |   A   |
    +-------+-------+          +-------+-------+

What it reads: the colors at the three probes before and after, and `state` —
all three windows still `tile`, none of them a float. The second compositor is
the drop on empty space (`out_gaps` leaves a border with no window in it): the
master let go there goes to the end of the list, because the master column has
one place and it is taken. The third is `grid` and the right button: there is no
split line in a grid, so the press does nothing at all — the window used to leave
the layout on it, which is the surprise the whole item was about.

The last two runs are what the lift is *not*: it is not a float, so it gets
neither the bar `titlebar = float` gives one nor a float's shadow while
`shadow_tiled = 0` says a tiled window has none. Both are read as a colour
nothing else on the frame has — the bar's fill, and a magenta shadow over the
blue tile.

The last run is the two chords as lines: the default file (`mod` and Shift) is two
gestures and the log says nothing about it, while `drag_float_mod = super` with
`mod = super` is one — every press `mod` makes holds the float's chord too — and
then the log names it and the press floats the window instead of reordering.

Mutations caught: the release that never puts `floating` back (the window stays a
float and the state says so), the insertion index always the head (the master
column keeps its window and the pixels do not move), `grid`'s right button
falling through to the float drag, and the decorations asking `floating`
where the lift is that flag without being a float (a bar on the press, a shadow
around it), and the one-gesture warning asked of the wrong side of the two
chords — `mod` holding `drag_float_mod` is the default's shape, and the warning
would then be printed at every startup.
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

RED = (255, 0, 0)
BLUE = (0, 0, 255)
YELLOW = (255, 255, 0)

CONFIG = """\
layout = tile
gaps = 0
out_gaps = 0
border = 0
titlebar = none
shadow = 0
radius = 0
snap = 0
animations = 0
background = #000000
"""

# The probes: the master column, and the two rows of the stack. `mfact` is
# dwl's 55%, so the column is 440 px of the 800
MASTER = (220, 300)
STACK_TOP = (620, 150)
STACK_BOTTOM = (620, 450)


def write_config(lines):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(lines)
    os.environ["WET_CONFIG"] = path
    return path


def state_lines(compositor):
    with open(os.path.join(compositor.runtime, "wet", "state")) as file:
        return file.read().splitlines()


def tiled(compositor):
    """Every window as `client <id> <tile|float>`, in the order of the state."""
    return ["client %s %s" % (line.split()[1], line.split()[6])
            for line in state_lines(compositor) if line.startswith("client ")]


def expect_tiled(compositor, count, what):
    got = tiled(compositor)
    if sorted(got) != sorted("client %d tile" % i for i in range(1, count + 1)):
        raise fx.ScenarioError("%s: %r" % (what, got))


def drag_mod_warnings(compositor):
    """The log's lines about the two chords, which a file should have none of
    while they are two."""
    with open(compositor.log_path, "r", errors="replace") as log:
        return [line for line in log.read().splitlines()
                if "drag_float_mod" in line]


def colors(compositor, probes):
    frame = compositor.dump("-")
    return [pixel(frame, x, y) for x, y in probes]


def wait_colors(compositor, probes, count, what):
    """The probes as distinct colors: a loaded runner draws the first frame of a
    window a moment after `wait_mapped` answered, and a window that is not in
    the frame yet is backdrop."""
    deadline = time.monotonic() + 10
    got = colors(compositor, probes)
    while time.monotonic() < deadline and len(set(got)) != count:
        time.sleep(0.02)
        got = colors(compositor, probes)
    if len(set(got)) != count:
        raise fx.ScenarioError("%s: %r" % (what, got))
    return got


def main():
    # 1. The master dropped on the bottom row: the layout's order changes, and
    # the window is a tile again
    write_config(CONFIG)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        for color in ("ff0000", "0000ff", "ffff00"):
            compositor.spawn_client(
                "%s --size 200x150 --color %s" % (CLIENT, color))
            compositor.wait_mapped(len(tiled(compositor)) + 1)
        compositor.ok("settle")

        before = wait_colors(compositor, (MASTER, STACK_TOP, STACK_BOTTOM), 3,
                             "the three tiles are not three windows")

        compositor.ok("pointer_press %d %d left super" % MASTER)
        compositor.ok("pointer_motion %d %d" % STACK_BOTTOM)
        compositor.ok("pointer_release left")
        compositor.ok("settle")

        expect_tiled(compositor, 3, "the tiles after the reorder")
        after = wait_colors(compositor, (MASTER, STACK_TOP, STACK_BOTTOM), 3,
                            "the tiles after the reorder")
        if after != [before[1], before[2], before[0]]:
            raise fx.ScenarioError("the tiles after the reorder are %r, not "
                                   "%r (one place to the left)"
                                   % (after, [before[1], before[2], before[0]]))

    # 2. Dropped where there is no window: the master column has one place and
    # it is taken, so the window goes to the end of the list
    write_config(CONFIG + "out_gaps = 150\n")
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        for color in ("ff0000", "0000ff"):
            compositor.spawn_client(
                "%s --size 200x150 --color %s" % (CLIENT, color))
            compositor.wait_mapped(len(tiled(compositor)) + 1)
        compositor.ok("settle")

        before = wait_colors(compositor, ((250, 300), (550, 300)), 2,
                             "the two tiles are not two windows")

        # From the master column to the border the out_gaps leave empty
        compositor.ok("pointer_press 250 300 left super")
        compositor.ok("pointer_motion 50 560")
        compositor.ok("pointer_release left")
        compositor.ok("settle")

        expect_tiled(compositor, 2, "the tiles after the drop on nothing")
        after = wait_colors(compositor, ((250, 300), (550, 300)), 2,
                            "the tiles after the drop")
        if after != [before[1], before[0]]:
            raise fx.ScenarioError("the drop on nothing left %r, not %r (the "
                                   "window at the end of the list)"
                                   % (after, [before[1], before[0]]))

    # 3. `grid` and the right button: a grid has no split line, so the press
    # does nothing — and above all not the float it used to be
    write_config(CONFIG.replace("layout = tile", "layout = grid"))
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        for color in ("ff0000", "0000ff"):
            compositor.spawn_client(
                "%s --size 200x150 --color %s" % (CLIENT, color))
            compositor.wait_mapped(len(tiled(compositor)) + 1)
        compositor.ok("settle")

        before = wait_colors(compositor, ((200, 300), (600, 300)), 2,
                             "the two grid cells are not two windows")
        compositor.ok("pointer_press 200 300 right super")
        compositor.ok("pointer_motion 600 300")
        compositor.ok("pointer_release right")
        compositor.ok("settle")

        expect_tiled(compositor, 2, "the grid after the right button")
        after = colors(compositor, ((200, 300), (600, 300)))
        if after != before:
            raise fx.ScenarioError("the right button moved the grid: %r, not %r"
                                   % (after, before))

    # 4. The two drags are two chords, not `mod` plus one: a file that moves
    # `mod` out of the way keeps the other drag where it was written
    write_config(CONFIG + "mod = alt\ndrag_float_mod = super\n")
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        for color in ("ff0000", "0000ff"):
            compositor.spawn_client(
                "%s --size 200x150 --color %s" % (CLIENT, color))
            compositor.wait_mapped(len(tiled(compositor)) + 1)
        compositor.ok("settle")

        # `mod` there: the layout's drag, and the window is a tile afterwards
        compositor.ok("pointer_press 200 300 left alt")
        compositor.ok("pointer_motion 600 300")
        compositor.ok("pointer_release left")
        compositor.ok("settle")
        expect_tiled(compositor, 2, "the tiles after `mod`'s drag")

        # `drag_float_mod` there, and `mod` not held: the float's drag
        compositor.ok("pointer_press 200 300 left super")
        compositor.ok("pointer_motion 400 400")
        compositor.ok("pointer_release left")
        compositor.ok("settle")
        got = tiled(compositor)
        if sum(line.endswith(" float") for line in got) != 1:
            raise fx.ScenarioError("`drag_float_mod` without `mod` left %r "
                                   "(one float expected)" % (got,))

    # 5. The lift is not a float, so it does not get a float's bar: `titlebar =
    # float` is what a window dragged out of the layout gets, and the layout's
    # own drag never takes it out. The bar's colour is one nothing else in the
    # frame uses, so a bar anywhere during the drag is a bar
    write_config(CONFIG.replace("titlebar = none",
                                "titlebar = float\ntitlebar_height = 28"))
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        for color in ("ff0000", "0000ff", "ffff00"):
            compositor.spawn_client(
                "%s --size 200x150 --color %s" % (CLIENT, color))
            compositor.wait_mapped(len(tiled(compositor)) + 1)
        compositor.ok("settle")

        compositor.ok("pointer_press %d %d left super" % MASTER)
        compositor.ok("pointer_motion %d %d" % STACK_BOTTOM)
        compositor.ok("settle")
        frame = compositor.dump("-")
        # The focused frame's colour (effects.c, BORDER_FOCUSED), which is the
        # bar's: with `border = 0` nothing else on this frame is that colour
        # A bar is a band as wide as the window and 28 rows tall, so every
        # fourth row and column is a sample of every bar there can be: the whole
        # frame read pixel by pixel is half a million calls, which is the test
        # slowing the runner down for nothing
        bars = [(x, y) for y in range(0, HEIGHT, 4) for x in range(0, WIDTH, 4)
                if pixel(frame, x, y) == (0x00, 0x54, 0x78)]
        if bars:
            raise fx.ScenarioError("the lifted tile drew a bar: %r" % (bars[0],))
        # ...and the lift is still the lift: the window is out of the layout
        # while the press is held (the flags say float, the decorations do not)
        lifted = [line for line in tiled(compositor) if line.endswith(" float")]
        if len(lifted) != 1:
            raise fx.ScenarioError("the lift mid-drag is %r, not one float"
                                   % (tiled(compositor),))

        compositor.ok("pointer_release left")
        compositor.ok("settle")
        expect_tiled(compositor, 3, "the tiles after the reorder")

    # 6. ...and no float's shadow either: `shadow_tiled = 0` is a window that
    # has none, and the lift is still that window. The shadow's colour is a
    # magenta nothing on this screen is, and the lifted window is dragged over
    # the blue tile, so a shadow is the red channel of a pixel that reads pure
    # blue with none — the same proof as the bar's, in the other decoration
    write_config(CONFIG.replace("shadow = 0",
                                "shadow = 12\nshadow_color = #ff00ff\n"
                                "shadow_focus_color = #ff00ff\n"
                                "shadow_tiled = 0\n"))
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        for color in ("ff0000", "0000ff", "ffff00"):
            compositor.spawn_client(
                "%s --size 200x150 --color %s" % (CLIENT, color))
            compositor.wait_mapped(len(tiled(compositor)) + 1)
        compositor.ok("settle")

        compositor.ok("pointer_press %d %d left super" % MASTER)
        compositor.ok("pointer_motion %d %d" % STACK_BOTTOM)
        compositor.ok("settle")
        frame = compositor.dump("-")
        # The master column is 440 px, so the drop at (620,450) puts the lifted
        # window's left edge at 400: eight pixels outside it, over the blue
        # tile the layout gave the window that took the master column
        shadowed = [(x, y) for x in (394, 396, 398)
                    for y in range(460, 600, 20)
                    if pixel(frame, x, y)[0] > 20]
        if shadowed:
            raise fx.ScenarioError("the lifted tile drew a shadow: %r is %r"
                                   % (shadowed[0], pixel(frame, *shadowed[0])))
        lifted = [line for line in tiled(compositor) if line.endswith(" float")]
        if len(lifted) != 1:
            raise fx.ScenarioError("the lift mid-drag is %r, not one float"
                                   % (tiled(compositor),))

        compositor.ok("pointer_release left")
        compositor.ok("settle")
        expect_tiled(compositor, 3, "the tiles after the reorder")

    # 7. The two chords as lines: `mod` and Shift is *more* keys than `mod`, and
    # a press `mod` alone makes does not hold it — the file has two gestures and
    # the log says nothing. `drag_float_mod = super` with `mod = super` is a
    # chord `mod` already holds: one gesture, the log names it, and the press
    # that would reorder floats the window
    write_config(CONFIG)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        lines = drag_mod_warnings(compositor)
        if lines:
            raise fx.ScenarioError("the default chords are two, and the log "
                                   "called them one: %r" % (lines,))

    write_config(CONFIG + "drag_float_mod = super\n")
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        lines = drag_mod_warnings(compositor)
        if len(lines) != 1:
            raise fx.ScenarioError("`drag_float_mod = super` under `mod = "
                                   "super` is one gesture, and the log has "
                                   "%d line(s): %r" % (len(lines), lines))
        for color in ("ff0000", "0000ff"):
            compositor.spawn_client(
                "%s --size 200x150 --color %s" % (CLIENT, color))
            compositor.wait_mapped(len(tiled(compositor)) + 1)
        compositor.ok("settle")
        compositor.ok("pointer_press 200 300 left super")
        compositor.ok("pointer_motion 400 400")
        compositor.ok("pointer_release left")
        compositor.ok("settle")
        floats = [line for line in tiled(compositor) if line.endswith(" float")]
        if len(floats) != 1:
            raise fx.ScenarioError("one chord left %r, not one float"
                                   % (tiled(compositor),))

    os.environ.pop("WET_CONFIG", None)
    print("drag_reorder: `mod` and the left button reorder the tiles, a drop on "
          "nothing goes to the end of the list, a grid has no split, the two "
          "chords are two while the log is quiet, and the lift has no bar and "
          "no shadow")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("drag_reorder", main))
