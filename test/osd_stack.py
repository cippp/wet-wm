#!/usr/bin/env python3
"""The OSD and the toast stack: one column at the top, older first.

When an OSD and a notification are on screen together they must not cover each
other. They sit in one column at the top of the screen in the order they
appeared: the older plate on top, the newer one below it with an 8 px gap
(NOTIFY_STACK_GAP). When the top one leaves, the other moves up into its place.

What the scenario measures, in pixels:

* a toast alone is at the top (y = NOTIFY_MARGIN);
* an OSD shown after it sits below the toast, with an 8 px gap, not on top of it;
* when the OSD times out, the toast is back at the top;
* an OSD shown first, then a toast: the OSD stays on top, the toast below it;
* when the toast times out, the OSD moves up to the top;
* the reverse clock: OSD first then a toast, and when the OSD times out first the
  toast moves up;
* the same move the other way: toast first, OSD below, the toast times out first
  and the OSD moves up.

Mutations caught: both placed at the same y (the two bands overlap); the
remaining plate not repositioned when the other leaves (its top stays at the
second row instead of the first).
"""

import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600
NOTIFY_MARGIN = 24
GAP = 8
OSD_MS = 600
NOTIFY_MS = 4000

CONFIG_A = ("background = #000000\nnotify_timeout = %d\n"
            "osd_timeout = %d\ninfobar = bottom\nanimations = 0\n"
            % (NOTIFY_MS, OSD_MS))
CONFIG_B = ("background = #000000\nnotify_timeout = 800\n"
            "osd_timeout = 2500\ninfobar = bottom\nanimations = 0\n")
CONFIG_C = ("background = #000000\nnotify_timeout = 2500\n"
            "osd_timeout = 800\ninfobar = bottom\nanimations = 0\n")


def bands(compositor, background):
    """The non-background rows in the top band, as separate plates."""
    compositor.ok("settle")
    image = compositor.dump("-")
    rows = []
    for y in range(0, 200):
        found = [x for x in range(WIDTH)
                 if pixel(image, x, y) != background]
        if found:
            rows.append((y, min(found), max(found)))
    result = []
    for y, left, right in rows:
        if result and y == result[-1]["bottom"] + 1:
            result[-1]["bottom"] = y
            result[-1]["left"] = min(result[-1]["left"], left)
            result[-1]["right"] = max(result[-1]["right"], right)
        else:
            result.append({"top": y, "bottom": y, "left": left, "right": right})
    for entry in result:
        entry["height"] = entry["bottom"] - entry["top"] + 1
    return result


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def expect_one(compositor, background, what):
    drawn = bands(compositor, background)
    expect(len(drawn) == 1, "%s: %d plates instead of one: %r" % (what, len(drawn), drawn))
    return drawn[0]


def expect_two(compositor, background, what):
    drawn = bands(compositor, background)
    expect(len(drawn) == 2, "%s: %d plates instead of two: %r" % (what, len(drawn), drawn))
    first, second = drawn
    gap = second["top"] - first["bottom"] - 1
    expect(gap == GAP, "%s: the gap between the plates is %d px, not %d"
           % (what, gap, GAP))
    return first, second


def main():
    if shutil.which("fc-match") is None:
        print("skipped: no fontconfig, so a message cannot be drawn")
        return 77

    directory = tempfile.mkdtemp(prefix="wet-osd-stack-")
    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write(CONFIG_A)
    os.environ["WET_CONFIG"] = config
    compositor = fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"])
    try:
        compositor.ok("settle")
        background = pixel(compositor.dump("-"), WIDTH // 2, HEIGHT // 2)

        # A toast alone is at the top
        compositor.ok("notify first message")
        toast_top = expect_one(compositor, background, "toast alone")["top"]
        expect(toast_top == NOTIFY_MARGIN,
               "the toast is at y %d, not at NOTIFY_MARGIN %d"
               % (toast_top, NOTIFY_MARGIN))

        # The OSD shown after it goes below the toast
        compositor.ok("osd volume 45")
        first, second = expect_two(compositor, background,
                                   "toast then OSD")
        expect(first["top"] == toast_top,
               "the older toast moved: top %d, was %d"
               % (first["top"], toast_top))
        expect(second["top"] > first["bottom"],
               "the OSD covers the toast: OSD top %d, toast bottom %d"
               % (second["top"], first["bottom"]))

        # When the OSD times out, the toast moves back to the top
        time.sleep(OSD_MS / 1000 + 0.15)
        back = expect_one(compositor, background, "toast after OSD timeout")
        expect(back["top"] == toast_top,
               "the toast stayed below after the OSD left: top %d, was %d"
               % (back["top"], toast_top))

        # The other order: OSD first, then a toast below it
        with open(config, "w") as file:
            file.write(CONFIG_B)
        compositor.ok("reload")
        compositor.ok("osd volume 30")
        compositor.ok("notify second message")
        first, second = expect_two(compositor, background, "OSD then toast")
        expect(first["top"] == toast_top,
               "the older OSD is not at the top: top %d, was %d"
               % (first["top"], toast_top))
        expect(second["top"] > first["bottom"],
               "the toast covers the OSD: toast top %d, OSD bottom %d"
               % (second["top"], first["bottom"]))

        # When the toast times out, the OSD moves up
        time.sleep(0.8 / 1000 + 1.0)
        up = expect_one(compositor, background, "OSD after toast timeout")
        expect(up["top"] == toast_top,
               "the OSD stayed below after the toast left: top %d, was %d"
               % (up["top"], toast_top))

        # The reverse clock: OSD first, toast below, OSD times out first
        with open(config, "w") as file:
            file.write(CONFIG_C)
        compositor.ok("reload")
        compositor.ok("osd volume 20")
        compositor.ok("notify third message")
        first, second = expect_two(compositor, background,
                                   "OSD then toast, OSD first")
        expect(first["top"] == toast_top,
               "the older OSD is not at the top: top %d, was %d"
               % (first["top"], toast_top))
        time.sleep(0.8 / 1000 + 1.0)
        after = expect_one(compositor, background,
                           "toast after OSD timeout first")
        expect(after["top"] == toast_top,
               "the toast stayed below after the OSD left: top %d, was %d"
               % (after["top"], toast_top))

        # And the other way the older one can leave: toast first, OSD below,
        # the toast times out first and the OSD moves up
        with open(config, "w") as file:
            file.write(CONFIG_B)
        compositor.ok("reload")
        compositor.ok("notify fourth message")
        compositor.ok("osd volume 40")
        first, second = expect_two(compositor, background,
                                   "toast then OSD, toast first")
        expect(first["top"] == toast_top,
               "the older toast is not at the top: top %d, was %d"
               % (first["top"], toast_top))
        time.sleep(0.8 / 1000 + 1.0)
        after = expect_one(compositor, background,
                           "OSD after toast timeout first")
        expect(after["top"] == toast_top,
               "the OSD stayed below after the toast left: top %d, was %d"
               % (after["top"], toast_top))
    finally:
        compositor.close()


if __name__ == "__main__":
    try:
        sys.exit(main() or 0)
    except fx.ScenarioError as error:
        print("FAIL: %s" % error)
        sys.exit(1)
