#!/usr/bin/env python3
"""Minimize: a floating window goes off the screen into a cell of the infobar.

`mod+n` takes the window in use off the screen — only a float, because a tiled
window's box is the layout's — and the plate grows a cell for it: the window's
own picture, rendered at the cell's size when it is minimized (`lib/thumbnail`),
or the application's icon when that render fails. A press on that cell brings
the window back in the box it had, and the plate goes back to the dots.

Two windows, one run each, so that both pictures are the one cell on the plate:
the first is blue and the second red, so the first cell must be blue and the
second red. A cell is the window's content, not a fixed application icon: the
same program with two windows has two different cells.

The end is the cells' other half: the cells are the workspace's (another
workspace's bar carries none, and the one it belongs to gets its back), a window
minimized on each of two workspaces is one cell on each and none on the other,
both windows minimized, then the pointer rests
on a cell. The whole title is what a hover adds — after a delay, and gone the
moment the pointer leaves or the press comes. The titles differ in length, so the two
popups differ in width, and each one is centred on the cell it hangs from.

What it catches: a `minimize` that leaves the scene node on (the window is still
drawn), a cell that appears but whose press does nothing, a window that comes
back in another box, a `client_visible()` that does not know about the state
(the focus stays on a window nobody can see), a cell that shows the application
icon instead of the window's own picture, and one that mixes up two windows'
pictures.
"""

import os
import shutil
import struct
import sys
import tempfile
import time
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
ICON = 24
PADDING = ICON // 8
THICKNESS = ICON + 2 * PADDING
DOT = ICON // 3
DOT_GAP = ICON // 6
DOTS = 9 * DOT + 8 * DOT_GAP
BADGE = ICON // 2 + DOT
# The idle inhibitor's dot after the badge, the same size and gap
IDLE = ICON // 2 + DOT
# One cell: the gap before the row, the square, and the gap after it
CELL = ICON // 2 + ICON + ICON // 2
PLATE = (29, 32, 33)
# The two windows' titles: one application, two windows, and the length is what
# the popups are told apart by
SHORT = "tab-one"
LONG = "the-second-window-with-a-long-title"
# The plate lifted a shade (`bar_slot_colour()`: 18% of the way to white)
SLOT = (70, 72, 73)
# The picture in the theme: nothing else on the screen is this colour
PICTURE = (0, 255, 255)

# The client's `app_id`, which is what the entry is looked up by
APP_ID = "umbrella-toplevel"

CONFIG = ("infobar = bottom\nlayout = tile\nborder = 0\nanimations = 0\n"
          "icon_theme = hicolor\nicon_size = %d\n" % ICON)


def write_png(path, colour, size):
    """A square of one colour: the smallest picture an icon theme can hold."""
    raw = b"".join(b"\x00" + bytes(colour) * size for _ in range(size))

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff))

    with open(path, "wb") as file:
        file.write(b"\x89PNG\r\n\x1a\n"
                   + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2,
                                                0, 0, 0))
                   + chunk(b"IDAT", zlib.compress(raw))
                   + chunk(b"IEND", b""))


def data_home():
    """A data directory with one entry, for the client, and one picture."""
    home = tempfile.mkdtemp(prefix="wet-min-")
    apps = os.path.join(home, "applications")
    os.makedirs(apps)
    with open(os.path.join(apps, APP_ID + ".desktop"), "w") as file:
        file.write("[Desktop Entry]\n"
                   "Type=Application\n"
                   "Name=Wet Minimize\n"
                   "Exec=true\n"
                   "Icon=wet-min\n")
    theme = os.path.join(home, "icons", "hicolor")
    os.makedirs(os.path.join(theme, "24x24", "apps"))
    with open(os.path.join(theme, "index.theme"), "w") as file:
        file.write("[Icon Theme]\n"
                   "Name=hicolor\n"
                   "Directories=24x24/apps\n"
                   "\n"
                   "[24x24/apps]\n"
                   "Size=24\n"
                   "Type=Fixed\n"
                   "Context=Applications\n")
    write_png(os.path.join(theme, "24x24", "apps", "wet-min.png"), PICTURE,
              ICON)
    return os.path.join(apps, APP_ID + ".desktop")


def plate_left(frame):
    y = HEIGHT - THICKNESS + 1
    for x in range(WIDTH):
        if pixel(frame, x, y) == PLATE:
            return x
    raise fx.ScenarioError("no infobar plate at the bottom: row %d is empty"
                           % y)


def taskbar_length(cells):
    """`infobar_taskbar_length()`: the row's own room, gaps and half-cells."""
    if cells == 0:
        return 0
    gap = max(2, ICON // 6)
    return (ICON // 2 + cells * ICON + (cells - 1) * gap + ICON // 2)


def plate_with(frame, cells):
    """The plate's left edge with `cells` cells on it, as the row places it."""
    return (WIDTH - (DOTS + taskbar_length(cells) + BADGE + IDLE
                     + 2 * PADDING)) // 2


def client_lines(compositor):
    with open(os.path.join(compositor.runtime, "wet", "state")) as file:
        return [line for line in file.read().splitlines()
                if line.startswith("client ")]


def box(line):
    fields = line.split()
    at = fields.index("geom")
    x, y = fields[at + 1].split(",")
    width, height = fields[at + 2].split("x")
    return int(x), int(y), int(width), int(height)


def box_of(compositor, client):
    """The `geom` of one window, by the id the state names it with."""
    for line in client_lines(compositor):
        if int(line.split()[1]) == client:
            return box(line)
    raise fx.ScenarioError("client %d is not in the state" % client)


def focused(compositor):
    reply = compositor.ok("focused")
    return int(reply[0].split()[1]) if reply else -1


def cell_centre_at(plate, index):
    """The middle of one cell: after the dots, then one pitch per cell."""
    gap = max(2, ICON // 6)
    x = plate + PADDING + DOTS + ICON // 2 + ICON // 2 + index * (ICON + gap)
    y = HEIGHT - THICKNESS // 2
    return x, y


def cell_centre(plate):
    return cell_centre_at(plate, 0)


def row_of(compositor):
    """The cells' windows in the order they get one: the client list's."""
    row = []
    for line in client_lines(compositor):
        fields = line.split()
        row.append((int(fields[1]), line.rsplit(" title ", 1)[1]))
    return row


def tip_run(frame):
    """The title's popup, as the plate-coloured band above the bar: (left,
    width) or None. The glyphs inside it are ink and not the band's colour, so
    the answer is where the band starts and ends, not a whole row."""
    top = HEIGHT - THICKNESS - 30
    bottom = HEIGHT - THICKNESS - 6
    left, right = None, None
    for y in range(top, bottom):
        for x in range(WIDTH):
            if pixel(frame, x, y) != PLATE:
                continue
            if left is None or x < left:
                left = x
            if right is None or x > right:
                right = x
    if left is None:
        return None
    return left, right - left + 1


def nothing_drawn_in(frame, colour, what):
    # The bar is not the window's place: the cell shows a thumbnail of the
    # window, so the window's colour in the bar is the cell and not the window
    for x in range(0, WIDTH, 4):
        for y in range(0, HEIGHT - THICKNESS, 4):
            if pixel(frame, x, y) == colour:
                raise fx.ScenarioError("%s is still drawn at %s" % (what, (x, y)))


def minimize(compositor, client, other_colour):
    """`mod+n` on a window, and the checks the cell has to pass as it appears."""
    before = box_of(compositor, client)
    compositor.ok("focus %d" % client)
    compositor.ok("settle")
    compositor.ok("key super+n")
    compositor.ok("settle")
    time.sleep(0.3)

    frame = compositor.dump("-")
    if plate_left(frame) != plate_with(frame, 1):
        raise fx.ScenarioError(
            "the minimized window left no cell: the plate starts at %d"
            % plate_left(frame))
    if focused(compositor) == client:
        raise fx.ScenarioError("the minimized window kept the focus")
    if box_of(compositor, client) != before:
        raise fx.ScenarioError("minimizing moved the window's own box")
    nothing_drawn_in(frame, other_colour, "the minimized window")
    return frame


def restore(compositor, client, before):
    """A press on the cell: the window back, in its box, focused."""
    frame = compositor.dump("-")
    centre = cell_centre(plate_left(frame))
    compositor.ok("pointer_motion %d %d" % centre)
    compositor.ok("pointer_press %d %d left" % centre)
    compositor.ok("settle")
    time.sleep(0.3)
    frame = compositor.dump("-")
    if plate_left(frame) != plate_with(frame, 0):
        raise fx.ScenarioError("the cell stayed on the plate after the press")
    if focused(compositor) != client:
        raise fx.ScenarioError("the press on the cell did not focus the "
                               "window: %d" % focused(compositor))
    if box_of(compositor, client) != before:
        raise fx.ScenarioError("the window came back in another box")


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    entry = data_home()
    home = os.path.dirname(os.path.dirname(entry))
    previous = {name: os.environ.get(name)
                for name in ("XDG_DATA_HOME", "XDG_DATA_DIRS")}
    os.environ["XDG_DATA_HOME"] = home
    os.environ["XDG_DATA_DIRS"] = "/nonexistent"
    try:
        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
            compositor.spawn_client("%s --size 300x200 --color 0000ff --title %s"
                                    % (CLIENT, SHORT))
            compositor.ok("wait_mapped 1")
            compositor.spawn_client("%s --size 300x200 --color ff0000 --title %s"
                                    % (CLIENT, LONG))
            compositor.ok("wait_mapped 2")
            # Both floats: a tiled window is the layout's and is not minimized
            compositor.ok("layout float")
            compositor.ok("settle")
            time.sleep(0.3)

            frame = compositor.dump("-")
            if plate_left(frame) != plate_with(frame, 0):
                raise fx.ScenarioError("the plate carries a cell before any "
                                       "window was minimized")
            if len(client_lines(compositor)) != 2:
                raise fx.ScenarioError("the state has %d windows"
                                       % len(client_lines(compositor)))
            first = box_of(compositor, 1)
            second = box_of(compositor, 2)

            # The cell is the window's own picture: the blue of its content,
            # not the application's cyan icon
            frame = minimize(compositor, 1, (0, 0, 255))
            centre = cell_centre(plate_left(frame))
            if pixel(frame, *centre) != (0, 0, 255):
                raise fx.ScenarioError(
                    "the cell is not the window's picture: %s at %s"
                    % (pixel(frame, *centre), centre))
            if box_of(compositor, 2) != second:
                raise fx.ScenarioError("minimizing took the other window's room")
            restore(compositor, 1, first)

            # The other window has its own picture: two windows of one
            # application are two cells, and the colour says which is which
            os.unlink(entry)
            frame = minimize(compositor, 2, (255, 0, 0))
            centre = cell_centre(plate_left(frame))
            if pixel(frame, *centre) != (255, 0, 0):
                raise fx.ScenarioError(
                    "the second cell is %s at %s, not the window's red"
                    % (pixel(frame, *centre), centre))
            if box_of(compositor, 1) != first:
                raise fx.ScenarioError("minimizing took the other window's room")
            restore(compositor, 2, second)

            # Both away: the same picture on both cells, and the title is what
            # the pointer's rest adds
            compositor.ok("focus 1")
            compositor.ok("settle")
            compositor.ok("key super+n")
            compositor.ok("settle")
            compositor.ok("focus 2")
            compositor.ok("settle")
            compositor.ok("key super+n")
            compositor.ok("settle")
            time.sleep(0.3)

            frame = compositor.dump("-")
            if plate_left(frame) != plate_with(frame, 2):
                raise fx.ScenarioError("two minimized windows are not two cells")
            row = row_of(compositor)
            if len(row) != 2:
                raise fx.ScenarioError("the row has %d windows" % len(row))
            plate = plate_left(frame)
            cells = [cell_centre_at(plate, 0), cell_centre_at(plate, 1)]

            # A pointer that is not on a cell has nothing to say
            compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT // 3))
            compositor.ok("settle")
            time.sleep(0.2)
            if tip_run(compositor.dump("-")) is not None:
                raise fx.ScenarioError("a title with no pointer on a cell")

            widths = []
            for index in range(2):
                compositor.ok("pointer_motion %d %d" % cells[index])
                # The pointer has just landed: the delay has not run, and a
                # crossing of the row is not a popup
                if tip_run(compositor.dump("-")) is not None:
                    raise fx.ScenarioError(
                        "the title came the frame the pointer landed on cell %d"
                        % index)
                time.sleep(0.6)
                run = tip_run(compositor.dump("-"))
                if run is None:
                    raise fx.ScenarioError(
                        "no title over cell %d after the delay" % index)
                left, width = run
                centre = left + width // 2
                if abs(centre - cells[index][0]) > 2:
                    raise fx.ScenarioError(
                        "the title of cell %d is centred on %d, not %d"
                        % (index, centre, cells[index][0]))
                widths.append(width)

            # The titles are not the same length, and the picture is: a popup
            # that reads both the same is not reading the title
            longer = 0 if len(row[0][1]) > len(row[1][1]) else 1
            if widths[longer] <= widths[1 - longer] + 20:
                raise fx.ScenarioError(
                    "the popups are %s wide for titles of %d and %d characters"
                    % (widths, len(row[0][1]), len(row[1][1])))

            # A press anywhere is a new intent: the title goes, and the cells
            # stay, because the press was not on one
            compositor.ok("pointer_press %d %d left" % (WIDTH // 2, HEIGHT // 3))
            compositor.ok("settle")
            time.sleep(0.2)
            frame = compositor.dump("-")
            if tip_run(frame) is not None:
                raise fx.ScenarioError("the title stayed after a press elsewhere")
            if plate_left(frame) != plate_with(frame, 2):
                raise fx.ScenarioError("a press elsewhere took a cell away")

            # The row owns the title: a window that goes away takes its cell and
            # the title hanging from it, with the pointer still resting there
            compositor.ok("pointer_motion %d %d" % cells[1])
            time.sleep(0.6)
            if tip_run(compositor.dump("-")) is None:
                raise fx.ScenarioError("no title over cell 1 on a second rest")
            compositor.ok("signal_client %d TERM" % row[0][0])
            deadline = time.time() + 5
            while time.time() < deadline:
                if len(client_lines(compositor)) == 1:
                    break
                time.sleep(0.05)
            compositor.ok("settle")
            time.sleep(0.2)
            frame = compositor.dump("-")
            if len(client_lines(compositor)) != 1:
                raise fx.ScenarioError("the closed window is still in the state")
            if tip_run(frame) is not None:
                raise fx.ScenarioError("the title outlived the cell it hung from")
            if plate_left(frame) != plate_with(frame, 1):
                raise fx.ScenarioError("the cell of the closed window stayed")

            # The cell belongs to the workspace it was minimized on: another
            # workspace's bar has none, because a cell is a press that brings a
            # window back to the screen it is on — and a window that is not on
            # this screen is not brought back to it
            compositor.ok("key super+2")
            compositor.ok("settle")
            time.sleep(0.3)
            frame = compositor.dump("-")
            if plate_left(frame) != plate_with(frame, 0):
                raise fx.ScenarioError(
                    "another workspace's bar carries the cell: %d, not %d"
                    % (plate_left(frame), plate_with(frame, 0)))
            compositor.ok("key super+1")
            compositor.ok("settle")
            time.sleep(0.3)
            frame = compositor.dump("-")
            if plate_left(frame) != plate_with(frame, 1):
                raise fx.ScenarioError(
                    "the cell did not come back with its workspace: %d, not %d"
                    % (plate_left(frame), plate_with(frame, 1)))

            # The press on the cell is a new intent too: the title goes and the
            # window it named comes back. The row is one cell now, and the plate
            # is shorter, so the cell is where the new plate puts it
            cells = [cell_centre_at(plate_left(frame), 0)]
            compositor.ok("pointer_motion %d %d" % cells[0])
            time.sleep(0.6)
            if tip_run(compositor.dump("-")) is None:
                raise fx.ScenarioError("the title did not come back on a rest")
            compositor.ok("pointer_press %d %d left" % cells[0])
            compositor.ok("settle")
            time.sleep(0.3)
            frame = compositor.dump("-")
            if tip_run(frame) is not None:
                raise fx.ScenarioError("the title stayed after the press")
            if plate_left(frame) != plate_with(frame, 0):
                raise fx.ScenarioError(
                    "the last cell is still on the plate: %d, not %d"
                    % (plate_left(frame), plate_with(frame, 0)))
            if focused(compositor) != row[1][0]:
                raise fx.ScenarioError(
                    "the press brought back %d, not %d"
                    % (focused(compositor), row[1][0]))

            # Two workspaces with a minimized window each: the plate of the
            # one on the screen is the one that carries a cell, and each cell
            # brings back its own window. A list of the screen's windows would
            # put both on both bars, and a press on the wrong one would take a
            # window back to a workspace the person is not on
            compositor.ok("key super+2")
            compositor.ok("settle")
            compositor.spawn_client("%s --size 300x200 --color 00ff00"
                                    % CLIENT, control=True)
            compositor.ok("layout float")
            compositor.ok("settle")
            time.sleep(0.3)
            third = max(int(line.split()[1])
                        for line in client_lines(compositor))
            compositor.ok("focus %d" % third)
            compositor.ok("settle")
            compositor.ok("key super+n")
            compositor.ok("settle")
            time.sleep(0.3)
            frame = compositor.dump("-")
            if plate_left(frame) != plate_with(frame, 1):
                raise fx.ScenarioError(
                    "the window minimized on workspace 2 left no cell there: "
                    "%d, not %d" % (plate_left(frame), plate_with(frame, 1)))
            compositor.ok("key super+1")
            compositor.ok("settle")
            time.sleep(0.3)
            frame = compositor.dump("-")
            if plate_left(frame) != plate_with(frame, 0):
                raise fx.ScenarioError(
                    "workspace 1's bar carries workspace 2's cell: %d, not %d"
                    % (plate_left(frame), plate_with(frame, 0)))
            compositor.ok("key super+2")
            compositor.ok("settle")
            time.sleep(0.3)
            frame = compositor.dump("-")
            if plate_left(frame) != plate_with(frame, 1):
                raise fx.ScenarioError(
                    "the cell did not come back with its workspace: %d, not %d"
                    % (plate_left(frame), plate_with(frame, 1)))
            compositor.ok("pointer_press %d %d left"
                          % cell_centre(plate_left(frame)))
            compositor.ok("settle")
            time.sleep(0.3)
            if focused(compositor) != third:
                raise fx.ScenarioError(
                    "the cell of workspace 2 brought back %d, not %d"
                    % (focused(compositor), third))
    finally:
        for name, value in previous.items():
            if value is None:
                os.environ.pop(name, None)
            else:
                os.environ[name] = value
        shutil.rmtree(home, ignore_errors=True)

    print("minimize: a float goes into a cell of the infobar and comes back")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("minimize", main))
