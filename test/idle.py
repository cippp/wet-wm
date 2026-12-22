#!/usr/bin/env python3
"""`ext-idle-notify-v1`, and the switch that keeps it quiet.

A session's clock is the compositor's to feed: the client asks for a
notification after N ms, the compositor calls
`wlr_idle_notifier_v1_notify_activity()` on every bit of input, and a daemon
(`swayidle`) is what does something when the notification arrives. This scenario
mostly runs that loop by hand, with the test client as the daemon:

* a client that asked for 300 ms hears `idled` with nobody touching anything —
  the global exists and the clock runs;
* a press and its release put the clock back — `resumed` arrives;
* the infobar's second dot from the right (after the notification badge) is the
  idle inhibitor: a press on it lights the dot, logs the timeout it was given,
  and no `idled` arrives while it is on;
* `idle_inhibit = 1500` is what puts it out again: the log says so, the dot goes
  dim, and the client hears `idled` 300 ms later because the clock started over;
* and the dot's colour is the switch's state and nothing else, so the two reads
  (lit while on, dim after) are what a person sees.

The second half is the log, which is the only thing that answers "why did my
screen not go out": a client that inhibits (a player, a browser tab) is *quiet by
design*, so a session that stays awake over a film is the code working; what a
person needs is the name of the window that did it. `idle_dpms` is short here and
the client is named `film`: the line must name it, the screens must stay on while
it is drawn, and they must go out once it is on another workspace, where an
inhibitor counts for nothing.

Mutations that caught bugs while this was written: `notify_activity()` missing
from the input paths (the clock never restarts, and `resumed` never arrives), and
`set_inhibited()` never called (the switch moves and the client still hears
`idled`).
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

ICON = 24
PADDING = ICON // 8
THICKNESS = ICON + 2 * PADDING
DOT = ICON // 3
DOT_GAP = ICON // 6
DOTS = 9 * DOT + 8 * DOT_GAP
# The badge and the idle dot are the same size, and the idle one comes after the
# badge with the same gap the badge has from the modules
BADGE = ICON // 2 + DOT
PLATE = (29, 32, 33)

TIMEOUT = 300
INHIBIT = 1500
DPMS = 500

CONFIG = """\
layout = float
infobar = bottom
idle_inhibit = %d
background = #000000
animations = 0
""" % INHIBIT

# The panels, and nothing else: no switch, no notification, so the only thing
# that can keep this session awake is the client
DPMS_CONFIG = """\
layout = float
infobar = bottom
idle_dpms = %d
background = #000000
animations = 0
""" % DPMS

DARK = "wet: idle: the screens are dark"

IDLE_DOT_X = ((WIDTH - (DOTS + BADGE + BADGE + 2 * PADDING)) // 2 + PADDING
              + DOTS + ICON // 2 + DOT + ICON // 2 + DOT // 2)
IDLE_DOT_Y = HEIGHT - THICKNESS + (THICKNESS - DOT) // 2 + DOT // 2


def log_text(compositor):
    with open(compositor.log_path, "r", errors="replace") as file:
        return file.read()


def wait_for_log(compositor, needle, timeout=10):
    """Waits for a line in the compositor's log — a client's stdout lands there,
    and so do the WM's own lines."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if needle in log_text(compositor):
            return
        time.sleep(0.02)
    raise fx.ScenarioError("never saw %r: %s"
                           % (needle, compositor.log_tail()))


def count_log(compositor, needle):
    return log_text(compositor).count(needle)


def wait_for_count(compositor, needle, count, timeout=10):
    """Waits for the `count`-th line: the first one is already there, so a plain
    `wait_for_log()` would answer at once and read the same event twice."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if count_log(compositor, needle) >= count:
            return
        time.sleep(0.02)
    raise fx.ScenarioError("never saw %d %r: %s"
                           % (count, needle, compositor.log_tail()))


def is_lit(colour):
    return colour[0] > 200 and colour[1] > 200 and colour[2] > 200


def is_dim(colour):
    return colour[0] < 150 and colour[1] < 150 and colour[2] < 150


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    idled = "umbrella: idle %d" % TIMEOUT

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 200x150 --color ff0000 "
                                "--idle-notify %d" % (CLIENT, TIMEOUT),
                                control=True)
        compositor.ok("wait_mapped 1")

        # The clock runs with nobody touching anything
        wait_for_log(compositor, idled)

        # And input puts it back: the channel's press goes through the same
        # pointer_button() the seat's does, which is where the activity is
        compositor.ok("pointer_press 400 500 left")
        compositor.ok("pointer_release left")
        wait_for_log(compositor, "umbrella: idle-resumed %d" % TIMEOUT)

        frame = compositor.dump("-")
        colour = pixel(frame, IDLE_DOT_X, IDLE_DOT_Y)
        if not is_dim(colour):
            raise fx.ScenarioError("the idle dot is %s before the press, "
                                   "not dim" % (colour,))

        # The switch: the dot after the notification badge
        compositor.ok("pointer_press %d %d left" % (IDLE_DOT_X, IDLE_DOT_Y))
        compositor.ok("pointer_release left")
        wait_for_log(compositor, "wet: the idle inhibitor is on for %d ms"
                     % INHIBIT)

        frame = compositor.dump("-")
        colour = pixel(frame, IDLE_DOT_X, IDLE_DOT_Y)
        if not is_lit(colour):
            raise fx.ScenarioError("the idle dot is %s after the press, "
                                   "not lit" % (colour,))

        # A notification's worth of time with the switch on: nothing may arrive
        time.sleep((TIMEOUT / 1000.0) * 2)
        if count_log(compositor, idled) != 1:
            raise fx.ScenarioError("the clock ran while the inhibitor was on: "
                                   "%d idles, not 1"
                                   % count_log(compositor, idled))

        # The timeout puts the switch out, and the clock starts over
        wait_for_log(compositor, "wet: the idle inhibitor went out after %d ms"
                     % INHIBIT)
        wait_for_count(compositor, idled, 2)
        if count_log(compositor, idled) != 2:
            raise fx.ScenarioError("the clock did not start over: %d idles, "
                                   "not 2" % count_log(compositor, idled))

        frame = compositor.dump("-")
        colour = pixel(frame, IDLE_DOT_X, IDLE_DOT_Y)
        if not is_dim(colour):
            raise fx.ScenarioError("the idle dot is %s after the timeout, "
                                   "not dim" % (colour,))

    # The other half: a client's inhibitor, named in the log, and the panels that
    # come back on their own once it is nobody's on screen
    path = os.path.join(directory, "dpms")
    with open(path, "w") as file:
        file.write(DPMS_CONFIG)
    os.environ["WET_CONFIG"] = path

    # The inhibitor is named when it is taken — before the window is drawn, so
    # the first line says it does not count yet — and the answer the clock gets
    # is logged when it changes: once the window is drawn, the session stays
    # awake
    taken = "wet: idle: film takes an idle inhibitor"
    named = "wet: idle: the idle inhibitor of film keeps the session awake"

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 200x150 --color ff0000 --app-id film "
                                "--idle-inhibit" % CLIENT, control=True)
        compositor.ok("wait_mapped 1")
        # Input starts the quiet period over: the timer was armed when the
        # compositor started, which under load outlasts this short timeout
        compositor.ok("pointer_press 400 500 left")
        compositor.ok("pointer_release left")

        # The line names the window: "somebody asked for quiet" is not an answer
        wait_for_log(compositor, taken)
        wait_for_log(compositor, named)

        # ...and the screens stay on over it, per the timeout and one more
        mark = len(log_text(compositor))
        time.sleep((DPMS / 1000.0) * 2.5)
        if DARK in log_text(compositor)[mark:]:
            raise fx.ScenarioError("the screens went dark while a client held an "
                                   "idle inhibitor: %s"
                                   % compositor.log_tail())

        # A window on another workspace is not on screen, and an inhibitor on a
        # surface nobody is looking at is nobody's: the panels go out on their
        # own, without anybody touching anything
        compositor.ok("workspace 2")
        wait_for_log(compositor,
                     "wet: idle: nothing holds the session awake any more")
        wait_for_log(compositor, DARK, timeout=10)

    # And the panels are every output there is: a second screen that stays lit
    # over a session the first one put out is the one an owner notices
    def states(compositor):
        answers = {}
        for line in compositor.ok("outputs"):
            if line.startswith("output "):
                words = line.split()
                answers[words[1]] = words[-1]
        return answers

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("add_output 640 480")
        compositor.ok("spawn_client %s --size 200x150 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 1")
        # Input brings the screens back and restarts the clock: both are on
        # before the timeout whatever the load made of the startup
        compositor.ok("pointer_press 400 500 left")
        compositor.ok("pointer_release left")

        before = states(compositor)
        if len(before) != 2 or set(before.values()) != {"enabled"}:
            raise fx.ScenarioError("the two outputs are not both on: %r"
                                   % (before,))

        deadline = time.monotonic() + 10
        dark = states(compositor)
        while time.monotonic() < deadline and set(dark.values()) != {"disabled"}:
            time.sleep(0.05)
            dark = states(compositor)
        if set(dark.values()) != {"disabled"}:
            raise fx.ScenarioError("one of the screens stayed on over the "
                                   "timeout: %r" % (dark,))

        compositor.ok("pointer_press 100 100 left")
        compositor.ok("pointer_release left")
        deadline = time.monotonic() + 5
        back = states(compositor)
        while time.monotonic() < deadline and set(back.values()) != {"enabled"}:
            time.sleep(0.05)
            back = states(compositor)
        if set(back.values()) != {"enabled"}:
            raise fx.ScenarioError("a press did not bring both screens back: "
                                   "%r" % (back,))

    print("idle: the session's clock runs, input resets it, and the bar's dot "
          "keeps it quiet until the timeout; a client's inhibitor is named in "
          "the log and stops counting when its window leaves the screen; and "
          "two outputs go out and come back together")


main()
