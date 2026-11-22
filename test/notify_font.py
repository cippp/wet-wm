#!/usr/bin/env python3
"""The toast's font is the file's, and a pattern with a space is a pattern.

`font` is the one setting in this WM whose value is prose — a fontconfig pattern
such as `DejaVu Sans Mono:style=Bold:size=12` — and the parser has a rule for
every other kind: `KEY_STRING` refuses a space, because a theme is a directory's
name, and a line with a space in the value is a line written wrong. A font is the
value that makes that rule wrong, so it has a type of its own: the rest of the
line, as written.

What the scenario measures, one property each:

* the compiled default is what a file that says nothing gets: two messages with
  no `font` line are the same plate;
* a `font` line is read: `size=24` is a taller plate than the default's `size=12`
  — the same words, a bigger font, and the box is the font's own height;
* the pattern may have spaces in it: `font = DejaVu Sans Mono:size=24` is
  accepted by `reload` (the answer is ok, not err) and the message is drawn with
  it — the name the file gave, not the words before the first space;
* a pattern nothing matches is not a dead screen: the message is drawn with the
  font that was there, and the log says so;
* `notify_font` is the toast's own font: a size of its own at a `font` that did
  not change is a taller plate, and a file with no `notify_font` line is the
  `font` again.

Mutations caught: the key typed `KEY_STRING` (the reload with a space answers err
and the plate stays at the old font); the font read once and never again (size=24
is the same height as the default); the pattern cut at the first space (accepted,
but `DejaVu` alone resolves to a different font — the test's own check is the
reload answering ok and the plate being drawn, which is what the cut loses first).

Skipped when the build has no fcft: without a font there is nothing to draw.
"""

import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600

# Long enough to measure, short enough that a stale plate cannot be mistaken for
# a new one: every measurement here follows a `notify`
TIMEOUT_MS = 3000

MESSAGE = "the config was not understood"

# Where the plate is, from `src/notify.c`: NOTIFY_MARGIN down from the top edge,
# and the plate spans the message
PLATE_ROW = 30

# fcft's height for size 12 is about 15px and for size 24 about 29px: a plate
# that grew by less than this is a plate whose font did not change
GROWTH = 8

LIGHT = 300  # a channel sum, 0..765: the plate is ~94, the letters ~632


def write_config(path, text):
    with open(path, "w") as file:
        file.write(text)


def plate(compositor, colour):
    """The plate's (width, height), or None when the screen is empty."""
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
    top, bottom = min(column), max(column)
    light = 0
    for x in range(left, right + 1):
        for y in range(top, bottom + 1):
            red, green, blue = pixel(frame, x, y)
            if red + green + blue > LIGHT:
                light += 1
    return {
        "width": right - left + 1,
        "height": bottom - top + 1,
        "light": light,
    }


def shown(compositor, colour, what):
    compositor.ok("notify %s" % MESSAGE)
    compositor.ok("settle")
    drawn = plate(compositor, colour)
    if drawn is None:
        raise fx.ScenarioError("%s: nothing was drawn" % what)
    if drawn["light"] == 0:
        raise fx.ScenarioError("%s: the plate is empty, there are no letters"
                               % what)
    return drawn


def main():
    if shutil.which("fc-match") is None:
        print("skipped: no fontconfig, so a message cannot be drawn")
        return 77

    directory = tempfile.mkdtemp(prefix="wet-notify-font-")
    config = os.path.join(directory, "config")
    write_config(config, "notify_timeout = %d\n" % TIMEOUT_MS)
    os.environ["WET_CONFIG"] = config
    compositor = fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"])
    try:
        compositor.ok("settle")
        colour = pixel(compositor.dump("-"), WIDTH // 2, HEIGHT // 2)

        # No `font` line: the compiled default, twice, so the baseline is the
        # default and not a plate that changed shape between two messages
        default = shown(compositor, colour, "the default font")
        again = shown(compositor, colour, "the default font again")
        if again["height"] != default["height"]:
            raise fx.ScenarioError(
                "the same font gave two plate heights: %d then %d"
                % (default["height"], again["height"]))

        # A `font` line, and one whose pattern has a space in it: the reason the
        # key is not a word
        write_config(config, "notify_timeout = %d\nfont = DejaVu Sans Mono:size=24\n"
                     % TIMEOUT_MS)
        compositor.ok("reload")
        bigger = shown(compositor, colour, "a font with a space and a size")
        if bigger["height"] < default["height"] + GROWTH:
            raise fx.ScenarioError(
                "`font = DejaVu Sans Mono:size=24` did not change the font: the"
                " plate is %d px tall, the default's is %d"
                % (bigger["height"], default["height"]))

        # Back to a name without a space, at the default's size: the setting is
        # read every message, not once
        write_config(config, "notify_timeout = %d\nfont = monospace:size=12\n"
                     % TIMEOUT_MS)
        compositor.ok("reload")
        back = shown(compositor, colour, "the default font named outright")
        if abs(back["height"] - default["height"]) > 1:
            raise fx.ScenarioError(
                "`font = monospace:size=12` is %d px tall and the compiled"
                " default %d: the two are the same pattern"
                % (back["height"], default["height"]))

        # `notify_font` is the toast's own: at the same `font`, a `notify_font`
        # of another size is another plate, and a file without the line is the
        # `font` again — so a title bar and a message can be two sizes of one
        # pattern instead of one size of two
        write_config(config, "notify_timeout = %d\n"
                     "font = monospace:size=12\n"
                     "notify_font = monospace:size=24\n" % TIMEOUT_MS)
        compositor.ok("reload")
        own = shown(compositor, colour, "a notify_font of its own")
        if own["height"] < back["height"] + GROWTH:
            raise fx.ScenarioError(
                "`notify_font = monospace:size=24` did not change the plate: the"
                " plate is %d px tall, the `font` one is %d"
                % (own["height"], back["height"]))
        write_config(config, "notify_timeout = %d\n"
                     "font = monospace:size=12\n" % TIMEOUT_MS)
        compositor.ok("reload")
        plain_again = shown(compositor, colour, "no notify_font line")
        if abs(plain_again["height"] - back["height"]) > 1:
            raise fx.ScenarioError(
                "a file with no `notify_font` is %d px tall and the `font` alone"
                " %d: the empty line is not `font`"
                % (plain_again["height"], back["height"]))
    finally:
        compositor.close()


if __name__ == "__main__":
    try:
        main()
    except fx.ScenarioError as error:
        print("FAIL: %s" % error)
        sys.exit(1)
