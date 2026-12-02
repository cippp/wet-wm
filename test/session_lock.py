#!/usr/bin/env python3
"""`ext-session-lock-v1`: the lock is the screen and the input stops at it.

A lock is a client's object with one surface per output. What a scenario can see
is the three promises the protocol makes, one per part:

1. **It covers.** A window is on screen, the locker paints red, and the frame is
   red — the lock surface is above the window, and it stays there while the
   session underneath does nothing.
2. **Nothing underneath hears anything.** A key the file binds (`alt+return`, a
   spawn) is refused with `the session is locked` and nothing starts; a press on
   the window does not take its focus back; the pointer is over the lock's
   surface and not over the window. The whole session state — the windows, the
   focus, the workspace — is what it was when the lock went up.
3. **It ends where the locker says.** `--unlock-after` sends
   `unlock_and_destroy`; the frame is the window again, and the window it was on
   has the keyboard, because the lock put it back rather than leaving the session
   with no focus.

The fourth is the one that is not a nicety: a locker that **dies** does not
unlock. The surfaces go with the process, the compositor has nothing left to draw
but black, and the session stays locked — the screen is black, the key is still
refused, and the window is still where it was. That is what the protocol asks for,
and it is the difference between a lock and a window that can be killed away.

Mutations caught: the global not created (nothing ever locks and the first part
is the window), the channel's key guard dropped (`key alt+return` runs its
binding), the focus guard dropped (the channel's `focus 1` gives the window the
keyboard back), the motion not pointing the pointer at the lock's surface (no
`pointer in` and no `pointer button` in the locker's log), the crash path not
keeping the black (the green window instead), and the lock's tree not raised
back over a window that maps while it is up (the blue window). The button gate
is not what these read: the scene's hit test already answers with the lock's
surface, and what the gate is for is the WM's own plates — the bar, the
calendar, the notification — which are hit by position and not by the scene, and
none of them is on screen in this config.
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
LOCK = os.path.abspath(sys.argv[3])

WIDTH, HEIGHT = 800, 600

GREEN = (0, 255, 0)
RED = (255, 0, 0)
BLACK = (0, 0, 0)

CONFIG = """\
bind alt+return = spawn true
drag_float_mod = super
layout = tile
gaps = 0
out_gaps = 0
border = 0
titlebar = none
shadow = 0
radius = 0
animations = 0
background = #000000
"""

PROBE = (400, 300)


def write_config(lines):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(lines)
    os.environ["WET_CONFIG"] = path
    return path


def state_lines(compositor):
    with open(os.path.join(compositor.runtime, "wet", "state")) as file:
        return file.read().splitlines()


def windows(compositor):
    """The windows as `state` says them, with the focus word taken out: a lock
    moves the keyboard and not a window."""
    return sorted(line.strip().replace(" focused ", " ").replace(
        " unfocused ", " ")
        for line in state_lines(compositor) if line.startswith("client "))


def focused(compositor):
    """The windows that say they have the keyboard."""
    return [line for line in state_lines(compositor)
            if line.startswith("client ") and " focused " in line]


def color(compositor, probe=PROBE):
    return pixel(compositor.dump("-"), *probe)


def wait_color(compositor, want, what):
    """The frame as the colour, polled: a lock surface is drawn a frame or two
    after the client commits it, and the dump is a frame of its own."""
    deadline = time.monotonic() + 10
    got = color(compositor)
    while time.monotonic() < deadline and got != want:
        time.sleep(0.02)
        got = color(compositor)
    if got != want:
        raise fx.ScenarioError("%s: %r, not %r" % (what, got, want))
    return got


def wait_not_color(compositor, unwanted, what):
    """The frame as anything but that colour: after an unlock the session comes
    back, and which window is where is the layout's business and not this
    scenario's."""
    deadline = time.monotonic() + 10
    got = color(compositor)
    while time.monotonic() < deadline and got == unwanted:
        time.sleep(0.02)
        got = color(compositor)
    if got == unwanted:
        raise fx.ScenarioError("%s: still %r" % (what, got))
    return got


def logged(compositor, line, what):
    """A line the lock client printed, in the compositor's log: a child started by
    `spawn_client` writes where the compositor writes."""
    deadline = time.monotonic() + 10
    with open(compositor.log_path, errors="replace") as file:
        text = file.read()
    while time.monotonic() < deadline and line not in text:
        time.sleep(0.02)
        with open(compositor.log_path, errors="replace") as file:
            text = file.read()
    if line not in text:
        raise fx.ScenarioError("%s: no %r in the log" % (what, line))


def refused(compositor, command):
    """A command the locked session refuses: the reply is an error, and the
    error names the lock."""
    try:
        compositor.ok(command)
    except fx.ScenarioError as error:
        if "locked" not in str(error):
            raise
        return
    raise fx.ScenarioError("%s was not refused while locked" % command)


def start(compositor, colour="00ff00"):
    compositor.spawn_client("%s --size 400x300 --color %s" % (CLIENT, colour))
    compositor.ok("wait_mapped 1")
    compositor.ok("settle")


def main():
    # 1. The lock is the screen, and the session under it does not move
    write_config(CONFIG)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        start(compositor)
        before_color = wait_color(compositor, GREEN, "the window")
        before_state = windows(compositor)
        if not focused(compositor):
            raise fx.ScenarioError("no window has the keyboard before the lock")

        compositor.spawn_client("%s --color ff0000 --unlock-after 1500" % LOCK)
        wait_color(compositor, RED, "the lock surface")

        # The window is still there, and it is still the same window: the lock
        # took the keyboard and nothing else, and it gives it back
        if windows(compositor) != before_state:
            raise fx.ScenarioError("the lock changed the session: %r, not %r"
                                   % (windows(compositor), before_state))
        if focused(compositor):
            raise fx.ScenarioError("a window still has the keyboard under the "
                                   "lock: %r" % (focused(compositor),))

        # 2. Nothing underneath hears a key, a click or the wheel — and the
        # locker's own surface hears all of it, which is the other half: a lock
        # the pointer cannot reach is a screen with no field to type in
        refused(compositor, "key alt+return")
        compositor.ok("pointer_press 400 300 left")
        logged(compositor, "test-lock: pointer in", "the pointer at the lock")
        logged(compositor, "test-lock: pointer button", "the press at the lock")
        compositor.ok("pointer_motion 500 400")
        compositor.ok("pointer_release left")
        compositor.ok("settle")
        # ...and the gestures of the session are not for the lock either: `super`
        # is this file's float drag, and a window taken out of the layout by
        # somebody who cannot see it is a window moved behind the lock
        compositor.ok("pointer_press 400 300 left super")
        compositor.ok("pointer_motion 500 400")
        compositor.ok("pointer_release left")
        compositor.ok("settle")
        if windows(compositor) != before_state or focused(compositor):
            raise fx.ScenarioError("the press at the lock changed the session: "
                                   "%r / %r" % (windows(compositor),
                                                 focused(compositor)))
        after = wait_color(compositor, RED, "the lock after the press")
        if after != RED:
            raise fx.ScenarioError("the press went past the lock: %r" % (after,))

        # The channel can ask for a window directly, and that is the other way
        # into the focus: the lock keeps the keyboard anyway
        compositor.ok("focus 1")
        if focused(compositor):
            raise fx.ScenarioError("a window took the keyboard back under the "
                                   "lock: %r" % (focused(compositor),))

        # A window that maps while the lock is up is under it: the session goes
        # on arranging, and the lock's tree is raised back above whatever the
        # arrange and the stack raised — a screen that shows a window the lock
        # did not draw is the lock being lost one window at a time
        compositor.spawn_client("%s --size 200x150 --color 0000ff" % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        for _ in range(6):
            if color(compositor) != RED:
                raise fx.ScenarioError("a window mapped over the lock: %r"
                                       % (color(compositor),))
            time.sleep(0.05)

        # 3. The locker asked to end it: the session comes back, and it comes back
        # with the focus it had
        wait_not_color(compositor, RED, "the session after the unlock")
        if len(windows(compositor)) != 2:
            raise fx.ScenarioError("the session after the unlock: %r"
                                   % (windows(compositor),))
        if not focused(compositor):
            raise fx.ScenarioError("the unlock left no window with the keyboard")
        if before_color != GREEN:
            raise fx.ScenarioError("the window was %r before the lock"
                                   % (before_color,))

    # 4. A locker that dies leaves the session locked and dark
    write_config(CONFIG)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        start(compositor)
        wait_color(compositor, GREEN, "the window")
        before_state = windows(compositor)

        compositor.spawn_client("%s --color ff0000 --die-after 600" % LOCK)
        wait_color(compositor, RED, "the lock surface")
        # The process is gone, and the screen is not the session: the black the
        # compositor keeps for exactly this
        wait_color(compositor, BLACK, "the black after the locker died")
        refused(compositor, "key alt+return")
        if windows(compositor) != before_state:
            raise fx.ScenarioError("the dead locker took the session with it: "
                                   "%r" % (windows(compositor),))

    os.environ.pop("WET_CONFIG", None)
    print("session_lock: the lock covers the session, the input stops at it, "
          "the unlock gives it back, and a dead locker leaves it locked")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("session_lock", main))
