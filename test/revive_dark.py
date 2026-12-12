#!/usr/bin/env python3
"""A dark session stays dark when a screen goes away.

`outputs_revive()` is the rule that keeps a session usable: nothing is drawing
and a panel was switched off by name, so the panel comes back. That is right in
the day and wrong in the dark. `idle_dpms` puts the screens out because nobody
is there; a cable that blips — the dock's does it, in the log this was found in,
twelve seconds into the dark — takes the output off the list, nothing is drawing,
and the laptop panel is brought back lit. In that session `eDP-1` stayed on for
a second and a half before its own `monitor ... off` line put it out again.

So the revive is refused while `idle_dark`, and the wake asks again: the screens
come back, and one that went away in the meantime comes with them.

What it catches: the revive that ignores the dark (the panel is `enabled` right
after the cable goes, and the log has the "comes back" line while the screens are
dark), and the wake that brings the dark screens back without the screen the
session lost (the panel stays `disabled` after a press).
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
SECOND = (640, 480)
DPMS = 500

GREEN = (0, 255, 0)

CONFIG = """\
layout = float
idle_dpms = %d
background = #00ff00
animations = 0
gaps = 0
border = 0
titlebar = none
""" % DPMS

DARK = "wet: idle: the screens are dark"
BACK = "wet: idle: the screens are back"
REVIVED = "comes back: nothing else is drawing"


def log_text(compositor):
    with open(compositor.log_path, "r", errors="replace") as file:
        return file.read()


def wait_for_log(compositor, needle, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if needle in log_text(compositor):
            return
        time.sleep(0.02)
    raise fx.ScenarioError("never saw %r: %s"
                           % (needle, compositor.log_tail()))


def states(compositor):
    answers = {}
    for line in compositor.ok("outputs"):
        if line.startswith("output "):
            words = line.split()
            answers[words[1]] = words[-1]
    return answers


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    first = "HEADLESS-1"

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("add_output %d %d" % SECOND)
        compositor.ok("spawn_client %s --size 200x150 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 1")

        # The panel the person keeps off, while the other one draws
        compositor.ok("monitor %s off" % first)
        if states(compositor)[first] != "disabled":
            raise fx.ScenarioError("the panel is %r after `monitor off`, not "
                                   "disabled: %r"
                                   % (states(compositor)[first],
                                      states(compositor)))

        # Nobody touches anything: the one screen that draws goes out
        wait_for_log(compositor, DARK, timeout=DPMS / 1000.0 * 8)
        second = [name for name in states(compositor) if name != first][0]

        # The cable out, in the dark: the session has no screen at all, and the
        # one it could bring back stays out — nobody asked for light
        compositor.ok("remove_output %s" % second)
        time.sleep(DPMS / 1000.0 * 2)
        if REVIVED in log_text(compositor):
            raise fx.ScenarioError("a panel came back in the dark: %s"
                                   % compositor.log_tail())
        left = states(compositor)
        if list(left) != [first] or left[first] != "disabled":
            raise fx.ScenarioError("the panel is not kept out in the dark: %r"
                                   % (left,))

        # The person comes back: the press wakes the session, and the screen the
        # dark was left without is the one that has to draw
        compositor.ok("pointer_press 100 100 left")
        compositor.ok("pointer_release left")
        wait_for_log(compositor, BACK, timeout=5)
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline and states(compositor)[first] != "enabled":
            time.sleep(0.05)
        if states(compositor)[first] != "enabled":
            raise fx.ScenarioError("the wake did not bring the screen back: %r"
                                   % (states(compositor),))

        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            if pixel(compositor.dump(first), WIDTH - 4, HEIGHT - 4) == GREEN:
                break
            time.sleep(0.05)
        else:
            raise fx.ScenarioError("the screen is back and draws nothing: %r"
                                   % (pixel(compositor.dump(first),
                                            WIDTH - 4, HEIGHT - 4),))

    print("revive_dark: a panel is not brought back while the session is dark, "
          "and the wake brings it back with the rest")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("revive_dark", main))
