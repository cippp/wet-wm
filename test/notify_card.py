#!/usr/bin/env python3
"""A notification with a body is a card: bold title, body rows, big avatar.

A bus notification has two strings — a summary and a body. With no body the
plate is the one line the toast always drew: the summary in the plate's font and
the icon at `notify_icon_size`. With a body the plate is the card the second
capture shows: the summary is a bold title on the first row, the body is
wrapped under it in the regular font, and the icon is an avatar twice the size
at the left edge.

One property each:

* the card is taller than the one-line plate, and has two blocks of text — the
  title block and the body block, with a gap between them;
* the title is bold: the same summary drawn as a one-line toast (regular) has a
  different pixel mask in its text block than the card's title block;
* the body is the regular font: a body "x" has the same pixel mask as the
  one-line toast of "x";
* the avatar is twice the icon: the icon's coloured square is 48 px on the card
  and 24 px on the one-line plate (`notify_icon_size = 24`), and sits on the
  left of the title;
* a long body wraps inside the plate's share of the output and grows the plate
  by rows;
* a notification with no body is the one-line plate it always was (one text
  block, the icon at `notify_icon_size`).

Mutations caught: the title drawn in the regular font (the title masks are
equal), the body drawn in the bold font (the body mask differs from the
one-line toast), the avatar left at `notify_icon_size` (the card icon is 24 px,
same as the one-line one), the body put back on the summary's line with a dash
(one text block and the same plate height), the body not wrapped (the plate is
wider than its share of the output).

Skipped when the machine has no `dbus-daemon` or `dbus-send`, or when the build
has no libdbus-1 or no fcft: the log says which, and there is no card to read.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600
BACKGROUND = (0, 255, 0)
PLATE = (0x1d, 0x20, 0x21)
ICON = (255, 0, 255)
ICON_SVG = ("<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24'>"
            "<rect width='24' height='24' fill='#ff00ff'/></svg>")
THEME = ("[Icon Theme]\nName=wet-test\nDirectories=24x24/apps\n\n"
         "[24x24/apps]\nSize=24\nType=Fixed\n")
CONFIG = ("background = #00ff00\nlayout = tile\nborder = 0\n"
          "notify_timeout = 8000\nnotify_icon_size = 24\n"
          "icon_theme = wet-test\n")

PLATE_X = WIDTH // 2
PLATE_Y = 28
NAME = "org.freedesktop.Notifications"
PATH = "/org/freedesktop/Notifications"
LIGHT = 300

AVATAR = 48  # notify_icon_size * NOTIFY_AVATAR_SCALE (2)
ICON_SIDE = 24


def call(env, method, *arguments, timeout=20):
    result = subprocess.run(
        ["dbus-send", "--session", "--print-reply", "--type=method_call",
         "--dest=" + NAME, PATH, NAME + "." + method] + list(arguments),
        capture_output=True, text=True, env=env, timeout=timeout)
    if result.returncode != 0:
        raise fx.ScenarioError("dbus-send %s failed: %s"
                               % (method, result.stderr.strip()))
    return result.stdout


def the_id(reply):
    match = re.search(r"uint32 (\d+)", reply)
    if match is None:
        raise fx.ScenarioError("the reply has no id in it: %r" % reply)
    return match.group(1)


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def plate_box(image):
    """The plate's bounding box: every pixel that is not the green backdrop."""
    xs, ys = [], []
    for y in range(HEIGHT):
        for x in range(WIDTH):
            if pixel(image, x, y) != BACKGROUND:
                xs.append(x)
                ys.append(y)
    if not xs:
        raise fx.ScenarioError("notify_card: no plate on the screen")
    return min(xs), min(ys), max(xs) - min(xs) + 1, max(ys) - min(ys) + 1


def plate_gone(compositor, what, limit=4.0):
    deadline = time.monotonic() + limit
    while time.monotonic() < deadline:
        if pixel(frame(compositor), PLATE_X, PLATE_Y) == BACKGROUND:
            return
        time.sleep(0.02)
    raise fx.ScenarioError("notify_card: %s: the plate is still on screen"
                           % what)


def text_mask(image, plate, colour):
    """Pixels of one colour inside the plate, relative to the plate's top-left."""
    left, top, width, height = plate
    found = set()
    for y in range(top, top + height):
        for x in range(left, left + width):
            got = pixel(image, x, y)
            if got == colour:
                found.add((x - left, y - top))
    return found


def text_pixels(image, plate):
    """The bright pixels (letters) inside the plate, relative to its top-left."""
    left, top, width, height = plate
    found = set()
    for y in range(top, top + height):
        for x in range(left, left + width):
            red, green, blue = pixel(image, x, y)
            if red + green + blue > LIGHT and (red, green, blue) != ICON:
                found.add((x - left, y - top))
    return found


def blocks(mask):
    """The text blocks: groups of rows with pixels, split by an empty row."""
    rows = sorted({y for _, y in mask})
    if not rows:
        raise fx.ScenarioError("notify_card: no text on the plate")
    groups = [[rows[0]]]
    for row in rows[1:]:
        if row - groups[-1][-1] > 1:
            groups.append([row])
        else:
            groups[-1].append(row)
    result = []
    for group in groups:
        pixels = {(x, y) for x, y in mask if y in group}
        xs = [x for x, _ in pixels]
        ys = [y for _, y in pixels]
        left, top = min(xs), min(ys)
        result.append({
            "rows": (min(ys), max(ys)),
            "pixels": pixels,
            "shape": {(x - left, y - top) for x, y in pixels},
        })
    return result


def icon_box(image, plate):
    left, top, width, height = plate
    found = [(x, y) for y in range(top, top + height)
             for x in range(left, left + width)
             if pixel(image, x, y) == ICON]
    if not found:
        raise fx.ScenarioError("notify_card: the plate has no icon in it")
    xs = [x for x, _ in found]
    ys = [y for _, y in found]
    return min(xs), min(ys), max(xs) - min(xs) + 1, max(ys) - min(ys) + 1


def send(env, compositor, summary, body, hints="dict:string:variant:"):
    reply = call(env, "Notify", "string:card-test", "uint32:0",
                 "string:with an icon" if "wet-test-app" in hints else "string:",
                 "string:" + summary, "string:" + body,
                 "array:string:", hints, "int32:0")
    compositor.ok("settle")
    image = frame(compositor)
    plate = plate_box(image)
    call(env, "CloseNotification", "uint32:" + the_id(reply))
    plate_gone(compositor, "closed %r" % summary)
    return image, plate


def main():
    for program in ("dbus-daemon", "dbus-send"):
        if shutil.which(program) is None:
            print("notify_card: skipped, %s is not on this machine" % program)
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
        with open(path, "w") as file:
            file.write(CONFIG)
        os.environ["WET_CONFIG"] = path

        data = os.path.join(directory, "data")
        apps = os.path.join(data, "applications")
        theme_icon = os.path.join(data, "icons", "wet-test", "24x24", "apps")
        os.makedirs(apps)
        os.makedirs(theme_icon)
        with open(os.path.join(data, "icons", "wet-test", "index.theme"),
                  "w") as file:
            file.write(THEME)
        with open(os.path.join(theme_icon, "wet-test-icon.svg"), "w") as file:
            file.write(ICON_SVG)
        with open(os.path.join(apps, "wet-test-app.desktop"), "w") as file:
            file.write("[Desktop Entry]\nName=Wet test\nIcon=wet-test-icon\n")
        os.environ["XDG_DATA_HOME"] = data

        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                           bus=address) as compositor:
            if "org.freedesktop.Notifications on the session bus" not in \
                    compositor.log_tail():
                print("notify_card: skipped, the compositor did not take the "
                      "name: %s"
                      % compositor.log_tail().strip().splitlines()[-1])
                return
            # Nothing drawn yet: the screen is the backdrop
            check_pixel(frame(compositor), PLATE_X, PLATE_Y,
                        "the screen before the notifications", BACKGROUND)

            # 1. The one-line plate: the summary alone, no icon
            one_image, one_plate = send(env, compositor, "Hello title", "")
            check_pixel(one_image, PLATE_X, PLATE_Y,
                        "the one-line plate", PLATE)
            one_mask = text_pixels(one_image, one_plate)
            one_blocks = blocks(one_mask)
            if len(one_blocks) != 1:
                raise fx.ScenarioError(
                    "notify_card: a notification without a body is not one "
                    "line: %d text blocks" % len(one_blocks))

            # 2. The same summary with a body: the card
            card_image, card_plate = send(env, compositor, "Hello title", "x")
            card_mask = text_pixels(card_image, card_plate)
            card_blocks = blocks(card_mask)
            if len(card_blocks) < 2:
                raise fx.ScenarioError(
                    "notify_card: the body is not a row of its own: %d text "
                    "blocks, plate %s" % (len(card_blocks), card_plate))
            if card_plate[3] <= one_plate[3] + 8:
                raise fx.ScenarioError(
                    "notify_card: the card is not taller than the one line: "
                    "%d px vs %d px" % (card_plate[3], one_plate[3]))
            if card_plate[2] != one_plate[2]:
                raise fx.ScenarioError(
                    "notify_card: the card and the one line of the same title "
                    "are %d and %d px wide" % (card_plate[2], one_plate[2]))

            # The title is bold: its block is not the regular summary's block
            if card_blocks[0]["shape"] == one_blocks[0]["shape"]:
                raise fx.ScenarioError(
                    "notify_card: the title is drawn in the regular font: its "
                    "pixels are the one-line summary's")
            if not card_blocks[0]["shape"]:
                raise fx.ScenarioError("notify_card: the title has no pixels")

            # The body is the regular font: its block is the one-line "x"'s
            body_image, body_plate = send(env, compositor, "x", "")
            body_one = blocks(text_pixels(body_image, body_plate))
            if len(body_one) != 1:
                raise fx.ScenarioError("notify_card: the one-line `x` is not "
                                       "one block: %d" % len(body_one))
            if card_blocks[1]["shape"] != body_one[0]["shape"]:
                raise fx.ScenarioError(
                    "notify_card: the body is not drawn in the regular font: "
                    "its pixels differ from the one-line toast's `x`")

            # 3. The avatar: the icon is 48 px on the card, 24 px on the line
            line_icon_image, line_icon_plate = send(
                env, compositor, "with an icon", "",
                "dict:string:variant:desktop-entry,string:wet-test-app")
            line_icon = icon_box(line_icon_image, line_icon_plate)
            if not (ICON_SIDE - 2 <= line_icon[2] <= ICON_SIDE + 2):
                raise fx.ScenarioError(
                    "notify_card: the one-line icon is %dx%d, expected about "
                    "%dx%d" % (line_icon[2], line_icon[3], ICON_SIDE,
                               ICON_SIDE))
            avatar_image, avatar_plate = send(
                env, compositor, "with an icon", "and a body",
                "dict:string:variant:desktop-entry,string:wet-test-app")
            avatar = icon_box(avatar_image, avatar_plate)
            if not (AVATAR - 2 <= avatar[2] <= AVATAR + 2
                    and AVATAR - 2 <= avatar[3] <= AVATAR + 2):
                raise fx.ScenarioError(
                    "notify_card: the avatar is %dx%d, expected about %dx%d "
                    "(twice notify_icon_size)" % (avatar[2], avatar[3],
                                                  AVATAR, AVATAR))
            if avatar[2] < line_icon[2] * 2 - 2:
                raise fx.ScenarioError(
                    "notify_card: the avatar is not twice the icon: %d px vs "
                    "%d px" % (avatar[2], line_icon[2]))
            # The avatar is on the left: its right edge is before the plate's
            # middle and the text starts to its right
            if avatar[0] + avatar[2] > avatar_plate[0] + avatar_plate[2] // 2:
                raise fx.ScenarioError("notify_card: the avatar is not on the "
                                       "left edge: %s in %s"
                                       % (avatar, avatar_plate))
            avatar_mask = text_pixels(avatar_image, avatar_plate)
            if min(x for x, _ in avatar_mask) < avatar[2]:
                raise fx.ScenarioError("notify_card: text starts over the "
                                       "avatar: text at x=%d, avatar %d px"
                                       % (min(x for x, _ in avatar_mask),
                                          avatar[2]))
            if avatar_plate[3] <= line_icon_plate[3]:
                raise fx.ScenarioError(
                    "notify_card: the card with an avatar is not taller than "
                    "the one-line icon plate: %d vs %d"
                    % (avatar_plate[3], line_icon_plate[3]))

            # 4. A long body wraps inside the plate's share and adds rows
            long_body = ("one two three four five six seven eight nine ten "
                         "eleven twelve thirteen fourteen fifteen sixteen "
                         "seventeen eighteen nineteen twenty")
            wrap_image, wrap_plate = send(env, compositor, "wrapped", long_body)
            if wrap_plate[2] > int(WIDTH * 0.8):
                raise fx.ScenarioError(
                    "notify_card: the long body is %d px wide, past the "
                    "%d px share of the output"
                    % (wrap_plate[2], int(WIDTH * 0.8)))
            wrap_blocks = blocks(text_pixels(wrap_image, wrap_plate))
            if len(wrap_blocks) < 3:
                raise fx.ScenarioError(
                    "notify_card: the long body did not wrap into rows: %d "
                    "text blocks" % len(wrap_blocks))

    finally:
        bus.terminate()
        bus.wait(timeout=10)
    print("notify_card: a body draws a bold title, body rows and a doubled "
          "avatar; no body is one line")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("notify_card", main))
