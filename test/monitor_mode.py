#!/usr/bin/env python3
"""A monitor line that says what the screen is enabled with.

`monitor = <name> off` is one half of a monitor line: a screen that is not there.
The other half is the screen that *is* there and has to be right from the first
frame — a laptop panel that is not 4K at scale 1, a monitor on its side. Without
it a session starts on whatever wlroots calls preferred, and the only way to
change it is `wlr-randr`, which lasts until the next restart.

One line carries all three of the numbers that decide what the desktop looks
like: the mode, the scale and the transform. The scenario asserts the whole chain
with one measurement — where the second screen ends up — because the mode, the
rotation and the scale all change the *logical* size of the first one:

* 640x480 turned 90 is 480x640, at scale 2 that is 240x320, so a second screen
  placed by the order starts at x=240. Any of the three missing puts it
  somewhere else (640, 480, or 320), and the assertion says which number it saw;
* `reload` puts the file's answer back: a line that changes the mode moves the
  screens again, and a line that does not change anything costs no modeset (the
  scenario's second reload is the same line);
* the line survives into the settings mirror, which is read back: a session that
  edited nothing gets the same mode after a restart.

The screen the file says nothing about is untouched: it is the second one here,
and its presence at the right place is what makes the measurement above possible
without reading anything the compositor does not already publish.
"""

import os
import re
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600

# 640x480 turned on its side is 480x640; at scale 2 the desktop is 240x320
MODE = "640x480"
LOGICAL_WIDTH = 240


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def write_config(path, lines):
    with open(path, "w") as file:
        file.write("layout = tile\n")
        for line in lines:
            file.write("monitor = %s\n" % line)


def outputs(compositor):
    """The compositor's own description: name, size, place, enabled."""
    entries = {}
    for line in compositor.ok("outputs"):
        fields = line.split()
        entries[fields[1]] = {
            "size": fields[2],
            "place": fields[4],
            "state": fields[5],
        }
    return entries


def wait_for(compositor, condition, what, timeout=10):
    """A reload is a second later: waits for the frame that carries it."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if condition(outputs(compositor)):
            return
        time.sleep(0.05)
    raise fx.ScenarioError("%s: %s" % (what, outputs(compositor)))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    write_config(path, ["HEADLESS-1 %s scale 2 transform 90" % MODE])
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")

        # The mode the file asked for, on the screen it named
        after = outputs(compositor)
        expect(after["HEADLESS-1"]["size"] == MODE,
               "the screen is %s, not the file's %s"
               % (after["HEADLESS-1"]["size"], MODE))
        # The device pixels are the mode's: a scale and a rotation change what
        # the desktop holds, not what the panel scans out
        image = compositor.dump()
        expect((image["width"], image["height"]) == (640, 480),
               "the frame is %dx%d, not the mode's 640x480"
               % (image["width"], image["height"]))

        # The whole line, in one number: the second screen is placed by the
        # order, so its place is the first one's logical width
        compositor.ok("add_output 400 300")
        compositor.ok("settle")
        after = outputs(compositor)
        expect(after["HEADLESS-2"]["place"] == "%d,0" % LOGICAL_WIDTH,
               "the second screen starts at %s: the file's mode, rotation and "
               "scale should make the first one %d wide"
               % (after["HEADLESS-2"]["place"], LOGICAL_WIDTH))
        # ...and the screen the file says nothing about keeps its own mode
        expect(after["HEADLESS-2"]["size"] == "400x300",
               "the screen the file does not name is %s"
               % after["HEADLESS-2"]["size"])

        # The line is in the mirror, which is the file read back: a session that
        # changes nothing starts the way it ran
        settings = os.path.join(compositor.runtime, "wet", "settings")
        with open(settings) as file:
            lines = [line.strip() for line in file
                     if line.startswith("monitor =")]
        expect("monitor = HEADLESS-1 %s scale 2 transform 90" % MODE in lines,
               "the mirror says %r" % (lines,))

        # A reload with another mode: the screens move to the new size, which is
        # how a person tries a line without restarting the session
        write_config(path, ["HEADLESS-1 800x600"])
        compositor.ok("reload")
        wait_for(compositor,
                 lambda found: found["HEADLESS-2"]["place"] == "%d,0" % WIDTH,
                 "the reload did not put the screen at 800x600")
        after = outputs(compositor)
        expect(after["HEADLESS-1"]["size"] == "800x600",
               "after a reload the screen is %s" % after["HEADLESS-1"]["size"])

        # The same line again: nothing to commit, and the session is unchanged
        compositor.ok("reload")
        compositor.ok("settle")
        after = outputs(compositor)
        expect(after["HEADLESS-1"]["size"] == "800x600"
               and after["HEADLESS-2"]["place"] == "%d,0" % WIDTH,
               "a reload that changes nothing moved something: %s" % (after,))

        # A refused line does not take the session with it: the file is the one
        # from before, and `reload` reports the error instead of applying half of
        # it. The mode here is nonsense on purpose
        write_config(path, ["HEADLESS-1 100x scale 2"])
        try:
            compositor.ok("reload")
        except fx.ScenarioError as error:
            expect("monitor =" in str(error),
                   "the reload failed for another reason: %s" % error)
        else:
            raise fx.ScenarioError("a bad monitor line was accepted")
        compositor.ok("settle")
        after = outputs(compositor)
        expect(after["HEADLESS-1"]["size"] == "800x600",
               "a refused reload changed the screen to %s"
               % after["HEADLESS-1"]["size"])

    print("monitor_mode: a monitor line carries the mode, the scale and the "
          "transform, at startup and on reload")
    return 0


if __name__ == "__main__":
    sys.exit(main())
