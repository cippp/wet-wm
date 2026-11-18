#!/usr/bin/env python3
"""A place for a screen, in the file.

A screen's position was the layout's: the order places them left to right, and
the only way to say anything else was `wlr-randr --pos` — which lasts until the
next restart, and leaves a session that comes back in the order it did before.
`pos <x>,<y>` on a `monitor` line is the same place the protocol sets, with the
order carrying on from the placed screen's right edge for the ones after it.

The line is not the "whole answer" the mode and the scale are: a place is the
screen's slot in the layout, not a property of the panel, so a line that stops
naming one leaves the screen where it is instead of dropping it back into the
order. That is the second half of the scenario, and the scenario also pins that a
reload moves a screen whose line moved — the file is the thing a person edits to
try an arrangement.

One screen is placed by the file and one by the order, which is the measurement:
`HEADLESS-3` is added last and lands beside `HEADLESS-2` where *it* is, not at the
first screen's right edge, because the order walks the screens and carries on from
each one's box.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600

CONFIG = """\
layout = float
background = #00ff00
monitor = HEADLESS-1 pos 0,0
monitor = HEADLESS-2 pos 900,0
"""

# The same two screens, the second one below the first: a place and no mode, so
# the line is the place and the panel keeps its own size
BELOW = """\
layout = float
background = #00ff00
monitor = HEADLESS-1 pos 0,0
monitor = HEADLESS-2 pos 0,600
"""

# ...and the place taken away again: what a screen has keeps
UNPLACED = """\
layout = float
background = #00ff00
monitor = HEADLESS-1 pos 0,0
"""


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def write_config(path, text=CONFIG):
    with open(path, "w") as file:
        file.write(text)


def places(compositor):
    entries = {}
    for line in compositor.ok("outputs"):
        fields = line.split()
        entries[fields[1]] = {"place": fields[4], "size": fields[2]}
    return entries


def wait_for_place(compositor, name, place, what, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        found = places(compositor)
        if found.get(name, {}).get("place") == place:
            return
        compositor.ok("settle")
        time.sleep(0.05)
    raise fx.ScenarioError("%s: %s is at %s, in %s"
                           % (what, name, places(compositor).get(name),
                              places(compositor)))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    write_config(path)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")

        # The second screen is added after the first, so the order alone would put
        # it at 800,0: the file's 900 is what places it
        compositor.ok("add_output 400 300")
        compositor.ok("settle")
        wait_for_place(compositor, "HEADLESS-2", "900,0",
                       "the file's place was not applied")

        # A screen nobody placed goes after the last placed one's right edge —
        # HEADLESS-2 is at 900 and 400 wide, so the order carries on at 1300 and
        # not at the first screen's 800
        compositor.ok("add_output 200 200")
        compositor.ok("settle")
        after = places(compositor)
        expect(after["HEADLESS-3"]["place"] == "1300,0",
               "the unplaced screen is at %s, not at the placed screen's right "
               "edge at 1300,0" % after["HEADLESS-3"]["place"])

        # The file is the thing a person edits to try an arrangement: a reload
        # moves the screen whose line moved
        write_config(path, BELOW)
        compositor.ok("reload")
        wait_for_place(compositor, "HEADLESS-2", "0,600",
                       "the reload did not move the screen")

        # ...and a line that stops naming a place leaves the screen there: a place
        # is the layout's slot and not a property of the panel, so it is not part
        # of what the line answers for
        write_config(path, UNPLACED)
        compositor.ok("reload")
        compositor.ok("settle")
        after = places(compositor)
        expect(after["HEADLESS-2"]["place"] == "0,600",
               "a line without a place dropped the screen back to %s"
               % after["HEADLESS-2"]["place"])

    print("monitor_position: a monitor line can place a screen, the reload moves "
          "it, and a line without one leaves the screen where it is")
    return 0


if __name__ == "__main__":
    sys.exit(main())
