#!/usr/bin/env python3
"""An output that cannot commit is asked for a frame less and less often.

A commit that fails leaves the output with no page flip armed, so the frame
event that brings the next frame never comes: something has to ask again. One
missed flip is one frame, and 16 ms is the right wait for it. A streak is not:
the failed resume in `log-2-1` (TODO.md, section 7) asked fifty times a second —
3954 lines of the backend's own errors, and a render pass each time — for output
that the kernel would not take until the output was started again.

The wait doubles with the streak, up to a second, and is back to nothing on the
frame that commits. The streak itself is still recovered by the restart at three
seconds (`test/commit_restart.py`), which the capped ticks still reach.

The commit cannot be made to fail on the headless backend, so the failure is
asked for: `WET_TEST_COMMIT_FAIL=<ms>` makes the compositor's own commits fail
for that long. The waits are read from the log, which needs `-d`.

What it catches: the delay that does not grow (the same 16 ms every time, which
is the loop this replaces), a delay that grows past the cap (a screen that would
be asked once a minute), and a streak that never gets its restart because the
asks came too rarely to reach it.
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

# Long enough for the three-second restart and for a few seconds of asks after
# it: the streak begins again on the frames that follow
FAIL_MS = 6000

RETRY = re.compile(r"wet: \S+: the next frame is asked for in (\d+) ms")
RESTARTED = re.compile(r"wet: \S+: no frame has committed for a few seconds, "
                       r"starting the output again")

# What the same stretch of time holds without a growing delay: 3 s of asks every
# 16 ms. Anything near that is the loop this test is about
FAST_TICKS = 3000 // 16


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
            return found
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
        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test", "-d"]) as compositor:
            compositor.spawn_client("%s --size 300x200 --color ff0000" % CLIENT)
            compositor.ok("wait_mapped 1")
            wait_for_line(compositor, RESTARTED)

            with open(compositor.log_path, errors="replace") as file:
                text = file.read()
            delays = [int(value) for value in RETRY.findall(text)]
            print("commit backoff: %d asks before the restart, delays %r"
                  % (len(delays), delays[:10]))
            if len(delays) < 3:
                raise fx.ScenarioError(
                    "the output was not asked for frames: %d asks" % len(delays))
            if not len(delays) < FAST_TICKS // 4:
                raise fx.ScenarioError(
                    "the asks did not slow down: %d of them before the restart, "
                    "the loop this replaces makes about %d"
                    % (len(delays), FAST_TICKS))
            for before, after in zip(delays, delays[1:]):
                if after < before:
                    raise fx.ScenarioError(
                        "the delay went down inside one streak: %d then %d"
                        % (before, after))
            if max(delays) > 1000:
                raise fx.ScenarioError(
                    "the delay grew past a second: %d ms" % max(delays))

            # ...and the screen comes back when the commits do, from the same
            # path the restart test reads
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
            target = os.path.join(directory, "peek.ppm")
            compositor.ok("peek - %s" % target)
            if pixel(read_ppm(target), 400, 300) != RED:
                raise fx.ScenarioError(
                    "the output committed nothing after the restart: %r"
                    % (pixel(read_ppm(target), 400, 300),))
    finally:
        del os.environ["WET_TEST_COMMIT_FAIL"]
    print("commit backoff: the asks slow down to a second, the restart still "
          "comes, and the screen is drawn again")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("commit backoff", main))
