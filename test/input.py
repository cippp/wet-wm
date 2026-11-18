#!/usr/bin/env python3
"""The pointer and the keyboard: the numbers the file decides.

A compositor with no input settings has the wheel at whatever the device reports,
a keyboard repeating at the two numbers that were in its source, and a focus that
only a click or a key moves. Each of those is a decision, and this scenario is
the three of them:

* `scroll_speed` scales what a client is told: one wheel notch — 15px in the
  protocol's unit — arrives as 30 with `scroll_speed = 2`, and the notches a
  client counts are scaled with it, because a client that steps by wheel clicks
  reading a distance that disagrees with the delta is a scroll that moves by two
  different amounts;
* `focus_on_scroll` gives the window under the pointer the keyboard as a scroll
  happens, and at its default of 0 the same scroll leaves the focus where the
  click put it: a wheel turned over a window is not a click on it;
* `repeat_delay` and `repeat_rate` are the keyboard's two numbers, and the
  file's reach the session — they are in the settings mirror, which is the config
  in effect and what the next start reads back. The headless fixture has no
  keyboard to time (that is the `drm` run's job), so what is asserted here is
  where the numbers are visible: the file, the mirror, and one reload later.

The scroll is the channel's `scroll` command, which calls `seat_scroll()` exactly
as a pointer's axis event does — the same function the device path calls, so
what is asserted is the rule and not a test-only way through it.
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

# Two floating windows, far enough apart that the pointer is over exactly one of
# them: (x, y, width, height)
A = (60, 80, 300, 200)
B = (420, 300, 300, 200)

# One wheel notch, in the protocol's unit: a client that steps by clicks expects
# 15 px with it
NOTCH = 15

CONFIG = """\
layout = float
border = 0
background = #00ff00
scroll_speed = 2
focus_on_scroll = 1
repeat_delay = 300
repeat_rate = 40
"""

# The same file with the two pointer lines taken out: the defaults are speed 1 and
# no focus from a scroll
DEFAULTS = CONFIG.replace("scroll_speed = 2\n", "").replace(
    "focus_on_scroll = 1\n", "")


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def write_config(path, text=CONFIG):
    with open(path, "w") as file:
        file.write(text)


def focused(compositor):
    """The window the keyboard is on, as the compositor says."""
    for line in compositor.ok("focused"):
        if line.startswith("focused "):
            return int(line.split()[1])
    raise fx.ScenarioError("the compositor did not say what has the focus: %s"
                           % compositor.log_tail())


def log_mark(compositor):
    """How much of the log the client has written so far: a scroll is read from
    what arrives after this point, and an earlier one cannot pass for it."""
    with open(compositor.log_path, "rb") as log:
        return log.seek(0, os.SEEK_END)


def scrolls_since(compositor, mark):
    with open(compositor.log_path, "rb") as log:
        log.seek(mark)
        text = log.read().decode(errors="replace")
    return [line for line in text.splitlines() if line.startswith("pointer axis")]


def wait_for_scroll(compositor, mark, want, what, timeout=10):
    """The client reads its socket on its own time, so the scroll arrives a frame
    or two after the command that caused it."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        seen = scrolls_since(compositor, mark)
        if want in seen:
            return seen
        compositor.ok("settle")
        time.sleep(0.02)
    raise fx.ScenarioError("%s: the client was told %r, not %r"
                           % (what, scrolls_since(compositor, mark), want))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    write_config(path)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff0000 --log-axis"
                                % (CLIENT, A[2], A[3]))
        compositor.ok("wait_mapped 1")
        compositor.spawn_client("%s --size %dx%d --color 0000ff --log-axis"
                                % (CLIENT, B[2], B[3]))
        compositor.ok("wait_mapped 2")
        compositor.ok("move 1 %d %d" % A[:2])
        compositor.ok("move 2 %d %d" % B[:2])
        compositor.ok("settle")

        # The first window has the focus, and the pointer is put over the second
        # without a click: the focus is where the click left it
        compositor.ok("focus 1")
        expect(focused(compositor) == 1,
               "the channel's focus went to %d" % focused(compositor))
        compositor.ok("pointer %d %d" % (B[0] + 100, B[1] + 60))
        expect(focused(compositor) == 1,
               "the pointer alone moved the focus to %d" % focused(compositor))

        # One notch, scaled: 15 px arrive as 30 and the notches arrive as 2
        mark = log_mark(compositor)
        compositor.ok("scroll vertical %d" % NOTCH)
        seen = wait_for_scroll(compositor, mark, "pointer axis vertical 30.000",
                              "the scroll did not arrive scaled")
        expect("pointer axis-discrete vertical 2" in seen,
               "the notches are not scaled with the distance: %r" % (seen,))
        # ...and the scroll took the window under the pointer, which is what
        # `focus_on_scroll = 1` says a scroll does
        expect(focused(compositor) == 2,
               "the scroll left the focus on %d" % focused(compositor))

        # The same scroll with the file's two lines taken out: the default speed
        # is the device's, and the wheel does not move the keyboard
        write_config(path, DEFAULTS)
        compositor.ok("reload")
        compositor.ok("focus 1")
        compositor.ok("pointer %d %d" % (B[0] + 100, B[1] + 60))
        mark = log_mark(compositor)
        compositor.ok("scroll vertical %d" % NOTCH)
        seen = wait_for_scroll(compositor, mark, "pointer axis vertical 15.000",
                              "a reload did not put the scroll speed back to 1")
        expect("pointer axis-discrete vertical 1" in seen,
               "the notches are not the device's any more: %r" % (seen,))
        expect(focused(compositor) == 1,
               "a scroll moved the focus with focus_on_scroll at its default 0")

        # The keyboard's two numbers are in the mirror, which is the config in
        # effect: a restart reads them back
        write_config(path)
        compositor.ok("reload")
        settings = os.path.join(compositor.runtime, "wet", "settings")
        with open(settings) as file:
            lines = [line.strip() for line in file]
        expect("repeat_delay = 300" in lines,
               "the settings mirror does not carry the repeat delay: %r"
               % (lines,))
        expect("repeat_rate = 40" in lines,
               "the settings mirror does not carry the repeat rate: %r"
               % (lines,))
        expect("scroll_speed = 2" in lines and "focus_on_scroll = 1" in lines,
               "the settings mirror does not carry the scroll's settings: %r"
               % (lines,))

    print("input: the scroll is scaled and can take the focus, and the "
          "keyboard's numbers are the file's")
    return 0


if __name__ == "__main__":
    sys.exit(main())
