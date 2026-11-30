#!/usr/bin/env python3
"""A window that leaves the screen does not leave the arrangement waiting.

`layout`, `key` and `workspace` answer when `wm->arrange_pending` reaches zero,
which happens when every window the layout configured commits. A window that
goes off the screen gets no frame callback, so a client stops drawing — and one
that has already stopped reading its socket never commits at all: the count stays
above zero and every later command that waits for an arrangement hangs. It is a
channel's bug and not a session's: nothing on screen looks wrong.

The report was exactly this — windows tiled on a workspace, switch away from it,
and the switch back never answered. It needs a configure in flight when the window
leaves, which is a race with the client's commit; this scenario removes the race
by stopping the client (SIGSTOP) before the window that reconfigures it arrives,
so the window is asked for a box and is off the screen before it can say it has
it. That is also the honest shape of the bug: an arrangement nobody can wait for
must not be waited for, whether the window is unresponsive for a moment or gone.

`client_arrange_abandon()` is the fix — the pending ack is dropped wherever a
living window leaves the scene (the workspace it left, the one it was sent to,
the bar's cell, the slide that ends off screen, the card). The mutation is that
function with an empty body: `workspace 2` times out, which is the report.

The round trip also has to give the window its tile: after the client is let go,
its picture covers the box `state` names for it, so the count that was dropped is
a count that was dropped and not an arrangement that was skipped.
"""

import os
import re
import signal
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 200, 150
WORKSPACES = 3

# The client is found by this in its command line: several scenarios run at
# once, and "the only test-toplevel" is not something a test may assume
MARKER = "arrange_reply-marker-%d" % os.getpid()
STOPPED_COLOR = (0xc0, 0, 0)
OTHER_COLOR = (0x40, 0, 0)

CONFIG = """\
layout = tile
animations = 0
workspaces = %d
border = 4
""" % WORKSPACES

GEOM = re.compile(r"^client (\d+) .*geom (-?\d+),(-?\d+) (\d+)x(\d+)")

# Long enough for a configure to be acked and answered, short enough that a
# count that never reaches zero is the failure and not the harness's timeout
ANSWER_WITHIN = 3


def client_command(color, *extra):
    """The test client at a size of its own, in one colour."""
    return " ".join([CLIENT, "--size", "%dx%d" % (WIN_W, WIN_H), "--color",
                     "%02x%02x%02x" % color] + list(extra))


def answer(compositor, line):
    """The command's reply, or a failure naming what it was waiting for."""
    try:
        return compositor.channel.ok(line, timeout=ANSWER_WITHIN)
    except TimeoutError:
        raise fx.ScenarioError(
            "%r never answered: the arrangement it waits for did not settle — "
            "a window left the screen with its configure unacked" % line)


def find_client(marker):
    """The pid of the process whose command line carries the marker."""
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        for entry in os.listdir("/proc"):
            if not entry.isdigit():
                continue
            try:
                with open("/proc/%s/cmdline" % entry, "rb") as file:
                    line = file.read().replace(b"\0", b" ").decode(errors="replace")
            except OSError:
                continue
            if marker in line:
                return int(entry)
        time.sleep(0.02)
    raise fx.ScenarioError("no client process carries %r" % marker)


def boxes(compositor):
    """Every window's box, from the state file the bar reads."""
    path = os.path.join(compositor.runtime, "wet", "state")
    found = {}
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        with open(path) as file:
            for line in file.read().splitlines():
                match = GEOM.match(line)
                if match is not None:
                    found[int(match.group(1))] = (
                        int(match.group(2)), int(match.group(3)),
                        int(match.group(4)), int(match.group(5)))
        if len(found) >= 3:
            return found
        time.sleep(0.05)
    raise fx.ScenarioError("the state file names %d windows, not 3" % len(found))


def picture_area(compositor, color):
    """The pixels of one window's colour in a frame: what it really covers."""
    frame = compositor.dump("-")
    width, height = frame["width"], frame["height"]
    pixels = frame["pixels"]
    area = 0
    # Every other pixel in both directions: the picture is a solid rectangle, so
    # a sample grid of a quarter of the pixels measures it to a pixel's rounding
    for y in range(0, height, 2):
        row = y * width
        for x in range(0, width, 2):
            offset = (row + x) * 3
            if (pixels[offset], pixels[offset + 1], pixels[offset + 2]) == color:
                area += 1
    return area * 4


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    stopped = None
    try:
        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
            # The window that stays on the first workspace
            compositor.spawn_client(client_command(OTHER_COLOR), control=False)
            compositor.ok("wait_mapped 1")
            # The one that will be stopped: it is mapped and drawn once, and
            # from then on it reads nothing
            compositor.spawn_client(client_command(STOPPED_COLOR,
                                                   "--title", MARKER),
                                    control=False)
            compositor.ok("wait_mapped 2")
            stopped = find_client(MARKER)
            os.kill(stopped, signal.SIGSTOP)

            # A third window re-tiles the screen: the stopped one is configured
            # for its new box and will not answer it
            compositor.spawn_client(client_command((0x40, 0xc0, 0)),
                                    control=False)
            compositor.ok("wait_mapped 3")
            time.sleep(0.2)

            before = boxes(compositor)

            # Off the workspace its configure belongs to, and back: this is the
            # report, and neither switch may wait for an ack that is not coming
            answer(compositor, "workspace 2")
            answer(compositor, "workspace 1")

            after = boxes(compositor)
            if after[2] != before[2]:
                raise fx.ScenarioError(
                    "the round trip moved the stopped window: %r before, %r "
                    "after" % (before[2], after[2]))

            # Let go, the window takes the box it was given: the arrangement was
            # dropped with the window and not skipped
            os.kill(stopped, signal.SIGCONT)
            stopped = None
            time.sleep(0.3)
            compositor.ok("settle")
            x, y, width, height = after[2]
            covered = picture_area(compositor, STOPPED_COLOR)
            if abs(covered - width * height) > width * height // 20:
                raise fx.ScenarioError(
                    "the window covers %d pixels, not the %dx%d box the layout "
                    "gave it" % (covered, width, height))
    finally:
        if stopped is not None:
            os.kill(stopped, signal.SIGCONT)

    print("arrange_reply: a window that leaves the screen does not leave the "
          "arrangement it was given waiting")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("arrange_reply", main))
