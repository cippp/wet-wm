#!/usr/bin/env python3
"""A monitor line that names the screen and not the port.

`monitor = eDP-1 ...` names a connector, and a connector's number is the cable's:
a dock, a cable turned round or another enumeration moves the rule to a different
screen or to none at all, and the session starts on whatever wlroots calls
preferred. The screen itself says what it is — wlroots publishes a description per
output — so a quoted name in a line is matched against that, without case, as a
substring: `monitor = "U2720Q" 2560x1440` is a rule that follows the monitor.

Two lines can name the same screen, and the connector's is the one that wins: it
is the more specific of the two, and it is the one a person can read off `outputs`
when the description is a vendor string they did not parse.

The fixture's headless outputs are a real description each (`Headless output 1`,
`Headless output 2`), which is what makes this testable without a panel. The
assertions are the modes the screens end up with, read from `outputs`, and the
quoted lines in the settings mirror — a dump that forgot the quotes would come
back as a rule for a connector nobody has, so the mirror is the second witness.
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

# The first screen is named twice: the description says 800x600, the connector
# says 320x200, and the connector is the answer. The second screen is named by
# its description only, and in the wrong case on purpose.
CONFIG = """\
layout = float
background = #00ff00
monitor = "Headless output 1" 800x600
monitor = HEADLESS-1 320x200
monitor = "headless output 2" 640x480
"""

# A screen nobody has: a line that matches nothing leaves every screen alone
STRANGER = CONFIG + "monitor = \"U2720Q\" 1920x1080\n"


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def write_config(path, text=CONFIG):
    with open(path, "w") as file:
        file.write(text)


def outputs(compositor):
    """The compositor's own description: name, size, place, enabled."""
    entries = {}
    for line in compositor.ok("outputs"):
        fields = line.split()
        entries[fields[1]] = {"size": fields[2], "place": fields[4]}
    return entries


def wait_for_size(compositor, name, size, what, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        found = outputs(compositor)
        if found.get(name, {}).get("size") == size:
            return
        compositor.ok("settle")
        time.sleep(0.05)
    raise fx.ScenarioError("%s: %s is %s in %s"
                           % (what, name, outputs(compositor).get(name),
                              outputs(compositor)))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    write_config(path)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")

        # The connector's line wins over the description's, on the screen both
        # name: the file says two things and the specific one is the answer
        wait_for_size(compositor, "HEADLESS-1", "320x200",
                      "the connector's line did not win")

        # ...and the description reaches the screen the file did not name by
        # connector, matched without case
        compositor.ok("add_output 400 300")
        compositor.ok("settle")
        wait_for_size(compositor, "HEADLESS-2", "640x480",
                      "the description did not match the second screen")

        # The mirror says it back quoted: a dump that writes the name bare would
        # be a rule for a connector called `Headless output 2`
        settings = os.path.join(compositor.runtime, "wet", "settings")
        with open(settings) as file:
            lines = [line.strip() for line in file if line.startswith("monitor")]
        expect("monitor = \"headless output 2\" 640x480" in lines,
               "the mirror does not quote a description: %r" % (lines,))

        # A rule that matches no screen is a rule about nothing: the screens keep
        # what they have, and the file is still taken
        write_config(path, STRANGER)
        compositor.ok("reload")
        compositor.ok("settle")
        after = outputs(compositor)
        expect(after["HEADLESS-1"]["size"] == "320x200"
               and after["HEADLESS-2"]["size"] == "640x480",
               "a line that matches no screen moved one: %s" % (after,))

    print("monitor_description: a line can name what the screen says about "
          "itself, and the connector's line still wins")
    return 0


if __name__ == "__main__":
    sys.exit(main())
