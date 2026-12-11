#!/usr/bin/env python3
"""An output whose commits keep failing is started again.

The kernel answers a commit with EBUSY when the page flip armed on that CRTC
never completed — the flip that was in flight when the machine suspended, or
when the panel was put out by `idle_dpms`. From then on every frame fails, the
screen keeps the last (or no) picture, and the compositor looks alive: input
works, windows move, nothing is drawn. In the session this was found in the
screens stayed black from the resume until the next DPMS pass, minutes later.

`output_commit_failed()` asked for the next frame, which is the right answer to
one failed commit and the wrong answer to a streak. After three seconds the
output is taken down and brought back — the same disable and enable a DPMS pass
makes — and the screen is drawn again from scratch.

The commit itself cannot be made to fail on the headless backend, so the failure
is asked for: `WET_TEST_COMMIT_FAIL=<ms>` makes the compositor's own commits
fail for that long, which is the only way this path is reachable in a scenario.

What it catches: the restart dropped (no line in the log, and the output stays
without a committed frame), and the restart that does not damage the screen (the
log line is there and `peek` still holds nothing).
"""

import os
import re
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel, read_ppm

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

RED = (255, 0, 0)

CONFIG = """\
layout = tile
gaps = 0
border = 0
titlebar = none
smart_border = 0
background = #00ff00
"""

# The commits fail for four seconds: long enough for a restart at three
# seconds and for the streak to be reset by it
FAIL_MS = 4000

RESTARTED = re.compile(r"wet: \S+: no frame has committed for a few seconds, "
                       r"starting the output again")


def wait_for_line(compositor, pattern, timeout=20):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            with open(compositor.log_path, errors="replace") as file:
                text = file.read()
        except FileNotFoundError:
            text = ""
        found = pattern.search(text)
        if found is not None:
            return found.group(0)
        time.sleep(0.05)
    raise fx.ScenarioError("the log never said the output was started again; "
                           "it holds:\n%s" % compositor.log_tail())


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path
    os.environ["WET_TEST_COMMIT_FAIL"] = str(FAIL_MS)

    try:
        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
            compositor.spawn_client("%s --size 300x200 --color ff0000" % CLIENT)
            compositor.ok("wait_mapped 1")
            wait_for_line(compositor, RESTARTED)

            # The failures last a moment longer than the restart; the frame
            # after them is the one that must reach the panel
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                compositor.ok("settle")
                frame = compositor.dump("-")
                if pixel(frame, 400, 300) == RED:
                    break
            else:
                raise fx.ScenarioError(
                    "the window is not drawn after the restart: %r"
                    % (pixel(frame, 400, 300),))

            # And it is the output's own committed frame, not just a render the
            # capture made: the screen was taken down and drawn again
            target = os.path.join(directory, "peek.ppm")
            compositor.ok("peek - %s" % target)
            if pixel(read_ppm(target), 400, 300) != RED:
                raise fx.ScenarioError(
                    "the output committed nothing after the restart: %r"
                    % (pixel(read_ppm(target), 400, 300),))

            if compositor.process.poll() is not None:
                raise fx.ScenarioError("the compositor exited: %s"
                                       % compositor.log_tail())
    finally:
        del os.environ["WET_TEST_COMMIT_FAIL"]

    print("commit_restart: an output whose commits keep failing is started "
          "again and drawn")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("commit_restart", main))
