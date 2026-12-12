#!/usr/bin/env python3
"""A cable that blips does not wake the panel that was switched off.

`outputs_revive()` keeps a session usable: the last screen that draws is gone
and a panel was switched off by name, so the panel comes back. A cable is not a
screen that is gone — in the owner's log the dock's loses contact for 0.4-2 s,
and the panel that the file keeps off was woken with a whole modeset for the
length of the blip, which is a flash in the room. So the panel is asked for
after a second (`OUTPUT_REVIVE_GRACE_MS`), and a screen that starts drawing in
the meantime ends the wait.

The channel's `remove_output` is the same thing as the cable here, so the two
cases are 300 ms apart and a second or more:

* the screen goes and comes back inside the grace: no `comes back` line, and the
  panel is `disabled` after the new screen is drawing;
* the screen goes and stays gone: after the grace the panel comes back, is
  `enabled`, and draws (the backdrop is read off it).

What it catches: the revive on the frame the output leaves (the log line is
there in the first case), a grace that is not ended by the screen that came back
(the panel is lit with a screen next to it), and a grace that never ends (the
panel stays out with nothing drawing).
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

GREEN = (0, 255, 0)
REVIVED = "comes back: nothing else is drawing"

CONFIG = """\
layout = float
background = #00ff00
animations = 0
gaps = 0
border = 0
titlebar = none
"""


def log_text(compositor):
    with open(compositor.log_path, "r", errors="replace") as file:
        return file.read()


def states(compositor):
    answers = {}
    for line in compositor.ok("outputs"):
        if line.startswith("output "):
            words = line.split()
            answers[words[1]] = words[-1]
    return answers


def wait_state(compositor, name, want, timeout=5):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if states(compositor).get(name) == want:
            return
        time.sleep(0.02)
    raise fx.ScenarioError("%s is %r, not %r: %r"
                           % (name, states(compositor).get(name), want,
                              states(compositor)))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    first = "HEADLESS-1"

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("spawn_client %s --size 200x150 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 1")

        # The screen that draws, and the panel the person keeps off
        compositor.ok("add_output %d %d" % SECOND)
        second = [name for name in states(compositor) if name != first]
        if len(second) != 1:
            raise fx.ScenarioError("the second screen did not arrive: %r"
                                   % (states(compositor),))
        second = second[0]
        wait_state(compositor, second, "enabled")
        compositor.ok("monitor %s off" % first)
        wait_state(compositor, first, "disabled")

        # The cable blips: gone, back 300 ms later. Nothing has to be lit for
        # it, and the grace the missing screen started is over
        compositor.ok("remove_output %s" % second)
        time.sleep(0.3)
        compositor.ok("add_output %d %d" % SECOND)
        third = [name for name in states(compositor) if name != first]
        if len(third) != 1:
            raise fx.ScenarioError("the screen did not come back: %r"
                                   % (states(compositor),))
        third = third[0]
        wait_state(compositor, third, "enabled")
        # The grace is a second: a blip shorter than it draws nothing, and a
        # revive that came on the frame the output left has already said so
        time.sleep(1.5)
        if REVIVED in log_text(compositor):
            raise fx.ScenarioError("a blip woke the panel that was switched "
                                   "off: %s" % compositor.log_tail())
        if states(compositor).get(first) != "disabled":
            raise fx.ScenarioError("the panel was lit next to a screen that "
                                   "draws: %r" % (states(compositor),))

        # The cable stays out: nothing draws, and the grace is what brings the
        # panel back
        compositor.ok("remove_output %s" % third)
        wait_state(compositor, first, "enabled", timeout=5)
        if REVIVED not in log_text(compositor):
            raise fx.ScenarioError("the panel came back without the grace: %s"
                                   % compositor.log_tail())

        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            if pixel(compositor.dump(first), WIDTH - 4, HEIGHT - 4) == GREEN:
                break
            time.sleep(0.05)
        else:
            raise fx.ScenarioError("the panel is back and draws nothing: %r"
                                   % (pixel(compositor.dump(first),
                                            WIDTH - 4, HEIGHT - 4),))

    print("revive_grace: a cable that blips draws nothing, and a screen that "
          "stays gone brings the panel back after the grace")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("revive_grace", main))
