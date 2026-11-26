#!/usr/bin/env python3
"""`pointer_screen`: a window that maps is born on the screen the pointer is on.

dwl's `selmon` is the screen a new window joins, and it is the one the person is
looking at: the pointer is where they are. The rule is the layout's — a window's
screen is the screen under its corner — so a tiled window whose box the layout
hands out is placed on the pointer's screen by moving its corner there first, and
a float is given its whole box on it.

Three windows, and each one is a way the rule can be wrong:

* the first window maps with the pointer on the second screen: it is tiled there
  and not on the first one, where a window that maps at the origin would land;
* the second window joins it there, so the rule is the mapping window's and not
  something that only happens when the screen is empty;
* a window that floats with the pointer back on the first screen is on the first
  screen — the same rule through the float placement, which is the other path to
  `place_output()`.

What it catches: a new window at `0,0` instead of the pointer's screen — the
fixture used to skip the placement a session does, so this test could not exist;
and a tiled window moved but not placed by the layout, which would leave it in
the corner of the right screen instead of in the tiling.

The mutation this is written against: drop the placement from the map path in
`handle_client_map()`, and every window here reports the first screen.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

# No bar and no gaps: the box a window gets is the screen's, which is what this
# is about
CONFIG = """\
layout = tile
gaps = 0
out_gaps = 0
border = 0
titlebar = none
"""


def expect(condition, message):
    if not condition:
        raise SystemExit("pointer_screen: " + message)


def clients(compositor):
    """The `state` lines of the windows, by id."""
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        lines = file.read().splitlines()
    found = {}
    for line in lines:
        if not line.startswith("client "):
            continue
        fields = line.split()
        found[int(fields[1])] = {
            "output": fields[fields.index("output") + 1],
            "geom": fields[fields.index("geom") + 1],
        }
    return found


def wait_for(compositor, message, condition):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        compositor.ok("settle")
        if condition(clients(compositor)):
            return
    raise fx.ScenarioError("pointer_screen: %s: %r"
                           % (message, clients(compositor)))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # The second screen: the fixture's output is the first one, this is the
        # one beside it
        compositor.ok("add_output %d %d" % (WIDTH, HEIGHT))
        second = compositor.outputs()[0]
        first = compositor.outputs()[1]
        expect((first, second) == ("HEADLESS-1", "HEADLESS-2"),
               "the screens are %r and %r" % (first, second))

        # The pointer is on the second screen: the window is born there
        compositor.ok("pointer %d 300" % (WIDTH + WIDTH // 2))
        compositor.spawn_client("%s --size 300x200 --color ff0000 --title one"
                                % CLIENT)
        compositor.ok("wait_mapped 1")
        wait_for(compositor, "the first window is not on the pointer's screen",
                 lambda found: found.get(1, {}).get("output") == second)

        # And the next one joins it: the rule is the mapping window's
        compositor.spawn_client("%s --size 300x200 --color 00ff00 --title two"
                                % CLIENT)
        compositor.ok("wait_mapped 2")
        wait_for(compositor, "the second window is not with the first",
                 lambda found: found.get(2, {}).get("output") == second
                 and found.get(1, {}).get("output") == second)

        # The float path: the same rule, through the placement a float gets
        compositor.ok("pointer 300 300")
        compositor.ok("key f")
        wait_for(compositor, "the float is not on the pointer's screen",
                 lambda found: found.get(2, {}).get("output") == first)

    print("pointer_screen: a window that maps, tiled or floating, is born on "
          "the screen the pointer is on")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("pointer_screen", main))
