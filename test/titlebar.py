#!/usr/bin/env python3
"""The title bar: the strip above a floating window, and what it does.

A floating window has no cell to be dragged by and no name on it, so this WM
draws one: the window's title, a close button, a max button and a minimize one at
the right end, and the rest of the strip is the handle. `titlebar = float` (the
default) gives it to the floating windows only, `all` to the tiled ones too, and
`none` is the border alone — the picture this compositor had before there was a
bar.

The bar is outside the window's box, the way the border is: the window keeps the
place and size the layout gave it, and the bar is drawn above, which is why the
pixels below it are still the window's.

What the scenario asserts, one property each:

* the bar is above the window and as wide as it: the pixel just above the
  window's top edge is the bar's colour, the one above the bar is the backdrop,
  and the window's own first row is still the window;
* the bar's background is the focused border's colour, so the focus is said in
  one place and not two;
* the three buttons are at the right end, close last, in the colours the file
  gives them — held back at rest, and the one under the pointer is the colour
  itself, which a rebuild of the bar does not take back;
* a colour with an alpha is read as `#RRGGBBAA` and drawn blended with what is
  under it, the scene's premultiplied way;
* the title is drawn: after a rename the bar holds pixels that are neither its
  background nor a button's, and the rename arrives without the window drawing
  again — the bar is not waiting for the next commit to notice;
* a press on the strip drags the window without a key, and the bar moves with
  it;
* a double click fills the screen, the bar stays on it, and a second double
  click (or the max button) puts the window back;
* a press near a window's right edge resizes it without a key — the invisible
  band — and the window grows by the pointer's travel;
* the close button closes the window;
* the minimize button is the infobar's cell asked from the other end: the
  window leaves the screen, the focus leaves it, and the bar keeps a cell;
* `titlebar_height` moves the bar's top edge and nothing else;
* `titlebar = none` is the border alone: the pixels above the window are the
  backdrop, and the window's first row is its own;
* `titlebar = all` gives a tiled window a bar too, above its tile;
* Super+f on a tiled window builds one in that press, though the window keeps the
  box it had and nothing about it is resized.

Mutations caught: the bar drawn over the window instead of above it (the
window's first row would be the bar's colour); the bar's colour not following
the focus (an unfocused window's bar is still the focused one); the strip not
being a handle (the drag moves nothing); the double click ignored (the window
stays `normal`); the band left out (the window keeps its width); the close button wired to nothing; the minimize button wired to the max one or to
nothing; the bar left for a resize after the float key; a button
that keeps its full colour with no pointer on it; a button that never takes its colour under the pointer; a rebuild that forgets the pointer; the alpha read as part of the colour instead of the top byte; the height read from
the font instead of the file; and `none` still drawing a bar.

Not covered: the resize cursor. The fixture has no cursor to draw, and the
shape is the theme's; `pointer_edges_update()` is the one place it is set.
"""

import os
import re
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

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
BLUE = (0, 0, 255)
# The focused border's colour, which is also the focused bar's:
# effects.c's BORDER_FOCUSED, and the one `placement.py` checks
FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)
CLOSE = (192, 80, 80)
MAX = (79, 157, 90)
MINIMIZE = (192, 160, 80)

WIN_W, WIN_H = 300, 200
WIN_X, WIN_Y = 100, 100
BAR = 30
# A button's side: the bar's height less the air it keeps at its top and bottom
# (`button_side()`: TITLEBAR_PAD is 6). Three of them sit at the right end, close
# at the corner, then max, then minimize
SIDE = BAR - 12

CONFIG = """\
layout = float
# The fixture's window floats from the start, which is what a bar is for
rule = umbrella-toplevel * float
border = 0
gaps = 0
out_gaps = 0
blur = 0 0
shadow = 0
radius = 0
background = #00ff00
titlebar = %s
titlebar_height = %d
titlebar_close_color = #c05050
titlebar_max_color = #4f9d5a
titlebar_minimize_color = #c0a050
"""


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError("titlebar: " + message)


def write_config(path, mode="float", height=BAR, extra=""):
    with open(path, "w") as file:
        file.write(CONFIG % (mode, height) + extra)
    os.environ["WET_CONFIG"] = path


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def clients(compositor):
    with open(os.path.join(compositor.runtime, "wet", "state")) as file:
        return [line for line in file.read().splitlines()
                if line.startswith("client ")]


def geom_of(lines, client):
    """The `geom` of one window in a state dump, as (position, size)."""
    for line in lines:
        fields = line.split()
        if int(fields[1]) != client or "geom" not in fields:
            continue
        at = fields.index("geom")
        return fields[at + 1], fields[at + 2]
    return None


def client_words(compositor):
    """The state of the only window, as words: `normal`, `maximized`, `float`."""
    lines = clients(compositor)
    expect(len(lines) == 1, "the state has %d windows, not one" % len(lines))
    return lines[0].split()


def wait_for_log(compositor, text, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        with open(compositor.log_path, "r", errors="replace") as log:
            if text in log.read():
                return
        time.sleep(0.05)
    raise fx.ScenarioError("titlebar: the log has no %r" % text)


def bar_right(image):
    """Where the bar under the window at WIN_X ends, found in the picture: the
    rightmost pixel of the bar's row that is the bar or one of its buttons."""
    row = WIN_Y - BAR // 2
    bar = (FOCUSED, CLOSE, MAX, MINIMIZE, rest(CLOSE), rest(MAX), rest(MINIMIZE))
    for x in range(WIDTH - 1, WIN_X, -1):
        if fx.pixel(image, x, row) in bar:
            return x
    return -1


def rest(colour):
    """A button's colour when the pointer is not on it: six tenths of it over the
    bar's, which is what an alpha of 0x99 means."""
    return tuple(round(0.6 * a + 0.4 * b) for a, b in zip(colour, FOCUSED))


def ink_in(image, box):
    """How many pixels in `box` are neither the bar's colour nor a button's: the
    title, drawn in the bar."""
    left, top, right, bottom = box
    count = 0
    for y in range(top, bottom):
        for x in range(left, right):
            colour = fx.pixel(image, x, y)
            if colour not in (FOCUSED, CLOSE, MAX, MINIMIZE):
                count += 1
    return count


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    # The plate at the bottom, because the minimize button is the infobar's
    # cell asked from the bar's end: with no bar there is no way back, so the
    # button is not drawn at all and the bar would have two
    write_config(path, extra="infobar = bottom\n")

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test", "-d"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff0000 --log-toplevels"
                                % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 1")
        # Floated and put where the checks below expect it: `move` is the
        # window's box, and the bar is above that box
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))

        # The bar: above the window, as wide as it, the focused colour, and the
        # window's own top row still the window's
        image = frame(compositor)
        check_pixel(image, WIN_X + 150, WIN_Y - 1, "the bar's bottom row",
                    want=FOCUSED)
        check_pixel(image, WIN_X + 150, WIN_Y - BAR + 1, "the bar's top row",
                    want=FOCUSED)
        check_pixel(image, WIN_X + 150, WIN_Y - BAR - 5, "above the bar",
                    want=BACKGROUND)
        check_pixel(image, WIN_X + 150, WIN_Y, "the window's first row",
                    want=RED)
        check_pixel(image, WIN_X + 150, WIN_Y + 100, "the window", want=RED)
        # ...and the bar ends where the window ends: the pixel past its right
        # edge is the backdrop
        check_pixel(image, WIN_X + WIN_W + 2, WIN_Y - BAR // 2, "past the bar",
                    want=BACKGROUND)

        # The buttons, at the right end: close last, then max, then minimize —
        # in their own colours, held back until the pointer is on them
        close = (WIN_X + WIN_W - SIDE // 2, WIN_Y - BAR // 2)
        max = (WIN_X + WIN_W - SIDE - SIDE // 2, WIN_Y - BAR // 2)
        minimize = (WIN_X + WIN_W - 2 * SIDE - SIDE // 2, WIN_Y - BAR // 2)
        check_pixel(image, close[0], close[1], "close at rest",
                    want=rest(CLOSE))
        check_pixel(image, max[0], max[1], "max at rest", want=rest(MAX))
        check_pixel(image, minimize[0], minimize[1], "minimize at rest",
                    want=rest(MINIMIZE))

        # The pointer makes one button its colour and leaves the other one be:
        # the pair is what tells a press where to go, not only a drawing
        compositor.ok("pointer_motion %d %d" % max)
        image = frame(compositor)
        check_pixel(image, max[0], max[1], "max under the pointer", want=MAX)
        check_pixel(image, close[0], close[1], "close while max is hovered",
                    want=rest(CLOSE))

        compositor.ok("pointer_motion %d %d" % close)
        image = frame(compositor)
        check_pixel(image, close[0], close[1], "close under the pointer",
                    want=CLOSE)
        check_pixel(image, max[0], max[1], "max while close is hovered",
                    want=rest(MAX))
        check_pixel(image, minimize[0], minimize[1],
                    "minimize while close is hovered", want=rest(MINIMIZE))

        compositor.ok("pointer_motion %d %d" % minimize)
        image = frame(compositor)
        check_pixel(image, minimize[0], minimize[1],
                    "minimize under the pointer", want=MINIMIZE)
        check_pixel(image, close[0], close[1], "close while minimize is hovered",
                    want=rest(CLOSE))

        # ...and back on close, which is where the next checks leave it
        compositor.ok("pointer_motion %d %d" % close)
        image = frame(compositor)
        check_pixel(image, close[0], close[1], "close under the pointer again",
                    want=CLOSE)

        # A window that keeps drawing has its bar rebuilt around the pointer —
        # a corner change here stands in for the commits a terminal makes while
        # the button is held — and the button under the pointer stays lit:
        # a rebuild is not the pointer leaving
        compositor.ok("corner_radii 6 6 6 6")
        image = frame(compositor)
        check_pixel(image, close[0], close[1], "close under the pointer, reborn",
                    want=CLOSE)
        check_pixel(image, max[0], max[1], "max while close is hovered, reborn",
                    want=rest(MAX))
        compositor.ok("corner_radii 0 0 0 0")
        image = frame(compositor)
        check_pixel(image, close[0], close[1], "close after the second rebuild",
                    want=CLOSE)

        # ...and it gives it back when it leaves, which is the whole hover
        compositor.ok("pointer_motion %d %d" % (WIN_X + 150, WIN_Y + 100))
        image = frame(compositor)
        check_pixel(image, close[0], close[1], "close after the pointer left",
                    want=rest(CLOSE))
        check_pixel(image, max[0], max[1], "max after the pointer left",
                    want=rest(MAX))

        # The title: the bar is lettered, and a rename reaches it — the line is
        # drawn again, so the ink is not the one it had
        region = (WIN_X + 1, WIN_Y - BAR + 1, WIN_X + 200, WIN_Y - 1)
        before = ink_in(image, region)
        expect(before > 0, "the bar has no title on it")
        compositor.client_command("title-only renamed")
        compositor.ok("settle")
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            with open(compositor.log_path, "r", errors="replace") as log:
                if "umbrella: toplevel title renamed" in log.read():
                    break
            time.sleep(0.05)
        image = frame(compositor)
        after = ink_in(image, region)
        expect(after > 0, "the bar has no title after the window renamed itself")
        expect(after != before,
               "the bar still draws the %d ink pixels of the old title"
               % before)

        # The strip is the handle: a drag without a key moves the window, and
        # the bar goes with it
        compositor.ok("pointer_press %d %d left" % (WIN_X + 150, WIN_Y - BAR // 2))
        compositor.ok("pointer_motion %d %d" % (WIN_X + 350, WIN_Y - BAR // 2 + 50))
        compositor.ok("pointer_release left")
        image = frame(compositor)
        check_pixel(image, WIN_X + 350, WIN_Y + 80, "the dragged window",
                    want=RED)
        check_pixel(image, WIN_X + 350, WIN_Y - BAR // 2 + 50, "the bar with it",
                    want=FOCUSED)

        # A double click fills the screen: the bar stays, at the top, and the
        # window below it — so the click that filled it is also what empties it
        x, y = WIN_X + 350, WIN_Y - BAR // 2 + 50
        for _ in range(2):
            compositor.ok("pointer_press %d %d left" % (x, y))
            compositor.ok("pointer_release left")
        image = frame(compositor)
        words = client_words(compositor)
        expect("maximized" in words,
               "a double click on the bar left the window %r" % (words,))
        check_pixel(image, WIDTH // 2, 1, "the bar on a maximized window",
                    want=FOCUSED)
        check_pixel(image, WIDTH // 2, BAR + 10, "the maximized window",
                    want=RED)

        # ...and the max button empties it again
        compositor.ok("pointer_press %d %d left" % (WIDTH - BAR - 5, BAR // 2))
        compositor.ok("pointer_release left")
        compositor.ok("settle")
        words = client_words(compositor)
        expect("normal" in words,
               "the max button left the window %r" % (words,))
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))

        # The invisible band: a press 3 px inside the right edge resizes the
        # window by what the pointer travels
        compositor.ok("pointer_press %d %d left" % (WIN_X + WIN_W - 3,
                                                   WIN_Y + 100))
        compositor.ok("pointer_motion %d %d" % (WIN_X + WIN_W + 47,
                                                WIN_Y + 100))
        compositor.ok("pointer_release left")
        image = frame(compositor)
        check_pixel(image, WIN_X + WIN_W + 40, WIN_Y + 100,
                    "the window grown by the band", want=RED)
        # The bar grew with it: its right end is past where the window used to
        # end, and the bar's own colour is read clear of the buttons there
        grown = bar_right(image)
        expect(grown >= WIN_X + WIN_W + 40,
               "the bar did not grow with the window: it ends at %d" % grown)
        check_pixel(image, grown - 3 * SIDE - 5, WIN_Y - BAR // 2,
                    "the bar with it", want=FOCUSED)

        # The close button closes the window. Where it is depends on how wide
        # the window came out of the resize, so the bar's right end is read from
        # the picture rather than computed
        right = bar_right(image)
        expect(right > WIN_X + 100, "the bar has no right end: %d" % right)
        compositor.ok("pointer_press %d %d left" % (right - 5,
                                                   WIN_Y - BAR // 2))
        compositor.ok("pointer_release left")
        # The fixture's window ignores the close request, so what the scenario
        # can see is the request itself: the button is wired to the close path
        # and not to the drag
        wait_for_log(compositor, "wet: client 1 close requested")

        # The height is the file's: a taller bar moves its top edge up by as
        # much, and the window stays where it is
        compositor.spawn_client("%s --size %dx%d --color ff0000"
                                % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 2")
        write_config(path, "float", 54)
        compositor.ok("reload")
        compositor.ok("move 2 %d %d" % (WIN_X, WIN_Y))
        image = frame(compositor)
        check_pixel(image, WIN_X + 150, WIN_Y - 54 + 2, "the taller bar's top",
                    want=FOCUSED)
        check_pixel(image, WIN_X + 150, WIN_Y - 54 - 5, "above the taller bar",
                    want=BACKGROUND)
        check_pixel(image, WIN_X + 150, WIN_Y + 2, "the window under it",
                    want=RED)

        # `titlebar = none` is the border alone: nothing above the window
        write_config(path, "none", BAR)
        compositor.ok("reload")
        compositor.ok("move 2 %d %d" % (WIN_X, WIN_Y))
        image = frame(compositor)
        check_pixel(image, WIN_X + 150, WIN_Y - 5, "above a window with no bar",
                    want=BACKGROUND)
        check_pixel(image, WIN_X + 150, WIN_Y, "the window's own first row",
                    want=RED)

        # The bar says who has the focus, with the resting border's colour on
        # the window that does not: a second window takes it, and the first
        # one's bar changes without being rebuilt
        write_config(path)
        compositor.ok("reload")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.spawn_client("%s --size 200x150 --color 0000ff"
                                % CLIENT, control=True)
        compositor.ok("wait_mapped 2")
        image = frame(compositor)
        check_pixel(image, WIN_X + 150, WIN_Y - BAR // 2,
                    "an unfocused window's bar", want=UNFOCUSED)

        # The minimize button is the infobar's cell asked from the other end: a
        # press takes the window off the screen and the focus off it, and the
        # box it had is kept, because that box is what the cell brings back.
        # The other window goes out of the way first: it is as wide as this one
        # and its bar is at the same height, so it covers the bar being read
        # The plate comes with this window: the minimize button is the infobar's
        # cell asked from the bar's end, so a session with no bar has no way back
        # and refuses to minimize — which `client_set_minimized()` says in the
        # log. It reserves its room, so nothing is laid out under it
        write_config(path, extra="infobar = bottom\ninfobar_space = 1\n")
        compositor.ok("reload")
        compositor.ok("move 2 500 300")
        compositor.ok("focus 1")
        image = frame(compositor)
        check_pixel(image, WIN_X + 150, WIN_Y + 100, "the window before it goes",
                    want=RED)
        before = clients(compositor)
        # The window came out of the resize wider, so the button is found from
        # the bar's right end: three sides in from it is minimize's middle
        right = bar_right(image)
        expect(right > WIN_X + 100, "the bar has no right end: %d" % right)
        at = (right + 1 - 3 * SIDE + SIDE // 2, WIN_Y - BAR // 2)
        compositor.ok("pointer_press %d %d left" % at)
        compositor.ok("pointer_release left")
        image = frame(compositor)
        check_pixel(image, WIN_X + 150, WIN_Y + 100,
                    "the minimized window's place", want=BACKGROUND)
        check_pixel(image, WIN_X + 150, WIN_Y - BAR // 2,
                    "the bar of the minimized window", want=BACKGROUND)
        focus = compositor.ok("focused")
        expect(focus and focus[0] != "focused 1",
               "the minimized window kept the focus: %r" % (focus,))
        after = clients(compositor)
        expect(geom_of(after, 1) == geom_of(before, 1),
               "minimizing from the bar moved the window's box: %r to %r"
               % (geom_of(before, 1), geom_of(after, 1)))

    # `titlebar = all`: a tiled window gets the bar too, above its tile
    with open(path, "w") as file:
        # A tiled window this time: the rule that floated the window above has
        # no place here, and the tile is what the bar is measured against
        file.write(CONFIG.replace("layout = float", "layout = tile")
                   .replace("rule = umbrella-toplevel * float\n", "")
                   % ("all", BAR))
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test", "-d"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff0000"
                                % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        image = frame(compositor)
        check_pixel(image, WIDTH // 2, 1, "a tiled window's bar", want=FOCUSED)
        check_pixel(image, WIDTH // 2, BAR + 10, "the tiled window", want=RED)
        check_pixel(image, WIDTH // 2, HEIGHT - 5, "the tile's bottom row",
                    want=RED)

        # A tiled window's bar has two buttons and not three: minimize is for a
        # window that can leave the screen and come back from a cell of the
        # infobar, and a tile cannot — so the button is not drawn at all, and the
        # two that are keep the corner. A button that was there and did nothing
        # would be worse than a button that is not
        side = BAR - 12
        close_at = (WIDTH - side // 2, BAR // 2)
        max_at = (WIDTH - side - side // 2, BAR // 2)
        third = (WIDTH - 2 * side - side // 2, BAR // 2)
        compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT // 2))
        image = frame(compositor)
        check_pixel(image, close_at[0], close_at[1],
                    "the tiled window's close", want=rest(CLOSE))
        check_pixel(image, max_at[0], max_at[1], "the tiled window's max",
                    want=rest(MAX))
        check_pixel(image, third[0], third[1],
                    "where minimize would be on a tile", want=FOCUSED)

    # Super+f: the bar follows what the window is, not what its box is. A tiled
    # window has none, and the key that makes it floating is the only thing that
    # changed — the box it keeps is the box it had, so nothing resized it, and a
    # bar that waits for a resize is a bar that is not there
    with open(path, "w") as file:
        file.write(CONFIG.replace("layout = float", "layout = tile")
                   .replace("rule = umbrella-toplevel * float\n", "")
                   % ("float", BAR))
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test", "-d"]) as compositor:
        # Two of them: `smart_border` leaves the lone tiled window bare, and a
        # window that goes from bare to framed would be rebuilt for a reason the
        # float key did not give it
        compositor.spawn_client("%s --size %dx%d --color ff0000"
                                % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.spawn_client("%s --size %dx%d --color 0000ff"
                                % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        compositor.ok("key f")
        # Where the bar can be seen: the floated window kept the tile's box, and
        # its bar is above that box
        compositor.ok("move 2 %d %d" % (WIN_X, WIN_Y))
        image = frame(compositor)
        check_pixel(image, WIN_X + 150, WIN_Y - BAR // 2,
                    "the bar of a window that was just floated", want=FOCUSED)
        check_pixel(image, WIN_X + 150, WIN_Y + 2,
                    "the window under that bar", want=BLUE)

    # A translucent colour: `#RRGGBBAA` is read with the alpha last, and what it
    # draws is that colour blended with what is under it — the scene blends
    # premultiplied, so half of #444444 over the green backdrop is the colour
    # with the backdrop showing through, not a brighter grey
    with open(path, "w") as file:
        file.write(CONFIG % ("float", BAR)
                   + "border_unfocused = #44444480\n")
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff0000"
                                % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.spawn_client("%s --size 200x150 --color 0000ff"
                                % CLIENT, control=True)
        compositor.ok("wait_mapped 2")
        compositor.ok("move 2 500 300")
        image = frame(compositor)
        check_pixel(image, WIN_X + 150, WIN_Y - BAR // 2,
                    "a translucent bar over the backdrop",
                    want=(34, 161, 34))

    # The bar is part of the ring: with a gradient on, the bar and the ring are
    # painted against the *window's* box grown by the bar, so the bar continues
    # the ramp upwards instead of starting one of its own — a bar measured
    # against itself would be a full red-to-blue ramp in its own height, and the
    # colours would not meet at its bottom edge
    with open(path, "w") as file:
        file.write(CONFIG.replace("border = 0", "border = 4")
                   % ("float", BAR)
                   + "gradient = 0\ngradient_from = ff0000\n"
                   + "gradient_to = 0000ff\n")
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff0000"
                                % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y + 50))
        image = frame(compositor)
        bar = pixel(image, WIN_X + 150, WIN_Y + 50 - BAR // 2)
        ring = pixel(image, WIN_X - 2, WIN_Y + 50 - BAR // 2)
        expect(all(abs(a - b) <= 6 for a, b in zip(bar, ring)),
               "the bar is %r at the ring's height, the ring %r" % (bar, ring))
        # ...and the ramp runs through both: near the top of the range the bar
        # is blue, a little further down it is not
        top = pixel(image, WIN_X + 150, WIN_Y + 50 - BAR + 4)
        expect(abs(top[2] - 255) <= 16 and top[0] <= 16,
               "the top of the bar is %r, not the ramp's blue" % (top,))

    # A workspace laid out floating has no tiled window on it at all, so
    # `titlebar = float` is the bar for every window there — the question is the
    # layout's as much as the window's own flag, which is what the minimize
    # button and the drags ask too. A bar that reads only the flag is a float
    # with no bar on the one layout where every window is a float
    with open(path, "w") as file:
        file.write(CONFIG.replace("rule = umbrella-toplevel * float\n", "")
                   % ("float", BAR))
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff0000"
                                % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        image = frame(compositor)
        check_pixel(image, WIN_X + 150, WIN_Y - BAR // 2,
                    "the bar of a window on a floating workspace", want=FOCUSED)
        check_pixel(image, WIN_X + 150, WIN_Y + 2,
                    "the window under that bar", want=RED)

    print("titlebar: the bar above a float, its buttons and the band around it")
    return 0


if __name__ == "__main__":
    sys.exit(main())
