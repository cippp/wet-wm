#!/usr/bin/env python3
"""The OSD's plate over a blurred or a sharp backdrop, and its icon.

Two sessions differ in one line (`blur = 3 5` against `blur = 0 0`), with a
translucent `osd_color` in both: the plate is a sheet the checker wallpaper
shows through, so the range of one channel along a row inside the plate is the
checker's own colours when the backdrop is sharp and nearly nothing when it is
blurred. The blur node is the plate's size and corners and sits under it; the
default opaque `osd_color` gets an alpha with the blur on so the backdrop is
still visible, and a colour that already has an alpha keeps it.

The icon is the one named by the OSD (`volume`, `brightness`): a theme with two
solid-colour pictures, each a colour nothing else draws, so "the plate has the
icon" is one pixel in the plate's left part.

Mutations caught: no blur node (the blurred session shows the checker's edges);
the blur node at the wrong place or size (the run is sharp again); the plate
left opaque with the blur on (the default-colour check sees the plate's own
colour); the icon not drawn (no icon pixel), the icon looked up by the whole
message instead of the name (no icon pixel).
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
CELL = 16
LIGHT = (0x80, 0x80, 0x80)
DARK = (0x20, 0x20, 0x20)

ICON_VOLUME = (255, 0, 255)
ICON_BRIGHTNESS = (0, 255, 255)
# The default osd_color, which the blur turns translucent on its own
PLATE = (0x1d, 0x20, 0x21)
ICON_SVG = ("<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24'>"
            "<rect width='24' height='24' fill='#%02x%02x%02x'/></svg>")
THEME = ("[Icon Theme]\nName=wet-test\nDirectories=24x24/apps\n\n"
         "[24x24/apps]\nSize=24\nType=Fixed\n")

BASE_CONFIG = ("background = #000000\nnotify_timeout = 8000\n"
               "osd_timeout = 5000\nanimations = 0\n"
               "icon_theme = wet-test\n")


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def write_theme(directory):
    data = os.path.join(directory, "data")
    apps = os.path.join(data, "icons", "wet-test", "24x24", "apps")
    os.makedirs(apps)
    with open(os.path.join(data, "icons", "wet-test", "index.theme"),
              "w") as file:
        file.write(THEME)
    for name, colour in (("volume", ICON_VOLUME),
                         ("brightness", ICON_BRIGHTNESS)):
        with open(os.path.join(apps, "%s.svg" % name), "w") as file:
            file.write(ICON_SVG % colour)
    os.environ["XDG_DATA_HOME"] = data


def write_config(directory, extra):
    path = os.path.join(directory, "config-%d" % len(extra))
    with open(path, "w") as file:
        file.write(BASE_CONFIG + extra + "\n")
    return path


def plate_bbox(image):
    xs, ys = [], []
    for y in range(0, 140):
        for x in range(WIDTH):
            colour = pixel(image, x, y)
            if colour != LIGHT and colour != DARK:
                xs.append(x)
                ys.append(y)
    expect(xs, "the OSD plate is not on the screen")
    return min(xs), max(xs), min(ys), max(ys)


def run(extra, message, renderer=None):
    directory = tempfile.mkdtemp(prefix="wet-osd-blur-")
    write_theme(directory)
    os.environ["WET_CONFIG"] = write_config(directory, extra)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer=renderer) as compositor:
        compositor.ok("set_wallpaper checker %d 808080 202020" % CELL)
        compositor.ok("osd %s" % message)
        compositor.ok("settle")
        return compositor.dump("-")


def row_range(image, left, right, top):
    """The range of the red channel along a row in the plate's top padding,
    above the text and the icon"""
    y = top + 4
    values = [pixel(image, x, y)[0]
              for x in range(left + 12, right - 8)]
    return max(values) - min(values)


def has_colour(image, colour, left, right, top, bottom):
    for y in range(top, bottom + 1):
        for x in range(left, (left + right) // 2 + 1):
            if pixel(image, x, y) == colour:
                return True
    return False


def check(renderer):
    sharp = run("blur = 0 0\nosd_color = #1d202155", "volume 45", renderer)
    blurred = run("blur = 3 5\nosd_color = #1d202155", "volume 45", renderer)
    default = run("blur = 3 5", "volume 45", renderer)

    left, right, top, bottom = plate_bbox(sharp)
    sharp_range = row_range(sharp, left, right, top)
    left2, right2, top2, _ = plate_bbox(blurred)
    blurred_range = row_range(blurred, left2, right2, top2)

    if sharp_range < 20:
        raise fx.ScenarioError(
            "the plate without a blur does not show the checker on %s: the "
            "run swings by %d" % (renderer or "gles2", sharp_range))
    if blurred_range > 15:
        raise fx.ScenarioError(
            "the plate with `blur = 3 5` still shows the checker's edges on "
            "%s: the run swings by %d" % (renderer or "gles2", blurred_range))

    # The default opaque `osd_color` gets an alpha with the blur on, so the
    # blurred backdrop still shows through the plate
    left3, right3, top3, _ = plate_bbox(default)
    middle = pixel(default, (left3 + right3) // 2, top3 + 4)
    expect(middle != PLATE,
           "the blur is on but the default plate stayed opaque on %s: %s"
           % (renderer or "gles2", middle))

    # The volume icon: a colour nothing else draws, in the plate's left part
    expect(has_colour(sharp, ICON_VOLUME, left, right, top, bottom),
           "the OSD has no volume icon in its plate on %s"
           % (renderer or "gles2"))
    expect(has_colour(sharp, ICON_BRIGHTNESS, left, right, top, bottom)
           is False,
           "the volume OSD drew the brightness icon on %s"
           % (renderer or "gles2"))

    # The brightness icon, named by the command
    brightness = run("blur = 0 0", "brightness 80", renderer)
    bleft, bright, btop, bbottom = plate_bbox(brightness)
    expect(has_colour(brightness, ICON_BRIGHTNESS, bleft, bright, btop,
                      bbottom),
           "the OSD has no brightness icon in its plate on %s"
           % (renderer or "gles2"))
    return sharp_range, blurred_range


def main():
    if shutil.which("fc-match") is None:
        print("skipped: no fontconfig, so a message cannot be drawn")
        return 77

    sharp, blurred = check(None)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer="vulkan") as probe:
        with open(probe.log_path, errors="replace") as file:
            log = file.read()
    if "Loading WLR_RENDERER option: vulkan" not in log:
        print("osd_blur: the Vulkan half is skipped, this machine did not "
              "open that renderer")
    else:
        check("vulkan")

    print("osd_blur: the plate sits on a blurred backdrop when the session "
          "blurs, and the icon is the one the OSD names, on GLES2 and on "
          "Vulkan (range %d then %d)" % (sharp, blurred))
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("osd_blur", main))
