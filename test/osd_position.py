#!/usr/bin/env python3
"""The OSD's position, margin, radius and colours, from the config file.

All the OSD's new keys sit next to `osd_timeout` and default to what the plate
always was (top-centre, 24 px margin, the windows' corner radius, the toast's
colours and a solid bar):

* every `osd_position` puts the plate's edge at `osd_margin` from the matching
  edges of the pointer's output: left/centre/right and top/bottom;
* `osd_color` and `osd_text_color` colour the plate and its letters,
  `osd_bar_color` and `osd_bar_end_color` are the two stops of the bar's
  gradient (the same colour in both is the solid bar it always was);
* `osd_radius` rounds the plate's corners: 0 is square, a positive number is
  its own radius, and -1 (the default) keeps the windows' `corner_radii`.

Mutations caught: ignoring `osd_position` (the corner/edge checks fail),
ignoring `osd_margin`, ignoring `osd_color`, ignoring the bar gradient (the far
end of the bar is the start colour), ignoring `osd_radius`.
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
MARGIN = 20


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def write_config(path, lines):
    with open(path, "w") as file:
        file.write("background = #000000\nnotify_timeout = 8000\n"
                   "osd_timeout = 5000\nanimations = 0\n")
        file.write("\n".join(lines) + "\n")


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def plate(compositor, background):
    image = frame(compositor)
    xs, ys = [], []
    for y in range(HEIGHT):
        for x in range(WIDTH):
            if pixel(image, x, y) != background:
                xs.append(x)
                ys.append(y)
    if not xs:
        return None
    return {"image": image, "x": min(xs), "right": max(xs),
            "width": max(xs) - min(xs) + 1, "top": min(ys),
            "bottom": max(ys), "height": max(ys) - min(ys) + 1}


def bar_row(drawn, plate_colour):
    """The bar's row in the plate's bottom padding, or None."""
    for y in range(drawn["bottom"] - 9, drawn["bottom"] - 2):
        for x in range(drawn["x"], drawn["right"] + 1):
            if pixel(drawn["image"], x, y) != plate_colour:
                return y
    return None


def main():
    if shutil.which("fc-match") is None:
        print("skipped: no fontconfig, so a message cannot be drawn")
        return 77

    directory = tempfile.mkdtemp(prefix="wet-osd-position-")
    config = os.path.join(directory, "config")
    os.environ["WET_CONFIG"] = config
    write_config(config, [])
    compositor = fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"])
    try:
        compositor.ok("settle")
        background = pixel(compositor.dump("-"), WIDTH // 2, HEIGHT // 2)

        # 1. Every position, at a margin that is not the default
        cases = [
            ("top-center", dict(top=MARGIN, centre=True)),
            ("top-left", dict(top=MARGIN, left=MARGIN)),
            ("top-right", dict(top=MARGIN, right=WIDTH - MARGIN - 1)),
            ("bottom-center", dict(bottom=HEIGHT - MARGIN - 1, centre=True)),
            ("bottom-left", dict(bottom=HEIGHT - MARGIN - 1, left=MARGIN)),
            ("bottom-right", dict(bottom=HEIGHT - MARGIN - 1,
                                  right=WIDTH - MARGIN - 1)),
        ]
        for position, want in cases:
            write_config(config, ["osd_position = %s" % position,
                                  "osd_margin = %d" % MARGIN])
            compositor.ok("reload")
            compositor.ok("osd volume 50")
            drawn = plate(compositor, background)
            expect(drawn is not None, "%s drew nothing" % position)
            if "top" in want:
                expect(drawn["top"] == want["top"],
                       "%s: top is %d, not %d" % (position, drawn["top"],
                                                 want["top"]))
            if "bottom" in want:
                expect(drawn["bottom"] == want["bottom"],
                       "%s: bottom is %d, not %d" % (position, drawn["bottom"],
                                                    want["bottom"]))
            if "left" in want:
                expect(drawn["x"] == want["left"],
                       "%s: left is %d, not %d" % (position, drawn["x"],
                                                   want["left"]))
            if "right" in want:
                expect(drawn["right"] == want["right"],
                       "%s: right is %d, not %d" % (position, drawn["right"],
                                                   want["right"]))
            if want.get("centre"):
                centre = (drawn["x"] + drawn["right"]) / 2
                expect(abs(centre - WIDTH / 2) <= 2,
                       "%s: centre is %.1f, not %d" % (position, centre,
                                                       WIDTH // 2))

        # 2. Colours: plate, letters and the bar's two gradient stops
        write_config(config, ["osd_position = bottom-right",
                              "osd_margin = 16",
                              "osd_color = #203040",
                              "osd_text_color = #00ff00",
                              "osd_bar_color = #ff0000",
                              "osd_bar_end_color = #0000ff",
                              "osd_radius = 0"])
        compositor.ok("reload")
        compositor.ok("osd volume 90")
        drawn = plate(compositor, background)
        expect(drawn is not None, "the coloured OSD drew nothing")
        expect(pixel(drawn["image"], drawn["x"] + 2, drawn["top"] + 2)
               == (0x20, 0x30, 0x40),
               "osd_color is %r, not the plate colour"
               % (pixel(drawn["image"], drawn["x"] + 2, drawn["top"] + 2),))
        green = False
        for y in range(drawn["top"], drawn["bottom"] - 9):
            for x in range(drawn["x"], drawn["right"] + 1):
                r, g, b = pixel(drawn["image"], x, y)
                if g > 180 and r < 80 and b < 80:
                    green = True
                    break
            if green:
                break
        expect(green, "osd_text_color = #00ff00 drew no green letter pixel")
        row = bar_row(drawn, (0x20, 0x30, 0x40))
        expect(row is not None, "the coloured OSD has no bar")
        bar_xs = [x for x in range(drawn["x"], drawn["right"] + 1)
                  if pixel(drawn["image"], x, row) != (0x20, 0x30, 0x40)]
        expect(len(bar_xs) > 20, "the bar is too short to read: %d px"
               % len(bar_xs))
        left = pixel(drawn["image"], bar_xs[0], row)
        middle = pixel(drawn["image"], bar_xs[len(bar_xs) // 2], row)
        right = pixel(drawn["image"], bar_xs[-1], row)
        expect(left[0] > 180 and left[2] < 80,
               "the bar starts at %r, not osd_bar_color red" % (left,))
        expect(right[2] > 180 and right[0] < 80,
               "the bar ends at %r, not osd_bar_end_color blue" % (right,))
        expect(middle != left and middle != right,
               "the bar has one colour: left %r, middle %r, right %r"
               % (left, middle, right))

        # 3. Radius: 0 is square, a positive number rounds, -1 follows the
        # windows' corner_radii
        write_config(config, ["osd_position = top-left", "osd_margin = 16",
                              "osd_color = #203040", "osd_radius = 0"])
        compositor.ok("reload")
        compositor.ok("osd volume 50")
        square = plate(compositor, background)
        expect(pixel(square["image"], square["x"], square["top"])
               == (0x20, 0x30, 0x40),
               "osd_radius = 0 did not draw a square corner")

        write_config(config, ["osd_position = top-left", "osd_margin = 16",
                              "osd_color = #203040", "osd_radius = 16"])
        compositor.ok("reload")
        compositor.ok("osd volume 50")
        rounded = plate(compositor, background)
        expect(pixel(rounded["image"], rounded["x"], rounded["top"])
               == background,
               "osd_radius = 16 drew the corner square")
        mid = rounded["top"] + rounded["height"] // 2
        expect(pixel(rounded["image"], rounded["x"], mid)
               == (0x20, 0x30, 0x40),
               "osd_radius = 16 cut the middle of the plate's edge")

        write_config(config, ["osd_position = top-left", "osd_margin = 16",
                              "osd_color = #203040",
                              "corner_radii = 16 16 16 16"])
        compositor.ok("reload")
        compositor.ok("osd volume 50")
        inherited = plate(compositor, background)
        expect(pixel(inherited["image"], inherited["x"], inherited["top"])
               == background,
               "osd_radius = -1 (default) did not follow corner_radii")
    finally:
        compositor.close()


if __name__ == "__main__":
    try:
        main()
    except fx.ScenarioError as error:
        print("FAIL: %s" % error)
        sys.exit(1)
