#!/usr/bin/env python3
"""The session's own clock: `idle` and `idle_dpms` from the config.

`test/idle.py` covers the protocol — a client asks `ext-idle-notify-v1` for a
notification and the compositor feeds it, with `inhibit_idle` keeping it quiet.
This one is the other half: the compositor's own clock, the one that makes
`swayidle` unnecessary. Two keys, and no channel command:

* `idle = <ms> <command>` runs a program once when the session has been quiet
  for that long (`touch` here: the file is the witness);
* `idle_dpms = <ms>` puts the panels out — on the fixture that is the same
  `enabled` commit a DRM panel takes as DPMS off, which `output_dpms` reads;
* any input brings the screens back and starts every timer over, so the command
  runs again only after another whole quiet period and the panels do not stay
  dark under a keystroke;
* a client with an inhibitor holds both of them, and only while it is drawn —
  `zwp_idle_inhibitor_v1` is the video player's answer, and the `inhibit_idle`
  switch is the person's;
* a `rule` that says `inhibit_idle <visible|focus|always>` is the file's answer
  for the client that asks for nothing (mpv under another window, a game):
  `visible` holds while the window is drawn and lets go when it leaves the
  workspace, `always` holds from another workspace, and `focus` only while the
  keys go there. Unlike `float`, this one is asked again on every change — a
  workspace switch or a focus is what makes the same window stop counting.

The cases run in their own compositors, because each one's point is what
happens *after* a timeout and they would otherwise share a clock.

The mutations this is for: `idle_reload()` never called from the config apply
(no timer at all, and the file's clock is a comment), the activity path not
restarting the timers (the command fires on the old period, the panels come back
and go dark again on schedule), and `rule_inhibits()` reading the rule once at
map instead of when the clock asks (`visible` holds a window that left the
workspace, `focus` holds one that lost it).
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

# The infobar's dot, exactly as `test/idle.py` computes it: the plate is
# `icon_size` plus the bar's padding thick, the dots sit in its middle, and the
# idle one is the last
ICON = 24
PADDING = ICON // 8
THICKNESS = ICON + 2 * PADDING
DOT = ICON // 3
DOT_GAP = ICON // 6
DOTS = 9 * DOT + 8 * DOT_GAP
BADGE = ICON // 2 + DOT
IDLE_DOT_X = ((WIDTH - (DOTS + BADGE + BADGE + 2 * PADDING)) // 2 + PADDING
              + DOTS + ICON // 2 + DOT + ICON // 2 + DOT // 2)
IDLE_DOT_Y = HEIGHT - THICKNESS + (THICKNESS - DOT) // 2 + DOT // 2

# The clock, short enough that a scenario does not take a minute. The margin is
# the machine's: a loaded runner sleeps longer than it asked for, never less
COMMAND_MS = 200
DPMS_MS = 300
INHIBIT_MS = 1200


def settings(directory, lines):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("layout = float\nanimations = 0\n"
                   "background = #000000\n" + lines)
    os.environ["WET_CONFIG"] = path


def wait_for(predicate, what, timeout=8):
    """Polls until the predicate holds: a clock is real time, not a frame."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(0.02)
    raise fx.ScenarioError("never saw %s" % what)


def wake(compositor):
    """A press on the empty background: input restarts every idle timer, so a
    case's quiet period starts once its windows and rules are ready, not when
    the compositor started — under load that startup is longer than these
    short timeouts and the screens would already be dark."""
    compositor.ok("pointer_press 400 500 left")
    compositor.ok("pointer_release left")


def dpms(compositor, name):
    for line in compositor.ok("output_dpms %s" % name):
        if line.startswith("output "):
            return line.split()[2]
    raise fx.ScenarioError("no answer for output_dpms %s" % name)


def main():
    directory = tempfile.mkdtemp()
    stamp = os.path.join(directory, "idle-ran")
    settings(directory, "idle = %d touch %s\nidle_dpms = %d\n"
             % (COMMAND_MS, stamp, DPMS_MS))

    # 1. The command, then the panels, then a keystroke that undoes both
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        output = compositor.outputs()[0]
        compositor.ok("spawn_client %s --size 200x150 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 1")

        # The command runs on its own, with nothing touching anything
        wait_for(lambda: os.path.exists(stamp), "the idle command")
        # ...and the panels go dark after their own, longer, timeout
        wait_for(lambda: dpms(compositor, output) == "off",
                 "the screens to go dark")

        # Any input is activity: the panels come back and the clock starts over
        compositor.ok("pointer_press 400 500 left")
        compositor.ok("pointer_release left")
        if dpms(compositor, output) != "on":
            raise fx.ScenarioError("the screens are %s after a press, not on"
                                   % dpms(compositor, output))
        os.unlink(stamp)
        time.sleep(COMMAND_MS / 1000.0 / 2)
        if os.path.exists(stamp):
            raise fx.ScenarioError("the idle command ran again at once: the "
                                   "clock was not started over")
        wait_for(lambda: os.path.exists(stamp), "the command after the press")

    # 2. A client that says it must not go idle holds the panels
    directory = tempfile.mkdtemp()
    settings(directory, "idle_dpms = %d\n" % DPMS_MS)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        output = compositor.outputs()[0]
        compositor.ok("spawn_client %s --size 200x150 --color ff0000"
                      " --idle-inhibit" % CLIENT)
        compositor.ok("wait_mapped 1")
        wake(compositor)
        time.sleep(2 * DPMS_MS / 1000.0)
        if dpms(compositor, output) != "on":
            raise fx.ScenarioError("the screens went dark under an inhibitor")

        # The window goes, the inhibitor with it, and the clock is the only
        # thing left: the panels go dark on the next timeout
        compositor.ok("signal_client 1 TERM")
        wait_for(lambda: dpms(compositor, output) == "off",
                 "the screens to go dark after the inhibitor went")

    # 3. The switch the bar's dot moves holds it too
    directory = tempfile.mkdtemp()
    settings(directory, "infobar = bottom\nidle_dpms = %d\nidle_inhibit = %d\n"
             % (DPMS_MS, INHIBIT_MS))
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        output = compositor.outputs()[0]
        compositor.ok("spawn_client %s --size 200x150 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("pointer_press %d %d left" % (IDLE_DOT_X, IDLE_DOT_Y))
        compositor.ok("pointer_release left")
        time.sleep(2 * DPMS_MS / 1000.0)
        if dpms(compositor, output) != "on":
            raise fx.ScenarioError("the screens went dark with the switch on")
        # ...and it is a switch with an end: the file's `idle_inhibit` puts it
        # out, and the panels go dark after the next quiet period
        wait_for(lambda: dpms(compositor, output) == "off",
                 "the screens to go dark after the switch went out")

    # 4. `rule ... inhibit_idle visible`: the file's answer for a client that
    # asks for nothing. It holds while the window is drawn and lets go when the
    # window leaves the workspace — the window itself never does anything
    directory = tempfile.mkdtemp()
    settings(directory, "idle_dpms = %d\n"
             "rule = umbrella-toplevel \"*\" inhibit_idle visible\n" % DPMS_MS)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        output = compositor.outputs()[0]
        compositor.ok("spawn_client %s --size 200x150 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 1")
        wake(compositor)
        time.sleep(2 * DPMS_MS / 1000.0)
        if dpms(compositor, output) != "on":
            raise fx.ScenarioError("the screens went dark under a `visible`"
                                   " rule")

        # The window is off the screen and the rule is not: the next timeout
        # finds nothing to watch
        compositor.ok("workspace 2")
        wait_for(lambda: dpms(compositor, output) == "off",
                 "the screens to go dark once the window left the workspace")

        # ...and back, with an input to wake the panels: the rule is asked again
        # and holds them for a whole period, which a rule remembered from the
        # map would not
        compositor.ok("workspace 1")
        compositor.ok("pointer_press 400 500 left")
        compositor.ok("pointer_release left")
        time.sleep(2 * DPMS_MS / 1000.0)
        if dpms(compositor, output) != "on":
            raise fx.ScenarioError("the screens went dark with the window back")

    # 5. `always`: the app holds the session awake from anywhere, minimized or
    # on another workspace — the music player and the long build
    directory = tempfile.mkdtemp()
    settings(directory, "idle_dpms = %d\n"
             "rule = umbrella-toplevel \"*\" inhibit_idle always\n" % DPMS_MS)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        output = compositor.outputs()[0]
        compositor.ok("spawn_client %s --size 200x150 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("workspace 2")
        wake(compositor)
        time.sleep(2 * DPMS_MS / 1000.0)
        if dpms(compositor, output) != "on":
            raise fx.ScenarioError("the screens went dark under an `always`"
                                   " rule with the window on another workspace")

    # 6. `focus`: only while the keys go to it, which is the window that lost
    # the focus letting go without moving anywhere
    directory = tempfile.mkdtemp()
    settings(directory, "idle_dpms = %d\n"
             "rule = umbrella-toplevel \"second\" inhibit_idle focus\n"
             % DPMS_MS)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        output = compositor.outputs()[0]
        compositor.ok("spawn_client %s --size 200x150 --color ff0000 "
                      "--title first" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("spawn_client %s --size 200x150 --color 00ff00 "
                      "--title second" % CLIENT)
        compositor.ok("wait_mapped 2")
        # The new window has the focus, so the rule holds; the press on the
        # background wakes the screens if startup already went dark and
        # starts the quiet period over
        wake(compositor)
        time.sleep(2 * DPMS_MS / 1000.0)
        if dpms(compositor, output) != "on":
            raise fx.ScenarioError("the screens went dark under a `focus` rule"
                                   " on the window that has the focus")
        compositor.ok("focus 1")
        wait_for(lambda: dpms(compositor, output) == "off",
                 "the screens to go dark after the focus left the rule's"
                 " window")
        # Back, and an input to wake the panels: the rule holds again
        compositor.ok("focus 2")
        compositor.ok("pointer_press 400 500 left")
        compositor.ok("pointer_release left")
        time.sleep(2 * DPMS_MS / 1000.0)
        if dpms(compositor, output) != "on":
            raise fx.ScenarioError("the screens went dark with the focus back")

    print("idle: the command runs, the panels go dark and come back on input,"
          " a client inhibitor, the switch and a rule hold both")


if __name__ == "__main__":
    main()
