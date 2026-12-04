#!/usr/bin/env python3
"""The WM saying something of its own, in words, on the screen.

A compositor has exactly one way to tell a person that their config does not
parse: the terminal it was started from, which is behind the windows by then.
This is the other one — a plate of the WM's own, above everything, with the
message in it, for `notify_timeout` ms. It is also the first thing in this WM
that draws text, and the first consumer of a font.

What the scenario measures, one property each:

* a message is drawn: the frame is not the background any more, in the middle of
  the top edge and nowhere else;
* the letters are in it: the plate is dark and the message light, and the pixels
  of the message colour are what prove a font was rasterized — a plate with
  nothing in it would pass every other check here;
* the plate is as wide as its message: the same command with a longer line is a
  wider plate, which is the second thing only a rendered run can do;
* it goes away on its own: after `notify_timeout` the frame is the background
  again, with no key pressed and nothing dismissed;
* a config line that does not read is a message too: `reload` with one is
  accepted — one bad line is one line — and the message it reported is on the
  screen, which is the path a keybind takes;
* `notify_timeout = 0` is the effect off: the command still answers, and nothing
  is drawn — the convention every other 0 in the config follows.

Mutations caught: the glyphs composited with the wrong sign (the plate is there
and empty: no message-coloured pixels, measured while writing this — fcft's
`glyph->y` is positive upwards and pixman's is positive downwards); a box sized
without the advance (the short and the long message are the same width); no
timer (the plate is still there after the timeout); `notify_show()` left out of
the reload path (the message is in the log and not on the screen).

Skipped when the build has no fcft: without a font there is nothing to draw, and
the compositor says so once in its log.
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

# The message is on screen for a moment, so the test does not wait for a person's
# four seconds: what is measured is that the clock runs, not how long it is
TIMEOUT_MS = 300

CONFIG = "notify_timeout = %d\n" % TIMEOUT_MS

# The plate's own colours, from `src/notify.c`: the message is the light one, and
# "light" is what tells a letter from the plate under it
LIGHT = 300  # a channel sum, 0..765: the plate is ~94, the letters ~632

# Where the plate is: the middle of the top edge, and how far down the message
# starts (NOTIFY_MARGIN in the source, plus the plate's padding)
PLATE_ROW = 30
PLATE_TOP = 16


def background(compositor):
    """The colour of a frame with nothing on it: the screen's middle, on a
    session with no windows, is the backdrop."""
    compositor.ok("settle")
    return pixel(compositor.dump("-"), WIDTH // 2, HEIGHT // 2)


def plate(compositor, colour):
    """The plate, as (x, width, height) — or None when the screen is empty.

    Found by the plate's own colour being different from the backdrop along the
    row the message sits on, then down the column where it starts.
    """
    frame = compositor.dump("-")
    row = [x for x in range(WIDTH)
           if pixel(frame, x, PLATE_ROW) != colour]
    if not row:
        return None
    left, right = min(row), max(row)
    column = [y for y in range(HEIGHT)
              if pixel(frame, left + 1, y) != colour]
    if not column:
        return None
    return {
        "frame": frame,
        "x": left,
        "width": right - left + 1,
        "height": max(column) - min(column) + 1,
        "top": min(column),
    }


def letters(drawn):
    """The message's own extent inside the plate, or None when there is none.

    A plate with no message colour in it is a box without a font; a message
    that runs to the plate's edge is one drawn where it does not belong — the
    glyphs are placed against the baseline, and the padding around a line is
    what says the baseline was found.
    """
    found = []
    for x in range(drawn["x"], drawn["x"] + drawn["width"]):
        for y in range(drawn["top"], drawn["top"] + drawn["height"]):
            red, green, blue = pixel(drawn["frame"], x, y)
            if red + green + blue > LIGHT:
                found.append((x, y))
    if not found:
        return None
    xs = [point[0] for point in found]
    ys = [point[1] for point in found]
    return {
        "left": min(xs),
        "right": max(xs),
        "top": min(ys),
        "bottom": max(ys),
        "count": len(found),
    }


def main():
    if shutil.which("fc-match") is None:
        print("skipped: no fontconfig, so a message cannot be drawn")
        return 77

    directory = tempfile.mkdtemp(prefix="wet-notify-")
    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = config
    compositor = fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"])
    try:
        colour = background(compositor)

        compositor.ok("notify the config was not understood")
        compositor.ok("settle")
        short = plate(compositor, colour)
        if short is None:
            raise fx.ScenarioError(
                "nothing was drawn for a message: the frame is the backdrop")
        if abs((short["x"] + short["width"] / 2) - WIDTH / 2) > 2:
            raise fx.ScenarioError(
                "the plate is not in the middle of the top edge: x %d, width"
                " %d, on an output %d wide"
                % (short["x"], short["width"], WIDTH))
        if short["top"] < PLATE_TOP:
            raise fx.ScenarioError(
                "the plate starts at y %d, above the margin" % short["top"])
        drawn = letters(short)
        if drawn is None:
            raise fx.ScenarioError(
                "the plate is empty: no message colour in %dx%d"
                % (short["width"], short["height"]))
        margins = {
            "left": drawn["left"] - short["x"],
            "right": short["x"] + short["width"] - 1 - drawn["right"],
            "top": drawn["top"] - short["top"],
            "bottom": short["top"] + short["height"] - 1 - drawn["bottom"],
        }
        if min(margins.values()) < 1:
            raise fx.ScenarioError(
                "the message runs to the plate's edge: %s around %d pixels of"
                " text in a %dx%d plate"
                % (margins, drawn["count"], short["width"], short["height"]))

        # A longer message, a wider plate: the box is the run's advance
        compositor.ok("notify the config was not understood, and this is the "
                      "line that says which one it was")
        compositor.ok("settle")
        longer = plate(compositor, colour)
        if longer is None:
            raise fx.ScenarioError("the longer message was not drawn")
        if longer["width"] <= short["width"]:
            raise fx.ScenarioError(
                "the plate did not grow with the message: %d then %d pixels"
                % (short["width"], longer["width"]))

        # The clock: nothing is pressed, the plate goes on its own
        time.sleep(TIMEOUT_MS / 1000 + 0.4)
        compositor.ok("settle")
        if plate(compositor, colour) is not None:
            raise fx.ScenarioError(
                "the plate is still there %d ms after it was shown"
                % TIMEOUT_MS)

                # The path a keybind takes: a file with a line that does not read,
        # reloaded. The reload is taken — one bad line is one line — and the
        # message it reported is on the screen
        # ...with the clock the rest of the scenario uses: the file that comes
        # with the bad line is still the file for everything it says
        with open(config, "w") as file:
            file.write("notify_timeout = %d\nthis is not a config line\n"
                       % TIMEOUT_MS)
        compositor.ok("reload")
        compositor.ok("settle")
        broken = plate(compositor, colour)
        if broken is None:
            raise fx.ScenarioError(
                "the reload's message is not on the screen: the frame is the"
                " backdrop")
        if letters(broken) is None:
            raise fx.ScenarioError("the reload error's plate is empty")

        # `notify_timeout = 0` is the effect off, as every other 0 is: the same
        # command answers and nothing is drawn
        with open(config, "w") as file:
            file.write("notify_timeout = 0\n")
        compositor.ok("reload")
        time.sleep(TIMEOUT_MS / 1000 + 0.4)
        compositor.ok("settle")
        compositor.ok("notify nothing should appear")
        compositor.ok("settle")
        if plate(compositor, colour) is not None:
            raise fx.ScenarioError(
                "notify_timeout = 0 drew a plate anyway")
    finally:
        compositor.close()


if __name__ == "__main__":
    try:
        main()
    except fx.ScenarioError as error:
        print("FAIL: %s" % error)
        sys.exit(1)
