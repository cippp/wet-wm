#!/usr/bin/env python3
"""`bar = <name>`: a plate at the edge the file names, an icon per name, and a
click that starts it.

The bar is the WM's own (see `src/bar.c`): a scene rect for the plate and one
`wlr_scene_buffer` per name, above the windows. The names are `.desktop` ids, so
this scenario puts a desktop entry and a picture in a data directory of its own
(`XDG_DATA_HOME`) instead of relying on what the machine has installed — the
entry's `Exec` is the fixture client, so a click is visible as a window.

Four edges, one run each: the plate is `icon_size` plus twice its padding thick,
the icon sits in the middle of the plate along the edge and one padding across
it. Plus a run with no `bar` line, where the same pixels are the background: no
line is no bar. The last run covers a full-screen window with the bar, and reads
the icon from that frame — the bar is over the windows — then presses the icon
and waits for the entry's `Exec`.

What it catches: the plate on the wrong edge or with the wrong thickness, an icon
placed from the wrong corner of the plate, the bar drawn under the windows, a
click that does not start the entry, a bar that appears with no line in the
file, a strip that answers over a fullscreen window (the plate comes out on the
window's own bottom row), and a plate that does not come back when that window
closes onto the one under it.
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
HOVER = 5
NAME = "wetbar"
SECOND = "wetbar2"
# A name whose entry has no `Icon`: the slot is drawn, not left empty
NO_PICTURE = "wetbar3"

PLATE = (29, 32, 33)
PICTURE = (0, 255, 0)
# The plate lifted a shade (`bar_slot_colour()`: 18% of the way to white)
SLOT = (70, 72, 73)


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
    """A data directory with one entry and one theme icon in it."""
    home = tempfile.mkdtemp(prefix="wet-bar-")
    apps = os.path.join(home, "applications")
    os.makedirs(apps)
    for name, size in ((NAME, "200x150"), (SECOND, "100x100")):
        with open(os.path.join(apps, name + ".desktop"), "w") as file:
            file.write("[Desktop Entry]\n"
                       "Type=Application\n"
                       "Name=Wet Bar\n"
                       "Exec=%s --size %s --color ff0000\n"
                       "Icon=%s\n" % (CLIENT, size, NAME))
    # No `Icon` line at all: the theme cannot answer, and the slot has to be
    # something a person can see and press
    with open(os.path.join(apps, NO_PICTURE + ".desktop"), "w") as file:
        file.write("[Desktop Entry]\n"
                   "Type=Application\n"
                   "Name=Wet Bar Three\n"
                   "Exec=%s --size 100x100 --color ff0000\n" % CLIENT)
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
    write_png(os.path.join(theme, "24x24", "apps", NAME + ".png"), PICTURE,
              ICON)
    return home


def config(edge, with_bar=True, animations=0, names=None, extra="",
           hover=0, grow=0, place=True):
    """A file for one run: names, and where the bar stands.

    `grow` is 0 unless a run is about the swell: the plate is read at pixels the
    rest icon leaves alone, and an icon that grows over its own padding is the
    pixel being read. `place` off is names with nowhere to be drawn, which is no
    bar at all.
    """
    text = ("animations = %d\n"
            "background = #000000\n"
            "gaps = 0\n"
            "border = 0\n"
            "titlebar = none\n"
            "smart_border = 0\n"
            "icon_theme = hicolor\n"
            "icon_size = %d\n" % (animations, ICON))
    if with_bar:
        text += "bar = %s\n" % " ".join(names if names else [NAME])
        if place:
            text += "bar_place = %s %d %d\n" % (edge or "bottom", hover, grow)
        text += extra
    return text


def centre(edge):
    """Where the middle of the one icon is, for an edge."""
    if edge == "bottom":
        return (WIDTH // 2, HEIGHT - THICKNESS + THICKNESS // 2)
    if edge == "top":
        return (WIDTH // 2, THICKNESS // 2)
    if edge == "left":
        return (THICKNESS // 2, HEIGHT // 2)
    return (WIDTH - THICKNESS + THICKNESS // 2, HEIGHT // 2)


def flat(edge):
    """A pixel of the plate that is not the icon: just inside the plate's start
    along the edge, in the middle across it. The plate is the icon plus the
    padding either side of it, so that is one pixel into a padding."""
    if edge in ("bottom", "top"):
        return (WIDTH // 2 - THICKNESS // 2 + 1, centre(edge)[1])
    return (centre(edge)[0], HEIGHT // 2 - THICKNESS // 2 + 1)


def rim(edge):
    """A pixel one device pixel inside the plate's outer edge: the padding
    between the plate's border and the icon, which a plate of exactly the icon's
    size does not have."""
    if edge == "bottom":
        return (WIDTH // 2, HEIGHT - THICKNESS + 1)
    if edge == "top":
        return (WIDTH // 2, THICKNESS - 2)
    if edge == "left":
        return (THICKNESS - 2, HEIGHT // 2)
    return (WIDTH - THICKNESS + 1, HEIGHT // 2)


def corner(edge):
    """Far along the edge from the plate: the screen's own corner, which a plate
    as long as the screen would cover."""
    if edge in ("bottom", "top"):
        return (4, centre(edge)[1])
    return (centre(edge)[0], 4)


def far_end(edge):
    """The other end of the edge, past the plate."""
    if edge in ("bottom", "top"):
        return (WIDTH - 5, centre(edge)[1])
    return (centre(edge)[0], HEIGHT - 5)


def run(edge, body, with_bar=True, animations=0, names=None, extra="",
        hover=0, grow=0, place=True):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(config(edge, with_bar, animations, names, extra, hover, grow,
                          place))
    os.environ["WET_CONFIG"] = path
    try:
        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
            body(compositor)
    finally:
        os.environ.pop("WET_CONFIG", None)
        shutil.rmtree(directory, ignore_errors=True)
    return 0


def edges(edge):
    def body(compositor):
        # The bar is out when the pointer is on its plate: nothing else brings it.
        # The padding and not the icon, because the icon under the pointer is
        # drawn bigger (`wave`) and the pixels below are the icons at rest
        compositor.ok("pointer_motion %d %d" % flat(edge))
        compositor.ok("settle")
        frame = compositor.dump("-")
        fx.check_pixel(frame, *centre(edge), "%s: the icon's place" % edge,
                       want=PICTURE)
        fx.check_pixel(frame, *flat(edge), "%s: the plate behind it" % edge,
                       want=PLATE)
        fx.check_pixel(frame, *rim(edge),
                       "%s: the plate is the icon plus its padding" % edge,
                       want=PLATE)
        fx.check_pixel(frame, *corner(edge),
                       "%s: and no longer than them" % edge, want=(0, 0, 0))
        fx.check_pixel(frame, *far_end(edge),
                       "%s: at either end" % edge, want=(0, 0, 0))
    return body


def no_bar(compositor):
    compositor.ok("pointer_motion %d %d" % centre("bottom"))
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"), "no bar line: no plate", want=(0, 0, 0))
    compositor.ok("pointer_press %d %d left" % centre("bottom"))
    compositor.ok("settle")
    if compositor.ok("focused")[0].strip() != "focused 0":
        raise fx.ScenarioError("a press with no bar started a program")


def over_a_window(compositor):
    # Nothing is over the bar and the pointer is nowhere near the edge: the bar
    # is out, which is what "hidden when a window lands on it" means — it is not
    # a bar that is always away until it is poked
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT // 2))
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"),
                   "with nothing over it the bar is out", want=PICTURE)
    # A window that covers the screen with the pointer away from the edge: the
    # bar is not out, and the window is what the pixels show
    compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                  % (CLIENT, WIDTH, HEIGHT))
    compositor.ok("wait_mapped 1")
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"),
                   "a window over a hidden bar is what is drawn",
                   want=(0, 0, 255))
    # The pointer in the strip at the edge brings it out, over the window: the
    # pointer wins over the window that landed on the plate
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT - 2))
    compositor.ok("settle")
    frame = compositor.dump("-")
    # The icon is the proof that the bar is over the window: it is only drawn on
    # the plate. The plate's own pixels are not read here — the pointer is on
    # the icon, so the wave has grown it over that padding
    fx.check_pixel(frame, *centre("bottom"),
                   "the bar is above a window that covers the screen",
                   want=PICTURE)
    # The click starts the entry, which maps a second window
    compositor.ok("pointer_press %d %d left" % centre("bottom"))
    compositor.wait_mapped(2)
    # And the pointer leaving puts it away again, with the window whole
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT // 2))
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"),
                   "the bar goes away when the pointer leaves", want=(0, 0, 255))


def plate_grows(compositor):
    """The plate is as long as the icons, and grows with the list.

    Two icons make the plate wider than one: the pixel at the first icon's left
    padding is plate in both runs, and the pixel a second icon further out is
    plate with two names and the background with one.
    """
    compositor.ok("pointer_motion %d %d" % centre("bottom"))
    compositor.ok("settle")
    frame = compositor.dump("-")
    start = WIDTH // 2 - (2 * ICON + ICON // 2) // 2 - PADDING
    fx.check_pixel(frame, start + 2, centre("bottom")[1],
                   "the plate starts a padding before the first icon",
                   want=PLATE)
    fx.check_pixel(frame, WIDTH // 2, centre("bottom")[1],
                   "the gap between two icons is plate",
                   want=PLATE)


def one_icon_plate(compositor):
    """The same pixels with one name: the plate stops at the icon."""
    compositor.ok("pointer_motion %d %d" % centre("bottom"))
    compositor.ok("settle")
    frame = compositor.dump("-")
    start = WIDTH // 2 - (2 * ICON + ICON // 2) // 2 - PADDING
    fx.check_pixel(frame, start + 2, centre("bottom")[1],
                   "with one name the plate stops at the icon", want=(0, 0, 0))


def slide(compositor):
    """`animations[bar]`: the plate leaves the edge, rather than disappearing.

    The clock is pinned, so the frames are named ones. A window covers the
    screen and the pointer is away, so the bar has somewhere to go: one frame
    into the slide most of it has left, and the row it held is the window
    again, while the last pixels of the plate are still on their way out.
    """
    compositor.ok("animation_clock 1000")
    compositor.ok("pointer_motion %d %d" % centre("bottom"))
    compositor.ok("settle")
    frame = compositor.dump("-")
    top = (WIDTH // 2, HEIGHT - THICKNESS + 2)
    fx.check_pixel(frame, *top, "the bar is out to begin with", want=PLATE)
    compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                  % (CLIENT, WIDTH, HEIGHT))
    compositor.ok("wait_mapped 1")
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT // 2))
    compositor.ok("settle")
    # The slide starts at clock 1000; at 1020 the ease-out cubic is 0.271 of
    # the way, which is 26 px of the 36 px plate: its top row is the window
    # and the last 10 px are still the plate
    compositor.ok("animation_clock 1020")
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *top, "a moment in, the plate has left its top row",
                   want=(0, 0, 255))
    fx.check_pixel(frame, flat("bottom")[0], HEIGHT - 2,
                   "and its last rows are still on their way out", want=PLATE)
    compositor.ok("animation_clock 1200")
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *top, "at the end the row is the window's",
                   want=(0, 0, 255))
    fx.check_pixel(frame, flat("bottom")[0], HEIGHT - 2,
                   "and the plate is gone", want=(0, 0, 255))


def summon_strip(compositor):
    """`bar_place = bottom 5`: the strip that summons a bar that is away.

    A window covers the screen, so the bar is away. The pointer five pixels from
    the edge sums it, and the pointer inside the place the plate would take —
    thirty pixels up, over the window — does not: the strip is its own number and
    not the plate plus a margin, which is two hundred pixels of a window's bottom
    edge that a click cannot reach on a bar with a full icon and its padding.
    """
    compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                  % (CLIENT, WIDTH, HEIGHT))
    compositor.ok("wait_mapped 1")
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT // 2))
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"),
                   "the bar starts away, under the window", want=(0, 0, 255))
    # Where the plate would be: the bottom of the window, and the reason a
    # `bar_hover` that grew the plate kept a web page's input box out of reach
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT - THICKNESS // 2))
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"),
                   "the plate's own height does not summon the bar",
                   want=(0, 0, 255))
    # ...and the strip does
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT - 3))
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"),
                   "the strip brings the bar out over the window",
                   want=PICTURE)
    # Past the strip, with the bar out: it goes away again, and a pointer this
    # near the plate is one more pixel of window
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT - THICKNESS - 3))
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"),
                   "past the plate's grace the bar goes away",
                   want=(0, 0, 255))
    # The edge beside the plate's length is not the strip: the plate is the bar,
    # and a strip as long as the edge answers there and then does not — the bar
    # comes out, the plate is not under the pointer, and it is out again, which
    # is a bar that jumps for as long as the pointer is held beside it
    # The plate is one icon plus its two paddings, so this is a strip's worth
    # outside it, still on the edge. No `settle`: a motion is a frame, and that
    # frame is the one the bar has to get right. A strip as long as the edge
    # answers here and then does not — the bar comes out on the frame the
    # motion asks for and is away on the next — so the frame after a motion is
    # the jump a person sees, and there is no after-the-fact state to read
    beside = WIDTH // 2 - THICKNESS
    for step in range(3):
        compositor.ok("pointer_motion %d %d" % (beside + step, HEIGHT - 3))
        frame = compositor.dump("-")
        fx.check_pixel(frame, *centre("bottom"),
                       "the strip is as long as the plate, not as the edge",
                       want=(0, 0, 255))
        fx.check_pixel(frame, beside + step, HEIGHT - 3,
                       "and the edge there is the window's", want=(0, 0, 255))
    # A fullscreen window has the screen: the same strip draws nothing over it,
    # because a plate out of a film's own edge is the compositor talking over
    # what the person asked for
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT - 3))
    compositor.ok("settle")
    fx.check_pixel(compositor.dump("-"), *centre("bottom"),
                   "the strip is the window's before fullscreen", want=PICTURE)
    compositor.ok("key super+shift+f")
    compositor.ok("settle")
    fx.check_pixel(compositor.dump("-"), *centre("bottom"),
                   "a fullscreen window has the strip too", want=(0, 0, 255))
    compositor.ok("key super+shift+f")
    compositor.ok("settle")
    fx.check_pixel(compositor.dump("-"), *centre("bottom"),
                   "and the strip answers again out of fullscreen",
                   want=PICTURE)
    # ...and the strip goes back to the window under the plate when the
    # fullscreen one closes: a plate that came back only over an empty screen
    # would be a plate that stays away for as long as the person works
    compositor.ok("spawn_client %s --size %dx%d --color 00ff00"
                  % (CLIENT, WIDTH, HEIGHT))
    compositor.ok("wait_mapped 2")
    compositor.ok("settle")
    compositor.ok("key super+shift+f")
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT // 2))
    compositor.ok("settle")
    fx.check_pixel(compositor.dump("-"), *centre("bottom"),
                   "the second window's fullscreen is the screen",
                   want=(0, 255, 0))
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT - 3))
    compositor.ok("settle")
    fx.check_pixel(compositor.dump("-"), *centre("bottom"),
                   "and its strip answers nothing either", want=(0, 255, 0))
    compositor.ok("signal_client 2 TERM")
    deadline = time.time() + 5
    while time.time() < deadline:
        compositor.ok("settle")
        if pixel(compositor.dump("-"), *centre("bottom")) == PICTURE:
            break
        time.sleep(0.05)
    fx.check_pixel(compositor.dump("-"), *centre("bottom"),
                   "the plate is back over the window under it", want=PICTURE)


def no_strip(compositor):
    """`bar_place = bottom 0`: the pointer summons nothing.

    The bar is still there — nothing covers it — and a window that lands on the
    plate pushes it away for good as far as the pointer is concerned: the plate
    is the bar, and the pointer at the very edge is the window's.
    """
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT // 2))
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"),
                   "with no strip the bar is out over nothing", want=PICTURE)
    compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                  % (CLIENT, WIDTH, HEIGHT))
    compositor.ok("wait_mapped 1")
    # The pointer has to be away for the bar to go: a pointer on the plate is
    # the one thing that keeps it out, and from there the edge is plate
    compositor.ok("settle")
    fx.check_pixel(compositor.dump("-"), *centre("bottom"),
                   "the window pushes the bar away", want=(0, 0, 255))
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT - 1))
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"),
                   "the edge is the window's when the strip is 0",
                   want=(0, 0, 255))


def swell_in_the_gap(compositor):
    """The swell follows the pointer along the plate, not the icon it is on.

    `bar_place = bottom 0 100`: an icon under the pointer is twice its rest, and
    the neighbours grow by how near the pointer is. With the pointer in the gap
    between two icons the plate's top row is still the icons' — an index would
    have the whole bar snap back on its way from one icon to the next, which is
    the jump this replaced.
    """
    names = [NAME, SECOND]
    first, second = icon_centre(0, len(names))[0], icon_centre(1, len(names))[0]
    # A row of the plate the resting icon leaves alone, and that the icons of a
    # gap-wide pointer still cover: the padding is three px and the swell from
    # half way between two icons is two
    row = HEIGHT - THICKNESS + 2
    rest = compositor.dump("-")
    fx.check_pixel(rest, first, row, "the icon at rest leaves its padding",
                   want=PLATE)
    # Half way between the two — the plate is centred, so that is the screen's
    # own middle — with no icon under the pointer and both of them near it
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, row + 4))
    compositor.ok("settle")
    frame = compositor.dump("-")
    for x, what in ((first, "the first"), (second, "the second")):
        fx.check_pixel(frame, x, row, "%s icon grows from the gap" % what,
                       want=PICTURE)
    # ...and the plate between them is still plate: the swell is around the
    # icons, not the plate rising
    fx.check_pixel(frame, WIDTH // 2, row, "the gap itself is plate",
                   want=PLATE)


def grows_up(compositor):
    """The swell grows out of the bar, not around the icon's middle.

    `bar_place = bottom 0 100`: the icon under the pointer is twice its rest, so
    48 px of picture in a 24 px slot. Anchored at the plate's edge it is 549 to
    597 — 21 px of it above the plate's top at 570, and the plate's own bottom
    rows still plate. Around its middle it would be 561 to 609: eight px above
    the plate, and picture where the plate's last rows are, the part below the
    screen being the part that is not drawn at all.
    """
    compositor.ok("pointer_motion %d %d" % centre("bottom"))
    compositor.ok("settle")
    frame = compositor.dump("-")
    above = HEIGHT - THICKNESS - 15
    fx.check_pixel(frame, WIDTH // 2, above,
                   "the grown icon reaches above the plate", want=PICTURE)
    fx.check_pixel(frame, WIDTH // 2, HEIGHT - 1,
                   "and it does not grow down over the plate's edge",
                   want=PLATE)


def pop(compositor):
    """The swell springs: the icon overshoots its size before it settles.

    `bar_place = bottom 0 200` and `animations[bar] = 200`: the pointer lands on
    the icon at t=6000 and at six tenths of the ramp the icon is 77 px tall
    where it settles at 72 — the curve goes past 1 and comes back, which is the
    pop. Read two rows above the settled top: picture at the peak, plate once
    the clock is past the ramp. An ease-out without the overshoot is 69 px
    there, so the row is plate and the pop is not there.

    The clock is pinned after the bar has come out, and the pointer is off the
    bar first: `settle` waits for the frames that are queued, not for the ones
    the ramps keep asking for, so a pointer moved with the clock already pinned
    starts its pop on the frame the new time arrives.
    """
    down = centre("bottom")[1]
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, down))
    compositor.ok("animation_clock 5000")
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT // 3))
    compositor.ok("animation_clock 6000")
    compositor.ok("settle")
    rest = HEIGHT - THICKNESS + PADDING
    grown = rest + ICON - ICON * 3
    row = grown - 2
    fx.check_pixel(compositor.dump("-"), WIDTH // 2, row,
                   "away from the bar the swell is nothing", want=(0, 0, 0))
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, down))
    compositor.ok("settle")
    compositor.ok("animation_clock %d" % (6000 + 120))
    compositor.ok("settle")
    mid = compositor.dump("-")
    fx.check_pixel(mid, WIDTH // 2, row,
                   "the icon springs past its size", want=PICTURE)
    compositor.ok("animation_clock 7000")
    compositor.ok("settle")
    end = compositor.dump("-")
    fx.check_pixel(end, WIDTH // 2, row,
                   "and settles back into it", want=(0, 0, 0))
    fx.check_pixel(end, WIDTH // 2, grown + 2,
                   "the settled icon is the swell's own size", want=PICTURE)


def five_icon_wave(compositor):
    """On a five-name bar the swell is one icon, not a zoom on all of them.

    `bar_place = bottom 0 100`, pointer on the middle of five: the icons are two
    icons apart, and the reach is one and a half, so the two beside the middle one
    are outside it — their padding row, one px above the resting icon, is plate.
    With a reach of three (the wide wave this used to be) they would be a third of
    the swell and that row would be picture.
    """
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, centre("bottom")[1]))
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, WIDTH // 2, HEIGHT - THICKNESS - 15,
                   "the icon under the pointer, out of the plate", want=PICTURE)
    row = HEIGHT - THICKNESS + 2
    for x in (WIDTH // 2 - ICON - 2 * PADDING, WIDTH // 2 + ICON + 2 * PADDING):
        fx.check_pixel(frame, x, row, "the icon one along stays at rest",
                       want=PLATE)


def focus_sweep(compositor):
    """`bar_focus_sweep`: a band of light crosses the plate when the focus moves.

    `bar_place = bottom 0 100` and `bar_focus_sweep = 200`, with the pointer in
    the summon strip so the bar is over the window: the focus goes to no window at
    t=3000, and at half of the sweep the band is a third of the plate long and in
    the middle of it — the plate's row above the icon is lit there and plate at
    its left end, and dark again once the clock is past the sweep. The light is
    a white at 30%, premultiplied, so the lit plate is the plate lifted towards
    white by that much and not white: the band is a light, and the colour it is
    drawn with is the same one a window's bar uses.
    """
    compositor.ok("spawn_client %s --size 300x200 --color 0000ff" % CLIENT)
    compositor.ok("wait_mapped 1")
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT - 2))
    compositor.ok("settle")
    row = HEIGHT - THICKNESS + 1
    fx.check_pixel(compositor.dump("-"), WIDTH // 2, row,
                   "the plate starts out dark", want=PLATE)
    compositor.ok("animation_clock 3000")
    compositor.ok("focus 0")
    compositor.ok("settle")
    compositor.ok("animation_clock %d" % (3000 + 100))
    compositor.ok("settle")
    frame = compositor.dump("-")
    lit = pixel(frame, WIDTH // 2, row)
    if lit == PLATE:
        raise fx.ScenarioError("the sweep left the plate dark at its middle: %s"
                               % (lit,))
    fx.check_pixel(frame, WIDTH // 2, row, "the band is white at 30%",
                   want=(int(0.7 * PLATE[0] + 0.3 * 255),
                         int(0.7 * PLATE[1] + 0.3 * 255),
                         int(0.7 * PLATE[2] + 0.3 * 255)))
    fx.check_pixel(frame, WIDTH // 2 - 12, row,
                   "and the band is a third of the plate, not the plate",
                   want=PLATE)
    compositor.ok("animation_clock 3300")
    compositor.ok("settle")
    fx.check_pixel(compositor.dump("-"), WIDTH // 2, row,
                   "and the plate is dark again when it is over", want=PLATE)


def plate_radius(compositor):
    """`radius`: the plate's corners are the windows', not square ones.

    A pixel just inside the plate's corner is the background with a radius and
    plate without one, and the middle of the same edge stays plate either way.
    """
    # The padding, not the icon: the wave draws the icon bigger, and the corner
    # is read at rest
    compositor.ok("pointer_motion %d %d" % flat("bottom"))
    compositor.ok("settle")
    frame = compositor.dump("-")
    left = WIDTH // 2 - THICKNESS // 2
    top = HEIGHT - THICKNESS
    fx.check_pixel(frame, left + 1, top + 1,
                   "the plate's corner is cut round", want=(0, 0, 0))
    fx.check_pixel(frame, left + 1, top + THICKNESS // 2,
                   "and its edge is plate", want=PLATE)


def icon_centre(index, count=2):
    """The middle of one icon in a bar of `count` names along the bottom."""
    used = count * ICON + (count - 1) * (ICON // 2)
    start = WIDTH // 2 - used // 2
    step = ICON + ICON // 2
    return (start + PADDING + ICON // 2 + index * step, centre("bottom")[1])


def wave(compositor):
    """`wave`: the icon under the pointer is bigger than the ones around it.

    The pointer is moved off the bar first, which is the rest state — the swell
    is read from the pointer's place along the plate, so the gap between two
    icons is not rest any more; then onto the first icon, and the column the
    icon covers is counted: 24 pixels of picture at rest, more with the swell,
    and the neighbour one along lifted by less. The exact numbers are the scale
    and the filter's business, and the ordering is the wave's.
    """
    names = [NAME, SECOND]
    first = icon_centre(0, len(names))[0]
    column = range(HEIGHT - THICKNESS - 20, HEIGHT)

    def picture_pixels(frame):
        return sum(1 for y in column if pixel(frame, first, y) == PICTURE)

    # Off the bar altogether, which is the rest state: with the pointer on the
    # plate every icon near it grows, in the gap between two as well
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT // 3))
    compositor.ok("settle")
    rest = picture_pixels(compositor.dump("-"))
    if rest != ICON:
        raise fx.ScenarioError("the icon at rest is %d px tall, not %d"
                               % (rest, ICON))

    compositor.ok("pointer_motion %d %d" % icon_centre(0, len(names)))
    compositor.ok("settle")
    grown = picture_pixels(compositor.dump("-"))
    if grown <= rest + 2:
        raise fx.ScenarioError("the icon under the pointer is %d px tall and %d"
                               " at rest: the wave did not lift it"
                               % (grown, rest))

    # ...and the neighbour, one along, is lifted less
    neighbour = icon_centre(1, len(names))[0]
    frame = compositor.dump("-")
    other = sum(1 for y in column if pixel(frame, neighbour, y) == PICTURE)
    if not rest <= other < grown:
        raise fx.ScenarioError("the neighbour is %d px tall, the one under the"
                               " pointer %d and the rest %d: the swell is not a"
                               " wave" % (other, grown, rest))


def float_over_the_bar(compositor):
    """A float that lands on the plate pushes it away, as a tiled window does.

    The window is small and in the middle of the screen, so its own box is the
    only reason the two meet: a bar that reads the frame's size without the
    window's place has it at the screen's corner and never sees the overlap.
    """
    compositor.ok("spawn_client %s --size 200x120 --color 0000ff" % CLIENT)
    compositor.ok("wait_mapped 1")
    compositor.ok("layout float")
    # Its bottom half covers the plate's strip, and the pointer is far from it
    compositor.ok("move 1 %d %d" % (WIDTH // 2 - 100, HEIGHT - 80))
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT // 4))
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"),
                   "a float on the bar pushes it away", want=(0, 0, 255))


def reload_keeps_the_bar(compositor):
    """`reload` with nothing else to draw: the bar stays where it already is.

    The slide is a frame's work and a reload that changes nothing on screen has
    no frame coming. The clock is pinned at the reload, so a bar that restarts
    its slide from zero is a bar that is not there yet, in the frame the dump
    makes.
    """
    compositor.ok("animation_clock 1000")
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT // 2))
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"),
                   "nothing over it: the bar is out", want=PICTURE)
    compositor.ok("reload")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"),
                   "after the reload the bar is still out", want=PICTURE)


def slot_without_a_picture(compositor):
    """A name with no `Icon` keeps its place as a square, not as a gap.

    The plate stays the same width — the slot is the icon's box — and the pixel
    the icon would cover is a shade lighter than the plate, which is what says
    "there is a program here whose picture is missing".
    """
    compositor.ok("pointer_motion %d %d" % centre("bottom"))
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *icon_centre(1), "a slot with no picture is drawn",
                   want=SLOT)
    fx.check_pixel(frame, *icon_centre(0), "the neighbour keeps its picture",
                   want=PICTURE)


def message_on_screen(frame, label):
    """The bar's own message: the plate is at the middle of the top edge, and the
    background is black, so a pixel that is not black up there is the message."""
    for x in range(WIDTH // 4, 3 * WIDTH // 4, 4):
        for y in range(4, 120, 4):
            if pixel(frame, x, y) != (0, 0, 0):
                return
    raise fx.ScenarioError("%s: no message on screen" % label)


def missing_name(compositor):
    """A name with no `.desktop` is dropped, and the rest of the bar is drawn.

    The plate is exactly the one a single name makes: the bad name leaves no
    slot, because there is no program behind it to press. What the person
    cannot learn from the bar is in the message, which is the point of it — the
    log line used to be all there was, with the whole bar gone.
    """
    compositor.ok("pointer_motion %d %d" % centre("bottom"))
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"),
                   "the name that has an entry keeps its icon", want=PICTURE)
    start = WIDTH // 2 - (2 * ICON + ICON // 2) // 2 - PADDING
    fx.check_pixel(frame, start + 2, centre("bottom")[1],
                   "the name with no entry leaves no slot", want=(0, 0, 0))
    message_on_screen(frame, "a dropped name")


def only_a_missing_name(compositor):
    """No usable name at all: no bar, and the message that says why."""
    compositor.ok("pointer_motion %d %d" % centre("bottom"))
    compositor.ok("settle")
    frame = compositor.dump("-")
    fx.check_pixel(frame, *centre("bottom"),
                   "with no usable name there is no plate", want=(0, 0, 0))
    message_on_screen(frame, "no usable name")


def main():
    home = data_home()
    previous = {name: os.environ.get(name)
                for name in ("XDG_DATA_HOME", "XDG_DATA_DIRS")}
    os.environ["XDG_DATA_HOME"] = home
    os.environ["XDG_DATA_DIRS"] = "/nonexistent"
    try:
        for edge in ("bottom", "top", "left", "right"):
            status = run(edge, edges(edge))
            if status != 0:
                return status
        status = run("bottom", no_bar, with_bar=False)
        if status != 0:
            return status
        status = run("bottom", over_a_window, hover=HOVER)
        if status != 0:
            return status
        status = run("bottom", plate_grows, names=[NAME, SECOND])
        if status != 0:
            return status
        status = run("bottom", one_icon_plate)
        if status != 0:
            return status
        # The bar's slide only: a window that faded in at the same time would
        # be what the pixels say under the departing plate
        status = run("bottom", slide, animations=0,
                     extra="animations[bar] = 200\n")
        if status != 0:
            return status
        status = run("bottom", summon_strip, hover=HOVER)
        if status != 0:
            return status
        status = run("bottom", no_strip)
        if status != 0:
            return status
        # Names with nowhere to be drawn: no bar at all, not a bar that is away
        status = run("bottom", no_bar, place=False)
        if status != 0:
            return status
        status = run("bottom", swell_in_the_gap, names=[NAME, SECOND],
                     grow=100)
        if status != 0:
            return status
        status = run("bottom", plate_radius, extra="radius = 8\n")
        if status != 0:
            return status
        status = run("bottom", float_over_the_bar)
        if status != 0:
            return status
        status = run("bottom", reload_keeps_the_bar, animations=200)
        if status != 0:
            return status
        status = run("bottom", slot_without_a_picture, names=[NAME, NO_PICTURE])
        if status != 0:
            return status
        status = run("bottom", wave, names=[NAME, SECOND], grow=60)
        if status != 0:
            return status
        status = run("bottom", focus_sweep, hover=HOVER,
                     extra="bar_focus_sweep = 200\n")
        if status != 0:
            return status
        status = run("bottom", five_icon_wave, grow=100,
                     names=[NAME, SECOND, NAME, SECOND, NAME])
        if status != 0:
            return status
        status = run("bottom", grows_up, grow=100)
        if status != 0:
            return status
        status = run("bottom", pop, grow=200, animations=200,
                     extra="animations[bar] = 200\n")
        if status != 0:
            return status
        # `missing` has no `.desktop` in the data home: the other name is what
        # the bar is, and the message says what went
        status = run("bottom", missing_name, names=[NAME, "missing"])
        if status != 0:
            return status
        status = run("bottom", only_a_missing_name, names=["missing"])
        if status != 0:
            return status
    finally:
        for name, value in previous.items():
            if value is None:
                os.environ.pop(name, None)
            else:
                os.environ[name] = value
        shutil.rmtree(home, ignore_errors=True)
    print("bar: a plate and an icon per name on every edge, above the windows, "
          "and a click starts the entry")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("bar", main))
