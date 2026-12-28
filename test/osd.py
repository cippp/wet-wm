#!/usr/bin/env python3
"""The OSD: a value plate of the WM's own, separate from the toast.

A volume key sends `osd volume <value>` on the control channel. The WM draws a
plate like the toast, with a bar under the text for the value, and takes it off
after `osd_timeout` ms. It is not a notification: no history entry (the infobar's
badge stays dim), no bus, no sound. What the scenario measures:

* the plate is drawn at the top of the screen and centred, with a bar in its
  bottom padding;
* the bar is 45% of the plate's inner width for `osd volume 45`, and 90% for
  `osd volume 90` — a second command replaces the plate (the plate's width is
  the new message's, not the old one's) and restarts its clock;
* a value above 100 (a PipeWire boost) is accepted up to 150: the bar is full
  and does not spill past the plate; 151 is refused;
* after `osd_timeout` the plate is gone with nothing pressed;
* `osd_timeout = 0` is the effect off: the command answers and draws nothing.

Mutations caught: no timer on the OSD (the plate is still there after
`osd_timeout`); the bar width not computed from the value (45 and 90 draw the
same bar); the OSD recorded in the history (the badge lights); the old plate
left on screen (the plate's box keeps the first message's width); the bar not
clamped above 100 (130 spills past the plate and its box grows); the limit back
at 100 (130 is refused).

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
TIMEOUT_MS = 350

CONFIG = ("background = #000000\nnotify_timeout = 8000\n"
          "osd_timeout = %d\ninfobar = bottom\nanimations = 0\n" % TIMEOUT_MS)

PAD = 10          # NOTIFY_PAD in src/notify.c
TOP_ROWS = 100    # the plate is at the top of the output
LIGHT = 300       # a channel sum, 0..765: the letters and the bar

# The infobar's badge, as in notify_history.py: the history dot at its right end
ICON = 24
PADDING = ICON // 8
DOT = ICON // 3
BADGE_GAP = ICON // 2
DIM = 150


def badge_centre():
    dots = 9 * DOT + 8 * (ICON // 6)
    length = dots + BADGE_GAP + DOT + BADGE_GAP + DOT + 2 * PADDING
    x = (WIDTH - length) // 2 + PADDING + dots + BADGE_GAP + DOT // 2
    y = HEIGHT - (ICON + 2 * PADDING) + (ICON + 2 * PADDING - DOT) // 2 + DOT // 2
    return x, y


def is_dim(colour):
    return all(channel < DIM for channel in colour)


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def plate(compositor, background):
    """The plate's box on the screen, or None when the top band is empty."""
    image = frame(compositor)
    xs, ys = [], []
    for y in range(0, min(TOP_ROWS, HEIGHT)):
        for x in range(WIDTH):
            if pixel(image, x, y) != background:
                xs.append(x)
                ys.append(y)
    if not xs:
        return None
    return {
        "image": image,
        "x": min(xs),
        "right": max(xs),
        "width": max(xs) - min(xs) + 1,
        "top": min(ys),
        "bottom": max(ys),
        "height": max(ys) - min(ys) + 1,
    }


def bright(colour):
    return sum(colour) > LIGHT


def bar(drawn):
    """The bar in the plate's bottom padding: (left, width) or None."""
    lefts, rights, rows = [], [], []
    # The bottom padding is PAD rows; the text ends above it, so the only
    # foreground pixels there are the bar
    for y in range(drawn["bottom"] - PAD + 1, drawn["bottom"] + 1):
        found = [x for x in range(drawn["x"], drawn["right"] + 1)
                 if bright(pixel(drawn["image"], x, y))]
        if found:
            rows.append(y)
            lefts.extend(found)
            rights.append(max(found))
    if not rows:
        return None
    return {"left": min(lefts), "width": max(rights) - min(lefts) + 1,
            "rows": len(rows)}


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def main():
    if shutil.which("fc-match") is None:
        print("skipped: no fontconfig, so a message cannot be drawn")
        return 77

    directory = tempfile.mkdtemp(prefix="wet-osd-")
    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = config
    compositor = fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"])
    try:
        compositor.ok("settle")
        background = pixel(compositor.dump("-"), WIDTH // 2, HEIGHT // 2)
        badge = badge_centre()
        expect(is_dim(pixel(compositor.dump("-"), *badge)),
               "the history badge is lit before anything happened")

        # The first value: the plate is drawn and the bar is 45% of its inner
        # width. The message is longer than the second one's, so a left-over
        # plate would show as a wider box
        compositor.ok("osd volume 45 a long message for the first value")
        first = plate(compositor, background)
        expect(first is not None,
               "osd volume 45 drew nothing: the frame is the backdrop")
        expect(abs((first["x"] + first["right"]) / 2 - WIDTH / 2) <= 2,
               "the OSD is not centred: x %d, right %d on an output %d wide"
               % (first["x"], first["right"], WIDTH))
        first_bar = bar(first)
        expect(first_bar is not None,
               "the OSD has no bar in the plate's bottom padding")
        inner = first["width"] - 2 * PAD
        expect(abs(first_bar["left"] - (first["x"] + PAD)) <= 1,
               "the bar starts at x %d, not at the plate's padding (x %d)"
               % (first_bar["left"], first["x"] + PAD))
        expect(abs(first_bar["width"] - inner * 45 / 100) <= 3,
               "the bar for 45 is %d px of %d inner px, not 45%%"
               % (first_bar["width"], inner))

        # A second value replaces the plate and restarts the clock: a wider bar,
        # and a narrower plate (the new message is shorter than the first)
        compositor.ok("osd volume 90")
        second = plate(compositor, background)
        expect(second is not None, "osd volume 90 drew nothing")
        second_bar = bar(second)
        expect(second_bar is not None, "the replaced OSD has no bar")
        inner2 = second["width"] - 2 * PAD
        expect(abs(second_bar["width"] - inner2 * 90 / 100) <= 3,
               "the bar for 90 is %d px of %d inner px, not 90%%"
               % (second_bar["width"], inner2))
        expect(second_bar["width"] * inner > first_bar["width"] * inner2 * 3 // 2,
               "the bar did not grow from 45 (%d of %d px) to 90 (%d of %d px)"
               % (first_bar["width"], inner, second_bar["width"], inner2))
        expect(second["width"] < first["width"],
               "the first plate is still on screen: width %d then %d"
               % (first["width"], second["width"]))
        expect(second["height"] == first["height"],
               "two plates are on screen: height %d then %d"
               % (first["height"], second["height"]))

        # Not a notification: the history badge stays dim
        expect(is_dim(pixel(second["image"], *badge)),
               "the OSD left a history entry: the badge is lit")

        # Above 100 (a PipeWire boost): accepted up to 150, the bar is full and
        # its box is the 100 one's (same fixed message, so the same plate); 151
        # is refused. Above the limit the bar would spill past the plate
        compositor.ok("osd volume 100 a fixed message")
        full = plate(compositor, background)
        expect(full is not None, "osd volume 100 drew nothing")
        full_bar = bar(full)
        expect(full_bar is not None, "the OSD for 100 has no bar")
        compositor.ok("osd volume 130 a fixed message")
        boost = plate(compositor, background)
        expect(boost is not None, "osd volume 130 drew nothing")
        boost_bar = bar(boost)
        expect(boost_bar is not None, "the OSD for 130 has no bar")
        inner3 = boost["width"] - 2 * PAD
        expect(boost_bar["width"] == inner3,
               "the bar for 130 is %d px of %d inner px, not full"
               % (boost_bar["width"], inner3))
        expect(boost["width"] == full["width"]
               and boost_bar["width"] == full_bar["width"],
               "the bar for 130 spilled past the plate: width %d then %d, bar "
               "%d then %d"
               % (full["width"], boost["width"], full_bar["width"],
                  boost_bar["width"]))
        try:
            compositor.ok("osd volume 151")
        except fx.ScenarioError:
            pass
        else:
            raise fx.ScenarioError("osd volume 151 was accepted, past 150")

        # Its own clock: the plate goes by itself
        time.sleep(TIMEOUT_MS / 1000 + 0.4)
        expect(plate(compositor, background) is None,
               "the OSD is still there %d ms after it was shown" % TIMEOUT_MS)

        # `osd_timeout = 0` is the effect off: the command answers and nothing
        # is drawn
        with open(config, "w") as file:
            file.write("background = #000000\nnotify_timeout = 8000\n"
                       "osd_timeout = 0\ninfobar = bottom\nanimations = 0\n")
        compositor.ok("reload")
        compositor.ok("osd volume 50")
        expect(plate(compositor, background) is None,
               "osd_timeout = 0 drew a plate anyway")
    finally:
        compositor.close()


if __name__ == "__main__":
    try:
        main()
    except fx.ScenarioError as error:
        print("FAIL: %s" % error)
        sys.exit(1)
