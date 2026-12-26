#!/usr/bin/env python3
"""The config error plate: it stays until clicked, and it is on every output.

A config line that does not parse is not a toast: it is a thing a person has to
read and fix, so the plate that names it does not run a clock. What the scenario
measures:

* the error is drawn on every enabled output, the first and one that arrives
  after it (`add_output`), not only on the screen under the pointer;
* it is still there after twice `notify_timeout`: the timeout is the toast's and
  does not apply to an error;
* a click on the plate takes it off every screen;
* a `reload` that parses takes it off as well, without a click;
* a second bad reload puts it up again, on both screens.

Mutations caught: arming `notify_timeout` for the error (the plate is gone after
the wait); drawing only on the pointer's output (the other screen has no plate);
not clearing on a good reload (the plate stays after a valid file).

Skipped when the build has no fcft: without a font there is nothing to draw.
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
SECOND = (640, 480)
TIMEOUT_MS = 250

GOOD = "notify_timeout = %d\nbackground = #000000\n" % TIMEOUT_MS
BAD = GOOD + "this is not a config line\n"

# The plate is at the top of each output, inside the first rows
TOP_ROWS = 100


def outputs(compositor):
    """(name, width, height, x, y) per output, from the channel."""
    found = []
    for line in compositor.ok("outputs"):
        words = line.split()
        if len(words) < 6 or words[0] != "output":
            continue
        wh = words[2].split("x")
        at = words[4].split(",")
        found.append((words[1], int(wh[0]), int(wh[1]), int(at[0]), int(at[1])))
    return found


def plate_pixels(frame, background):
    """Pixels of the plate at the top of one output's frame: anything that is
    not the backdrop in the band the plate sits in."""
    count = 0
    for y in range(0, min(TOP_ROWS, frame["height"])):
        for x in range(frame["width"]):
            if pixel(frame, x, y) != background:
                count += 1
    return count


def plate_box(frame, background):
    """The plate's box on one output, or None when there is none."""
    xs, ys = [], []
    for y in range(0, min(TOP_ROWS, frame["height"])):
        for x in range(frame["width"]):
            if pixel(frame, x, y) != background:
                xs.append(x)
                ys.append(y)
    if not xs:
        return None
    return min(xs), min(ys), max(xs), max(ys)


def has_plate(compositor, name, background):
    frame = compositor.dump(name)
    return plate_pixels(frame, background) > 0, frame


def main():
    if shutil.which("fc-match") is None:
        print("skipped: no fontconfig, so a message cannot be drawn")
        return 77

    directory = tempfile.mkdtemp(prefix="wet-config-error-")
    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write(GOOD)
    os.environ["WET_CONFIG"] = config

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        first = outputs(compositor)[0]
        background = pixel(compositor.dump(first[0]), WIDTH // 2, HEIGHT // 2)

        # A bad reload: the plate is on the first screen
        with open(config, "w") as file:
            file.write(BAD)
        compositor.ok("reload")
        compositor.ok("settle")
        drawn, _ = has_plate(compositor, first[0], background)
        if not drawn:
            raise fx.ScenarioError(
                "the config error is not on the first screen")

        # A second screen arrives while the error is up: it gets its own plate
        reply = compositor.ok("add_output %d %d" % SECOND)
        second = [line for line in reply
                  if line.startswith("output ")][0].split()[1]
        compositor.ok("settle")
        for output in outputs(compositor):
            if output[0] not in (first[0], second):
                continue
            drawn, _ = has_plate(compositor, output[0], background)
            if not drawn:
                raise fx.ScenarioError(
                    "the config error is not on %s: it is on one screen only"
                    % output[0])

        # No clock: twice the toast's timeout later the error is still there
        time.sleep(2 * TIMEOUT_MS / 1000 + 0.5)
        compositor.ok("settle")
        for name in (first[0], second):
            drawn, _ = has_plate(compositor, name, background)
            if not drawn:
                raise fx.ScenarioError(
                    "the config error left %s on its own: it must stay until "
                    "it is clicked" % name)

        # A click on the plate on the first screen takes it off both
        frame = compositor.dump(first[0])
        box = plate_box(frame, background)
        if box is None:
            raise fx.ScenarioError("no plate to click on the first screen")
        x = first[3] + (box[0] + box[2]) // 2
        y = first[4] + (box[1] + box[3]) // 2
        compositor.ok("pointer_motion %d %d" % (x, y))
        compositor.ok("pointer_press %d %d left" % (x, y))
        compositor.ok("settle")
        for name in (first[0], second):
            drawn, _ = has_plate(compositor, name, background)
            if drawn:
                raise fx.ScenarioError(
                    "the config error is still on %s after the click" % name)

        # A bad reload again, then a good one: the good one takes it off
        compositor.ok("reload")
        compositor.ok("settle")
        for name in (first[0], second):
            drawn, _ = has_plate(compositor, name, background)
            if not drawn:
                raise fx.ScenarioError(
                    "the second bad reload did not draw on %s" % name)
        with open(config, "w") as file:
            file.write(GOOD)
        compositor.ok("reload")
        compositor.ok("settle")
        for name in (first[0], second):
            drawn, _ = has_plate(compositor, name, background)
            if drawn:
                raise fx.ScenarioError(
                    "a reload that parses left the error on %s" % name)

    print("config_error: sticky on every output, gone on click and on a good "
          "reload")


if __name__ == "__main__":
    try:
        main()
    except fx.ScenarioError as error:
        print("FAIL: %s" % error)
        sys.exit(1)
