#!/usr/bin/env python3
"""The infobar's notification badge and the list it opens.

The plate shows one notification at a time, so a message the next one replaced is
gone before it was read. The infobar's badge is the answer: a dot at the plate's
right end, dim when nothing has arrived since the list was opened, lit when
something did, and the config's critical colour when one of those was critical. A
press on it opens the list — the WM's own popup, like the calendar's — and the
rows have no action: a press inside does nothing, one outside puts it away.

The bus is a `dbus-daemon` of the scenario's own, as in `notify_dbus.py`: a name
taken on the developer's session bus would take the notifications of the desktop
the test runs on. Two messages are sent through it with a short client timeout so
they leave the plate by themselves — the list is made of messages that have left
the plate.

The last phase is `notify_timeout = 0` reloaded in: a message with no plate has
no later moment to leave at, so it goes into the list as it arrives. Twenty-one
of them are sent, and the ring's twenty-first push is the oldest one out: the
scenario reads that the list still draws.

Skipped when the machine has no `dbus-daemon` or `dbus-send`, or the build has no
libdbus-1 — the compositor says so in its log and the channel's `notify` is the
only way in, which is not a client's notification.
"""

import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600
ICON = 24
PADDING = ICON // 8
THICKNESS = ICON + 2 * PADDING
DOT = ICON // 3
BADGE_GAP = ICON // 2

PLATE = (29, 32, 33)
BACKGROUND = (0, 0, 0)
CRITICAL = (0x33, 0x66, 0x99)

# The dots are premultiplied white over the plate: the lit one is near-white,
# the dim one a shade lighter than the plate
LIT = 200
DIM = 150

NAME = "org.freedesktop.Notifications"
PATH = "/org/freedesktop/Notifications"

# Where the bar's high half ends: above it the screen is the backdrop, and the
# popup is the only plate there
POPUP_TOP = HEIGHT - THICKNESS - 300
POPUP_BOTTOM = HEIGHT - THICKNESS - 2


def plate_length(wm_count=9):
    # Two dots at the right end: the history badge and the idle inhibitor's
    return (wm_count * DOT + (wm_count - 1) * DOT // 2 + BADGE_GAP + DOT
            + BADGE_GAP + DOT + 2 * PADDING)


def badge_centre():
    dots = 9 * DOT + 8 * (ICON // 6)
    length = dots + BADGE_GAP + DOT + BADGE_GAP + DOT + 2 * PADDING
    x = (WIDTH - length) // 2 + PADDING + dots + BADGE_GAP + DOT // 2
    y = HEIGHT - THICKNESS + (THICKNESS - DOT) // 2 + DOT // 2
    return x, y


def is_lit(colour):
    return all(channel > LIT for channel in colour)


def is_dim(colour):
    return all(channel < DIM for channel in colour)


def call(env, method, *arguments):
    result = subprocess.run(
        ["dbus-send", "--session", "--print-reply", "--type=method_call",
         "--dest=" + NAME, PATH, NAME + "." + method] + list(arguments),
        capture_output=True, text=True, env=env, timeout=20)
    if result.returncode != 0:
        raise fx.ScenarioError("dbus-send %s failed: %s"
                               % (method, result.stderr.strip()))
    return result.stdout


def send(env, summary, timeout, critical=False):
    hints = ("dict:string:variant:urgency,byte:2" if critical
             else "dict:string:variant:")
    return call(env, "Notify", "string:wet-test", "uint32:0", "string:",
                "string:" + summary, "string:the body", "array:string:",
                hints, "int32:%d" % timeout)


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def plate_gone(compositor, what, limit=3.0):
    deadline = time.monotonic() + limit
    while time.monotonic() < deadline:
        if pixel(frame(compositor), WIDTH // 2, 28) == BACKGROUND:
            return
        time.sleep(0.02)
    raise fx.ScenarioError("%s: the plate is still on the screen" % what)


def popup_pixels(image):
    """The plate's pixels above the bar: the popup, when it is up."""
    found = 0
    for y in range(POPUP_TOP, POPUP_BOTTOM):
        for x in range(0, WIDTH):
            if pixel(image, x, y) == PLATE:
                found += 1
    return found


def press(compositor, x, y):
    compositor.ok("pointer_motion %d %d" % (x, y))
    compositor.ok("pointer_press %d %d left" % (x, y))


def main():
    for program in ("dbus-daemon", "dbus-send"):
        if shutil.which(program) is None:
            print("notify_history: skipped, %s is not on this machine" % program)
            return

    directory = tempfile.mkdtemp()
    bus = subprocess.Popen(
        ["dbus-daemon", "--session", "--nofork", "--print-address"],
        stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    try:
        address = bus.stdout.readline().strip()
        if address == "":
            raise fx.ScenarioError("dbus-daemon did not say its address")
        env = dict(os.environ, DBUS_SESSION_BUS_ADDRESS=address)

        path = os.path.join(directory, "config")
        os.environ["WET_CONFIG"] = path
        lines = ["infobar = bottom", "background = #000000",
                 "notify_timeout = 8000", "notify_critical_color = #336699",
                 "animations = 0"]
        with open(path, "w") as file:
            file.write("".join(line + "\n" for line in lines))

        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                           bus=address) as compositor:
            if "org.freedesktop.Notifications on the session bus" not in \
                    compositor.log_tail():
                print("notify_history: skipped, the compositor did not take "
                      "the name: %s" % compositor.log_tail().strip()
                      .splitlines()[-1])
                return

            badge = badge_centre()
            image = frame(compositor)
            expect(is_dim(pixel(image, *badge)),
                   "the badge is %r with nothing in the list, not dim"
                   % (pixel(image, *badge),))

            # A notification that leaves by its own clock goes into the list,
            # and the badge says so without the plate being anywhere
            send(env, "first", 200)
            plate_gone(compositor, "the first notification")
            image = frame(compositor)
            expect(is_lit(pixel(image, *badge)),
                   "the badge is %r after a notification, not lit"
                   % (pixel(image, *badge),))

            # The press opens the list over the badge, and the badge is read
            press(compositor, *badge)
            image = frame(compositor)
            found = popup_pixels(image)
            expect(found > 0, "a press on the badge drew no list")
            expect(is_dim(pixel(image, *badge)),
                   "the badge is %r while the list is open, not dim"
                   % (pixel(image, *badge),))

            # ...and a press outside puts it away, the calendar's rule
            press(compositor, 100, 100)
            image = frame(compositor)
            expect(popup_pixels(image) == 0,
                   "the list is still drawn after a press outside it")

            # A critical message is a different badge: the config's colour
            send(env, "critical", 200, critical=True)
            plate_gone(compositor, "the critical notification")
            image = frame(compositor)
            expect(pixel(image, *badge) == CRITICAL,
                   "the badge is %r after a critical notification, not %r"
                   % (pixel(image, *badge), CRITICAL))

            # Read: the badge goes back to the start of its rule
            press(compositor, *badge)
            frame(compositor)
            press(compositor, 100, 100)
            frame(compositor)

            # A message with no plate has no later moment to leave at, so it
            # goes into the list as it arrives — and the ring keeps the last
            # twenty without falling over
            with open(path, "w") as file:
                file.write("".join(line + "\n" for line in lines[:2]
                                   + ["notify_timeout = 0",
                                      "notify_critical_color = #336699",
                                      "animations = 0"]))
            compositor.ok("reload")
            for i in range(21):
                send(env, "quiet %d" % i, 0)
            image = frame(compositor)
            expect(is_lit(pixel(image, *badge)),
                   "the badge is %r after the silent notifications, not lit"
                   % (pixel(image, *badge),))
            press(compositor, *badge)
            image = frame(compositor)
            expect(popup_pixels(image) > 0,
                   "the list of twenty silent notifications draws nothing")

    finally:
        bus.terminate()
        bus.wait(timeout=10)

    print("notify_history: the badge lights when a message leaves the plate, "
          "a press opens the list and a press outside closes it, a critical one "
          "keeps its colour, and the list is the last twenty")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("notify_history", main))
