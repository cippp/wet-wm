#!/usr/bin/env python3
"""How many workspaces a session has: `workspaces = 4`.

The number is compiled as nine — the ceiling the arrays are sized for, dwl's row
of digits — and a file says how many of them the session uses. The dots, the
wheel and `workspace <n>` follow the number, and a workspace the session does not
have is one nothing can show:

* the plate is four dots long and centred, so its left edge moves from the nine
  dots' place, the fourth dot is the last one drawn and the fifth is the
  backdrop;
* a click on the fourth dot shows workspace 4, the wheel wraps at 4 instead of
  at 9 (`scroll vertical 1` from 4 is 1), and `workspace 5` is refused with the
  count in the message.

The second run is the reload that lowers the number, which is the one case with
windows to answer for: a window on workspace 7 and one on 9, the screen on 7,
and then `workspaces = 4` in the file. A reload takes them to the last workspace
that stays — the same shape as an unplugged output's windows coming back to the
screens that are left — the view with them, and the state file says so. The
windows were not visible together before the reload, so a clamp that only moved
the numbers and never showed the windows is the mutation this catches.

The clock is not pinned: `animations = 0`, so a switch is the frame it happens
on.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
ICON = 24
PADDING = ICON // 8
THICKNESS = ICON + 2 * PADDING
DOT = ICON // 3
DOT_GAP = ICON // 6

PLATE = (29, 32, 33)
BACKGROUND = (0, 0, 0)
RED = (255, 0, 0)
BLUE = (0, 0, 255)

LIT = 200
DIM = 150


def write_config(directory, lines):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("".join(line + "\n" for line in lines))
    return path


def plate_span(frame):
    """The first and last x of the bottom plate, scanning a row above the dots."""
    y = HEIGHT - THICKNESS + 1
    columns = [x for x in range(WIDTH) if pixel(frame, x, y) == PLATE]
    if not columns:
        raise fx.ScenarioError("no infobar plate at the bottom: row %d is empty"
                               % y)
    return columns[0], columns[-1]


# The notification badge at the plate's right end (src/infobar.c): the gap the
# modules use and a dot of its own, part of the plate in every session
BADGE = ICON // 2 + DOT
# ...and the idle inhibitor's dot after it, the same gap and size
IDLE = ICON // 2 + DOT


def plate_length(count):
    return count * DOT + (count - 1) * DOT_GAP + BADGE + IDLE + 2 * PADDING


def dot_left(count):
    """The left edge of the plate of `count` dots, centred on the screen."""
    return (WIDTH - plate_length(count)) // 2


def dot_centre(count, index):
    """The centre of dot `index` (1-based) of a plate of `count` dots."""
    x = dot_left(count) + PADDING + (index - 1) * (DOT + DOT_GAP) + DOT // 2
    y = HEIGHT - THICKNESS + (THICKNESS - DOT) // 2 + DOT // 2
    return x, y


def is_lit(colour):
    return all(channel > LIT for channel in colour)


def is_dim(colour):
    return all(channel < DIM for channel in colour)


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def state(compositor):
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        return file.read().splitlines()


def current_workspace(lines):
    return int([line for line in lines
                if line.startswith("current workspace ")][0].split()[2])


def workspaces_in_state(lines):
    return [line for line in lines if line.startswith("workspace ")]


def clients(lines):
    """Each window's title, its id and the workspace it is on."""
    found = {}
    for line in lines:
        if not line.startswith("client "):
            continue
        parts = line.split()
        title = " ".join(parts[parts.index("title") + 1:])
        found[title] = (int(parts[1]),
                        int(parts[parts.index("workspace") + 1]))
    return found


DOTS_CONFIG = """\
workspaces = 4
infobar = bottom
background = #000000
animations = 0
mod = alt
"""


def four_dots(directory):
    """Four dots, a press on the fourth, the wheel wrapping at four."""
    os.environ["WET_CONFIG"] = write_config(directory, DOTS_CONFIG.splitlines())
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        frame = compositor.dump("-")
        left, right = plate_span(frame)
        expect(left == dot_left(4),
               "the plate of four dots starts at %d, not %d"
               % (left, dot_left(4)))
        expect(right == left + plate_length(4) - 1,
               "the plate ends at %d, not where four dots put it" % right)

        expect(is_lit(pixel(frame, *dot_centre(4, 1))),
               "workspace 1's dot is not lit")
        expect(is_dim(pixel(frame, *dot_centre(4, 4))),
               "workspace 4's dot is lit before anything chose it")

        # A press on the last dot: workspace 4 is the last one there is
        compositor.ok("pointer_motion %d %d" % dot_centre(4, 4))
        compositor.ok("pointer_press %d %d left" % dot_centre(4, 4))
        compositor.ok("settle")
        expect(compositor.ok("workspace") == ["workspace 4"],
               "a press on the fourth dot did not show workspace 4")

        # ...and the wheel turns inside those four, wrapping at both ends
        compositor.ok("scroll vertical 1")
        compositor.ok("settle")
        expect(compositor.ok("workspace") == ["workspace 1"],
               "a wheel forward from 4 did not wrap to 1")
        compositor.ok("scroll vertical -1")
        compositor.ok("settle")
        expect(compositor.ok("workspace") == ["workspace 4"],
               "a wheel back from 1 did not wrap to 4")

        try:
            compositor.ok("workspace 5")
        except fx.ScenarioError as error:
            expect("4 workspaces" in str(error),
                   "the refusal does not name the count: %s" % error)
        else:
            raise fx.ScenarioError("a session of four showed workspace 5")


SHRINK_CONFIG = """\
layout = tile
gaps = 0
border = 0
infobar = bottom
background = #000000
animations = 0
workspaces = 9
mod = alt
bind alt+shift+k = send 7
bind alt+shift+j = send 9
"""


def shrink_on_reload(directory):
    """Two windows on 7 and 9, a screen on 7, and a reload to four."""
    path = write_config(directory, SHRINK_CONFIG.splitlines())
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for colour, title in (("ff0000", "seven"), ("0000ff", "nine")):
            compositor.spawn_client("%s --size 300x200 --color %s --title %s"
                                    % (CLIENT, colour, title))
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")

        for title, key in (("seven", "alt+shift+k"), ("nine", "alt+shift+j")):
            found = clients(state(compositor))
            compositor.ok("focus %d" % found[title][0])
            compositor.ok("key %s" % key)
            compositor.ok("settle")

        compositor.ok("workspace 7")
        compositor.ok("settle")
        lines = state(compositor)
        found = clients(lines)
        expect(current_workspace(lines) == 7,
               "the screen is on workspace %d, not 7"
               % current_workspace(lines))
        expect(found.get("seven", (0, 0))[1] == 7
               and found.get("nine", (0, 0))[1] == 9,
               "the windows are on %r, not 7 and 9"
               % {title: workspace for title, (_, workspace)
                  in found.items()})

        # The line that lowers the number: the workspaces 5..9 go, and their
        # windows come to 4 — the last one that stays
        write_config(directory, SHRINK_CONFIG.replace(
            "workspaces = 9", "workspaces = 4").splitlines())
        compositor.ok("reload")
        compositor.ok("settle")

        lines = state(compositor)
        found = clients(lines)
        expect(current_workspace(lines) == 4,
               "after the reload the screen is on workspace %d, not 4"
               % current_workspace(lines))
        expect(len(workspaces_in_state(lines)) == 4,
               "state lists %d workspaces, not 4"
               % len(workspaces_in_state(lines)))
        expect(all(workspace == 4 for _, workspace in found.values()),
               "the windows are on %r, not all on 4"
               % {title: workspace for title, (_, workspace)
                  in found.items()})

        # Both are drawn, which the state's numbers alone do not say: before the
        # reload one was on a workspace nobody was looking at
        frame = compositor.dump("-")
        master = pixel(frame, 100, 100)
        stack = pixel(frame, WIDTH - 100, 100)
        expect({master, stack} == {RED, BLUE},
               "after the reload the screen is %r and %r, not the two windows"
               % (master, stack))

        # ...and the dots are the four the session now has
        left, right = plate_span(frame)
        expect(left == dot_left(4),
               "after the reload the plate starts at %d, not %d"
               % (left, dot_left(4)))
        expect(right == left + plate_length(4) - 1,
               "after the reload the plate ends at %d, not where four dots put "
               "it" % right)
        expect(is_lit(pixel(frame, *dot_centre(4, 4))),
               "after the reload workspace 4's dot is not lit")


def main():
    directory = tempfile.mkdtemp()
    four_dots(directory)
    shrink_on_reload(directory)
    print("workspaces_count: the session's number sets the dots, the wheel, "
          "`workspace <n>`, and a reload moves the windows of the workspaces "
          "it drops to the last one that stays")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("workspaces_count", main))
