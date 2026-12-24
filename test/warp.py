#!/usr/bin/env python3
"""A dragged window wobbles: its own pixels trail behind its box, and settle.

`warp` puts a spring model on the window a move drags (the model is wlrain's,
`wlr/types/fx/warp.h`; the choreography is wet's, here). The window keeps going
where the pointer says, and the point the press took is left behind by the
distance the window has gone — up to `warp` px. The springs pull the rest of the
grid after it, which is the couple of frames of lag a window has when it is
thrown. `0`, the default, is no model at all: the window is the box it always
was.

The clock is pinned, so the frames are named ones and the wobble is the same at
any refresh rate. One float, dragged from its top-left corner to the right and
down:

* on the frame of the motion the patch is already deformed: blue pixels outside
  the window's box, on the trailing side (the corner the press took is 24 px the
  other way from where the window went);
* the next frames move that deformation on — the springs are still pulling — and
  the box of what is drawn changes from frame to frame;
* the release lets it settle: after enough frames the blue is exactly the
  window's box again, with nothing drawn outside it;
* the bar's title is a picture on a rect, and it stays on the plate while the
  plate bends: the title's ink is read against the frame's left end at rest and
  mid-drag, and it is the same distance in from it.

The mesh is drawn by both renderers, so the wobble runs twice: on GLES2 and on
Vulkan (skipped, with a line, where the compositor did not open Vulkan). `0` is
checked once — it is the compositor not making a model, which is the same
renderer or not.

What it catches: a model that is made but never drawn (the box is the box on the
motion's frame), a mesh that is drawn without the springs stepped (the window
never comes back to its box, or never leaves it on the release), and an effect
that is not off at `0`.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 300, 200

BLUE = (0, 0, 255)
AMPLITUDE = 24

BASE = """\
layout = float
placement = center
border = 0
titlebar = none
radius = 0
shadow = 0
background = #00ff00
animations = 0
"""

WOBBLY = BASE + "warp = %d\n" % AMPLITUDE
STILL = BASE + "warp = 0\n"
NO_MOVE = BASE + "warp = %d\nwarp_move_wobble = 0\n" % AMPLITUDE
# The wobble with a shadow. Its colour is black here, not the default blue: the
# window is blue, and the shadow has to be told apart from it
SHADOWED = (BASE.replace("shadow = 0", "shadow = 12")
            # A lone window in the float layout is the desktop, and the desktop
            # casts no shadow: the frame is asked for, and so is the shadow on a
            # tiled window (which is what `shadow_tiled` is for)
            .replace("layout = float", "layout = float\nsmart_border = 0\n"
                     "shadow_tiled = 1")
            .replace("background = #00ff00", "background = #00ff00\n"
                     "shadow_color = #000000\nshadow_focus_color = #000000")
            + "warp = %d\n" % AMPLITUDE)
# The wobble with the window's own frame and bar, which are rects drawn through
# the same model: they sit outside the model's box and are read through it
DECORATED = (BASE.replace("border = 0", "border = 6")
             .replace("titlebar = none", "titlebar = float")
             .replace("radius = 0", "radius = 8")
             # A decorated window, not the "smart" bare one a single window
             # would get: the bar and the ring are what this run is about
             + "titlebar_height = 24\nsmart_border = 0\nwarp = %d\n"
             % AMPLITUDE)


def blue_box(frame):
    """The box of the window's blue on a frame: (x, y, w, h) or None."""
    left, right, top, bottom = WIDTH, -1, HEIGHT, -1
    for y in range(HEIGHT):
        for x in range(WIDTH):
            if pixel(frame, x, y) != BLUE:
                continue
            left = min(left, x)
            right = max(right, x)
            top = min(top, y)
            bottom = max(bottom, y)
    if right < left or bottom < top:
        return None
    return left, top, right - left + 1, bottom - top + 1


def blue_top(frame, x):
    """The top row of the window's blue at one column: HEIGHT if none."""
    for y in range(HEIGHT):
        if pixel(frame, x, y) == BLUE:
            return y
    return HEIGHT


def drag(compositor, box):
    """The press on the top-left corner and the motion away from it."""
    compositor.ok("pointer_press %d %d left super"
                  % (box[0] + 10, box[1] + 10))
    compositor.ok("pointer_motion %d %d" % (box[0] + 110, box[1] + 110))
    compositor.ok("settle")


def grow(compositor, ms):
    """Advance the pinned clock and let the frames run."""
    compositor.ok("animation_clock %d" % ms)
    compositor.ok("settle")


def open_window(compositor, content_h=WIN_H):
    """The window's content box at rest. The size the client asks for is the
    frame's: a run with a bar gets a content `content_h` tall (the bar is
    above it), and one with `titlebar = none` gets the whole `WIN_H`."""
    compositor.ok("animation_clock 1000")
    compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("wait_mapped 1")
    compositor.ok("settle")
    compositor.ok("focus 1")
    # The box a window at rest draws: the whole of the content, since the
    # decorations are outside it
    box = blue_box(compositor.dump("-"))
    if box is None or box[2:] != (WIN_W, content_h):
        raise fx.ScenarioError("the float draws %r, not the %dx%d content it "
                               "asked for" % (box, WIN_W, content_h))
    return box


def wobbles(compositor):
    box = open_window(compositor)
    drag(compositor, box)
    # The pointer went 100 px right and down, and the window with it: where its
    # box is now, whatever the model is drawing
    moved = (box[0] + 100, box[1] + 100, WIN_W, WIN_H)

    frame = compositor.dump("-")
    drawn = blue_box(frame)
    if drawn is None:
        raise fx.ScenarioError("the dragged window is not drawn")
    print("warp: on the motion's frame the window's box is %r and its blue is "
          "%r" % (moved, drawn))
    if drawn[0] > moved[0] - AMPLITUDE // 2:
        raise fx.ScenarioError("nothing trails behind the window: its blue "
                               "starts at %d, the box at %d"
                               % (drawn[0], moved[0]))
    if drawn[1] > moved[1] - AMPLITUDE // 2:
        raise fx.ScenarioError("the top of the window does not trail: its blue "
                               "starts at %d, the box at %d"
                               % (drawn[1], moved[1]))
    # ...and it is deformed, not the box moved back by a fixed amount: the
    # point the pointer took is on the box, the far side is held behind it, so
    # the top edge slopes from the trailing corner to the far one
    near = blue_top(frame, moved[0] + 2)
    far = blue_top(frame, drawn[0] + drawn[2] - 4)
    if near < far + AMPLITUDE // 2:
        raise fx.ScenarioError(
            "the window is the box moved back, not deformed: its top edge is "
            "at %d near the pointer and %d at the far side" % (near, far))

    # Let go: the springs take the grid back to the box. The frames in between
    # are neither the box nor the shape the drag left. The model's tick is 15 ms
    # and the springs take a few of them to move a pixel, so the frame read
    # here is 80 ms in, not the first tick
    compositor.ok("pointer_release left")
    compositor.ok("settle")
    ms = 1080
    grow(compositor, ms)
    mid = blue_box(compositor.dump("-"))
    if mid is None:
        raise fx.ScenarioError("the window is not drawn after the release")
    if mid == moved:
        raise fx.ScenarioError("the window snapped to its box on the release "
                               "frame: the springs did not settle it")
    if mid == drawn:
        raise fx.ScenarioError("the release changed nothing: %r" % (mid,))

    # ...and on the frames after that it closes on the box, until the blue is
    # exactly it: the bar and the decorations are off, so the blue is the whole
    # of what the window draws, and 2 s is twice the springs' own settling time
    settled = mid
    for _ in range(100):
        ms += 50
        grow(compositor, ms)
        settled = blue_box(compositor.dump("-"))
        if settled == moved:
            break
    if settled is None:
        raise fx.ScenarioError("the window is not drawn once it settled")
    if settled != moved:
        raise fx.ScenarioError("the window settled at %r, not on its box %r"
                               % (settled, moved))
    # ...and nothing of the shape is left outside that box, on a screen that was
    # not repainted whole. `dump` full-damages the output, so it repairs whatever
    # a refresh left behind and can never see it: the second drag below is read
    # with `peek`, which reads the buffer the output committed and damages
    # nothing. What repaints the pixels the patch drew past the box is the damage
    # the refresh adds (where the patch was, as well as where it is) and the drop
    # (the box the patch covered), so one drag and one settle is the whole proof
    drag(compositor, settled)
    compositor.ok("pointer_release left")
    compositor.ok("settle")
    for _ in range(80):
        ms += 50
        grow(compositor, ms)
    peeked = os.path.join(tempfile.mkdtemp(), "peek.ppm")
    compositor.ok("peek - %s" % peeked)
    box2 = (settled[0] + 100, settled[1] + 100, WIN_W, WIN_H)
    left = outside(box2, fx.read_ppm(peeked))
    if left:
        raise fx.ScenarioError(
            "%d pixels outside the box of the second drag are not the "
            "backdrop: the damage left the shape behind" % left)

    print("warp: it trails at %r, was %r after the release, and settles at %r, "
          "with nothing left outside it" % (drawn, mid, settled))


def follows(compositor):
    """The window goes with the pointer from the first pixel.

    The point the press took used to stay where it was on the screen: the drag
    had to go `warp` px before the window moved at all (`resist.mkv`, 64 px).
    The grabbed point is moved to the pointer's place in the window now, so a
    drag shorter than `warp` moves the window too: the rest of the grid trails
    and the springs settle it in the box the pointer put it in.
    """
    box = open_window(compositor)
    compositor.ok("pointer_motion %d %d" % (box[0] + 10, box[1] + 10))
    compositor.ok("pointer_press %d %d left super" % (box[0] + 10, box[1] + 10))
    compositor.ok("pointer_motion %d %d" % (box[0] + 16, box[1] + 16))
    compositor.ok("settle")
    ms = 1000
    for _ in range(20):
        ms += 50
        grow(compositor, ms)
    held = blue_box(compositor.dump("-"))
    moved = (box[0] + 6, box[1] + 6, WIN_W, WIN_H)
    if held is None:
        raise fx.ScenarioError("the dragged window is not drawn")
    print("warp: dragged %d px, the warp is %d: the box is %r and the window "
          "draws %r while it is held" % (moved[0] - box[0], AMPLITUDE, moved,
                                         held))
    if held != moved:
        raise fx.ScenarioError(
            "the window did not go with the pointer: it is drawn at %r, the box "
            "is %r" % (held, moved))
    compositor.ok("pointer_release left")
    compositor.ok("settle")
    for _ in range(80):
        ms += 50
        grow(compositor, ms)
    settled = blue_box(compositor.dump("-"))
    if settled != moved:
        raise fx.ScenarioError("the window settled at %r, not on its box %r"
                               % (settled, moved))
    print("warp: a drag of %d px moves the window, which settles at %r"
          % (moved[0] - box[0], settled))


def outside(box, frame):
    """How many pixels outside `box` are not the backdrop: what a damage that
    missed the shape leaves behind."""
    count = 0
    for y in range(HEIGHT):
        for x in range(WIDTH):
            if box[0] <= x < box[0] + box[2] and box[1] <= y < box[1] + box[3]:
                continue
            if pixel(frame, x, y) != (0, 255, 0):
                count += 1
    return count


def bar_rows(frame, content):
    """How many rows of frame/bar the window draws above its content."""
    x = content[0] + content[2] // 2
    rows = 0
    y = content[1] - 1
    while y >= 0:
        px = pixel(frame, x, y)
        if px == (0, 255, 0) or px == BLUE:
            break
        rows += 1
        y -= 1
    return rows


def decorated(compositor):
    """The frame and the bar bend with the window, and stay bars.

    They are rects outside the model's own box: the bar above it, the ring around
    it. Read through the wrong part of the field, or clipped to the box, they come
    out as a line — which is what a drag of a decorated window did on a live
    session while the same drag headless was clean."""
    open_window(compositor, WIN_H - 24)
    # A decorated window is bigger than its content, so centring can push it off
    # the top of the output: put it somewhere with room for its bar
    compositor.ok("move 1 200 200")
    compositor.ok("settle")
    box = blue_box(compositor.dump("-"))
    if box is None:
        raise fx.ScenarioError("the window is not drawn")
    frame = compositor.dump("-")
    at_rest = bar_rows(frame, box)
    rest_area = plate_area(frame)
    print("warp: the decorated window draws %d rows above its content at rest"
          % at_rest)
    if at_rest < 4:
        raise fx.ScenarioError("the frame is not drawn at rest: %d rows" % at_rest)

    drag(compositor, box)
    box = blue_box(compositor.dump("-"))
    if box is None:
        raise fx.ScenarioError("the dragged window is not drawn")
    mid = bar_rows(compositor.dump("-"), box)
    # The rows above the content are not a measure mid-drag: the window's own
    # top edge is bent up past the bar, so the band the content leaves is
    # shorter. The area of the frame is: it is drawn through the mesh, and a
    # bar cut to a line is most of it gone — which is what a drag of a
    # decorated window did on a live session while the same drag headless was
    # clean
    mid_area = plate_area(compositor.dump("-"))
    print("warp: mid-drag it draws %d rows above its content and %d frame "
          "pixels, %d at rest" % (mid, mid_area, rest_area))
    if mid_area * 4 < rest_area * 3:
        raise fx.ScenarioError(
            "the bar is cut mid-drag: %d frame pixels, %d at rest"
            % (mid_area, rest_area))


def rebuilt(compositor):
    """The frame is rebuilt in the middle of the drag: the model survives it.

    `set_effects shadow 0` destroys the shadow's node while the model is still
    drawing, and `border`/`corner_radii` change the frame under it. The drag
    draws through the window's current nodes, so this is where a pointer kept
    from before the rebuild writes to freed memory — the shadow's node was the
    one that segfaulted a live session — and where a drop that does not hand the
    warp back leaves the frame deformed after the window is at rest."""
    box = open_window(compositor)
    drag(compositor, box)
    moved = (box[0] + 100, box[1] + 100, WIN_W, WIN_H)

    compositor.ok("set_effects shadow 0")
    compositor.ok("border 6")
    compositor.ok("corner_radii 12 12 12 12")
    compositor.ok("settle")
    # The drag is still running and the window is still being drawn: the ring is
    # a new node, on the same model
    compositor.ok("pointer_motion %d %d" % (box[0] + 160, box[1] + 140))
    compositor.ok("settle")

    # Let go and settle. The blue is the window's own pixels, so the box it
    # settles on is the same one the drag took it to — the ring is a colour of
    # its own and sits outside it
    compositor.ok("pointer_release left")
    compositor.ok("settle")
    ms = 1030
    settled = None
    for _ in range(100):
        ms += 50
        grow(compositor, ms)
        settled = blue_box(compositor.dump("-"))
        if settled is not None and settled[2:] == (WIN_W, WIN_H) \
                and settled[0] >= moved[0] + 50:
            break
    if settled is None:
        raise fx.ScenarioError("the window is not drawn once it settled")
    print("warp: after a rebuild mid-drag it settles at %r" % (settled,))
    if settled[2:] != (WIN_W, WIN_H):
        raise fx.ScenarioError("the window settled as %r, not the %dx%d box it "
                               "was dragged as" % (settled, WIN_W, WIN_H))

    # The compositor is still here and the drag is over: the warp is off the
    # window, so nothing is drawn where the deformation was
    frame = compositor.dump("-")
    box_after = blue_box(frame)
    if box_after != settled:
        raise fx.ScenarioError("the window moved on the frames after the "
                               "release: %r, then %r" % (settled, box_after))


def shadow(frame):
    """The box of the shadow on a frame: (x, y, w, h, count).

    The shadow is the only thing this run draws besides the window (border 0,
    no bar, no ring): every pixel that is neither the green background nor the
    window's blue is shadow, dimmed where its Gaussian thins out."""
    left, right, top, bottom, count = WIDTH, -1, HEIGHT, -1, 0
    for y in range(HEIGHT):
        for x in range(WIDTH):
            px = pixel(frame, x, y)
            if px == (0, 255, 0) or px == BLUE:
                continue
            left = min(left, x)
            right = max(right, x)
            top = min(top, y)
            bottom = max(bottom, y)
            count += 1
    if right < left or bottom < top:
        return None
    return left, top, right - left + 1, bottom - top + 1, count


def shadowed(compositor):
    """The shadow is cast by the shape the window is drawn as.

    It used to be painted away for the length of the wobble — a shader over its
    box cannot follow a window that has left it — which is what a shadow that
    disappears at the first frame of a drag looks like. It is drawn through the
    window's own mesh now, so it is still there mid-drag and it has moved with
    the window instead of staying under the box it left"""
    box = open_window(compositor)
    at_rest = shadow(compositor.dump("-"))
    if at_rest is None or at_rest[4] < 100:
        raise fx.ScenarioError("the window casts no shadow at rest: %r"
                               % (at_rest,))
    print("warp: at rest the shadow is %r over the %r box" % (at_rest, box))

    drag(compositor, box)
    drawn = blue_box(compositor.dump("-"))
    if drawn is None:
        raise fx.ScenarioError("the dragged window is not drawn")
    frame = compositor.dump("-")
    mid = shadow(frame)
    if mid is None or mid[4] < 100:
        raise fx.ScenarioError("the shadow is not drawn mid-drag: %r" % (mid,))
    print("warp: mid-drag the shadow is %r over the shape %r" % (mid, drawn))

    # The window went 100 px right and down, and the shadow with it: a shadow
    # left on the box the window used to have would still start near that box's
    # left edge, less the spread of its falloff
    if mid[0] < box[0] + 40:
        raise fx.ScenarioError(
            "the shadow stayed where the box was: it starts at %d, the box was "
            "at %d" % (mid[0], box[0]))
    if mid[0] > drawn[0]:
        raise fx.ScenarioError(
            "the shadow is inside the window: it starts at %d, the shape at %d"
            % (mid[0], drawn[0]))
    # ...and it bends with it: the shape trails up and left of its box, and a
    # shadow drawn as a rigid ring around that box would not reach as far
    if mid[1] > drawn[1]:
        raise fx.ScenarioError(
            "the shadow is a ring around the box, not the shape: it starts at "
            "%d, the shape at %d" % (mid[1], drawn[1]))


# A window whose content is not its toplevel's buffer. A client that draws its
# own decorations (Firefox) keeps the content in a subsurface and the toplevel's
# box is mostly the empty shadow it paints around it: the model is laid on the
# toplevel, so every other picture of the window's tree has to be read at its
# own place in it, the way the bar's title is.
SUBSURFACED = (BASE.replace("titlebar = none", "titlebar = float")
               .replace("border = 0", "border = 6")
               .replace("radius = 0", "radius = 8")
               + "titlebar_height = 24\nsmart_border = 0\nwarp = %d\n"
               % AMPLITUDE)

# The bar's title, which is a picture: the bar under it is a rect and the title
# is a scene buffer, and both are drawn through the model at their own place in
# it (wlr_scene_buffer_set_warp_at()). Read without that place, the title is the
# whole patch squeezed into its box: it stays where the box was while the bar
# bends away from under it, which is a title floating over a thin strip.
TITLED = (BASE.replace("titlebar = none", "titlebar = all")
          .replace("border = 0", "border = 6")
          .replace("radius = 0", "radius = 8")
          + "titlebar_height = 24\nsmart_border = 0\n"
            "titlebar_close_color = #c05050\n"
            "titlebar_max_color = #4f9d5a\n"
            "titlebar_minimize_color = #c0a050\n"
            "warp = %d\n" % AMPLITUDE)

PLATE = (0, 84, 120)
BUTTONS = ((192, 80, 80), (79, 157, 90), (192, 160, 80))


def bar_ink(frame, content):
    """The title's ink: (left, top, bottom, count), or None when the bar has
    none.

    The bar's plate is the focused frame's colour, and the text on it is white
    (a dark bar's ink, see titlebar_ink()): the bar's rows are read for the
    bright pixels in them, which is the letters and nothing of the frame. While
    the window is dragged the bar bends: its left end leans down into the top of
    the content and its right end lifts above where the bar was, so the rows read
    are the bar's and a little of the content's top on either side.
    """
    left, top, bottom, count = WIDTH, HEIGHT, -1, 0
    for y in range(max(content[1] - 40, 0), min(content[1] + 30, HEIGHT)):
        for x in range(WIDTH):
            if min(pixel(frame, x, y)) <= 120:
                continue
            left = min(left, x)
            top = min(top, y)
            bottom = max(bottom, y)
            count += 1
    if count == 0:
        return None
    return left, top, bottom, count


def plate_left(frame, content):
    """The frame's left end on a frame: the leftmost plate pixel in the bar's
    rows, which is the ring or the bar on whichever row it starts."""
    left = None
    for y in range(max(content[1] - 40, 0), min(content[1] + 30, HEIGHT)):
        for x in range(WIDTH):
            if pixel(frame, x, y) == PLATE:
                if left is None or x < left:
                    left = x
                break
    return left


def plate_area(frame):
    """How many frame pixels are on the frame: the ring, the bar and its
    buttons' plate. The frame is a mesh under the model while a window is
    dragged, and a mesh keeps its area: the pixels move with the window, they do
    not leave it. A bar cut to a line loses most of them."""
    count = 0
    for y in range(HEIGHT):
        for x in range(WIDTH):
            if pixel(frame, x, y) == PLATE:
                count += 1
    return count


def titled(compositor):
    """The bar's title bends with the bar it is written on.

    The bar is a rect and the title on it is a scene buffer, and both are read
    through the model at their own place in it (wlr_scene_buffer_set_warp_at()).
    The measure is the title's ink against the frame's left end and the rows
    it covers: the text starts a few pixels in from the plate at rest and stays
    there while the bar bends, and it leans with the bar — the ink is one band
    of rows at rest and spans more of them mid-drag, when the bar it is written
    on slopes. A title read as the whole patch, or not read at all, is left
    where the box was and the frame bends away from under it: it keeps its rows
    horizontal and its pixels end up off the plate."""
    # `titlebar = all` draws the bar above the box the client asked for, so
    # the content keeps the whole height
    open_window(compositor)
    compositor.ok("move 1 200 200")
    compositor.ok("settle")
    frame = compositor.dump("-")
    box = blue_box(frame)
    if box is None:
        raise fx.ScenarioError("the window is not drawn")
    at_rest = bar_ink(frame, box)
    plate = plate_left(frame, box)
    if at_rest is None or plate is None:
        raise fx.ScenarioError("the bar has no title on it at rest: %r, %r"
                               % (at_rest, plate))
    gap = at_rest[0] - plate
    rows = at_rest[2] - at_rest[1]
    print("warp: at rest the bar starts at %d and its title at %d, %d px in, "
          "%d rows of ink, %d ink pixels" % (plate, at_rest[0], gap, rows,
                                            at_rest[3]))
    if gap < 0:
        raise fx.ScenarioError("the title is off the bar's left end: %d, %d"
                               % (at_rest[0], plate))

    drag(compositor, box)
    frame = compositor.dump("-")
    box = blue_box(frame)
    if box is None:
        raise fx.ScenarioError("the dragged window is not drawn")
    mid = bar_ink(frame, box)
    plate = plate_left(frame, box)
    if mid is None:
        raise fx.ScenarioError("the title left the bar: nothing on the bar is "
                               "drawn above the window")
    print("warp: mid-drag the bar starts at %d and its title at %d, %d px in, "
          "%d rows of ink, %d ink pixels"
          % (plate, mid[0], mid[0] - plate, mid[2] - mid[1], mid[3]))
    if abs((mid[0] - plate) - gap) > 6:
        raise fx.ScenarioError(
            "the title did not go with the bar: %d px in from its left end, %d "
            "at rest" % (mid[0] - plate, gap))
    if mid[2] - mid[1] <= rows + 4:
        raise fx.ScenarioError(
            "the title did not lean with the bar: its ink covers %d rows, %d "
            "at rest" % (mid[2] - mid[1], rows))
    if mid[3] * 2 < at_rest[3]:
        raise fx.ScenarioError(
            "half of the title is missing mid-drag: %d ink pixels, %d at rest"
            % (mid[3], at_rest[3]))


def plate_bottom(frame, content, x):
    """The last row of the frame above the content, in one column: the bar's
    lower edge there."""
    for y in range(content[1] - 1, max(content[1] - 40, 0), -1):
        if pixel(frame, x, y) == PLATE:
            return y
    return None


def content_seam(frame, content):
    """Where the content's top edge meets the frame, column by column:
    (checked, misses). A miss is a column whose row above the content's own top
    is not the frame's plate."""
    checked = misses = 0
    left = content[0] + content[2] // 4
    right = content[0] + 3 * content[2] // 4
    for x in range(left, right):
        top = None
        for y in range(max(content[1] - 60, 0), HEIGHT):
            if pixel(frame, x, y) == BLUE:
                top = y
                break
        if top is None or top < 8:
            continue
        checked += 1
        if pixel(frame, x, top - 1) != PLATE:
            misses += 1
    return checked, misses


def subsurfaced(compositor):
    """The content bends with the frame when it is a subsurface of it.

    The window's own content is a subsurface here and its toplevel is
    transparent, which is how a client that draws its own decorations hands its
    picture to the compositor. The model is laid on the toplevel, so the
    subsurface has to be set on it too — at its own place, like the bar's title.
    Read as the toplevel alone, the content stayed in the box the drag started
    from while the frame and the bar bent away from it, which is a window whose
    picture slides out of its own decorations for the length of the drag.
    """
    compositor.ok("animation_clock 1000")
    compositor.ok("spawn_client %s --size %dx%d --color 00000000 "
                  "--subsurface %dx%d@0,0:%02x%02x%02x"
                  % (CLIENT, WIN_W, WIN_H, WIN_W, WIN_H, *BLUE))
    compositor.ok("wait_mapped 1")
    compositor.ok("settle")
    compositor.ok("focus 1")
    compositor.ok("move 1 200 200")
    compositor.ok("settle")

    frame = compositor.dump("-")
    box = blue_box(frame)
    if box is None:
        raise fx.ScenarioError("the window's content is not drawn")
    if box[2:] != (WIN_W, WIN_H):
        raise fx.ScenarioError("the subsurface draws %r, not the %dx%d it asked "
                               "for" % (box, WIN_W, WIN_H))
    # The gap is read in the column the press takes, which is the one the model
    # pulls the furthest: a gap read anywhere else — the far end of the bar, say
    # — is nearly the same whether the content bends or not
    column = box[0] + 10
    plate = plate_bottom(frame, box, column)
    if plate is None:
        raise fx.ScenarioError("no frame above the window's content")
    gap = box[1] - plate
    print("warp: at rest the bar ends %d px above the content" % gap)

    # The press is on the bar, not on the window's body: a body press moves the
    # window without a model (the body is the client's, and the drag is its)
    compositor.ok("pointer_press %d %d left" % (column, plate - 12))
    compositor.ok("pointer_motion %d %d" % (column + 100, plate + 88))
    compositor.ok("settle")
    frame = compositor.dump("-")
    drawn = blue_box(frame)
    if drawn is None:
        raise fx.ScenarioError("the dragged window's content is not drawn")
    # Mid-drag the window is skewed — its body trails the pointer — so the
    # content's top is not one row: the seam is read column by column, as
    # seam_misses() reads it. The row above the content's own top has to be the
    # frame's plate in every column; a content that did not bend with the frame
    # left the backdrop there
    checked, misses = content_seam(frame, drawn)
    print("warp: mid-drag the content's top meets the frame in %d of %d columns "
          "read, its content is drawn at %r" % (checked - misses, checked, drawn))
    if checked < 20:
        raise fx.ScenarioError("the content's top edge was not found mid-drag: %d "
                               "columns" % checked)
    if misses:
        raise fx.ScenarioError(
            "the content did not go with the frame: %d of %d columns have the "
            "backdrop right above the content" % (misses, checked))


def seam_misses(frame, content):
    """The columns whose row under the bar is the backdrop: (checked, misses).

    The content's top edge is the first blue row of a column, and the row above
    it belongs to the bar. A window that wobbles draws that row as the seam
    between two nodes, and a seam that falls between two pixel centres is a row
    nothing painted — which is the strip the owner saw under the bar."""
    checked = misses = 0
    left = content[0] + content[2] // 4
    right = content[0] + 3 * content[2] // 4
    for x in range(left, right):
        top = None
        for y in range(max(content[1] - 60, 0), HEIGHT):
            if pixel(frame, x, y) == BLUE:
                top = y
                break
        if top is None or top < 8:
            continue
        checked += 1
        if pixel(frame, x, top - 1) == (0, 255, 0):
            misses += 1
    return checked, misses


def seamed(compositor):
    """The row where the bar meets the window is a row of the frame.

    The bar is a rect above the window and the ring goes around both: two nodes
    that abut are two antialiased edges, and a wobble puts their shared edge
    between two pixel centres. With nothing behind the bar, the row the seam
    fell in was left unpainted and the backdrop showed through — the strip under
    the bar of a floating window on the owner's screen. The ring is a plate of
    its own colour under the bar now, so whichever row the seam lands in is a
    frame's row."""
    open_window(compositor, WIN_H - 24)
    compositor.ok("move 1 200 200")
    compositor.ok("settle")
    frame = compositor.dump("-")
    box = blue_box(frame)
    if box is None:
        raise fx.ScenarioError("the window is not drawn")

    frames = []
    grab = (box[0] + 40, box[1] + 12)
    compositor.ok("pointer_motion %d %d" % grab)
    compositor.ok("pointer_press %d %d left super" % grab)
    for step in range(1, 9):
        compositor.ok("pointer_motion %d %d"
                      % (grab[0] + 20 * step, grab[1] + 6 * step))
        compositor.ok("settle")
        frames.append(compositor.dump("-"))
    compositor.ok("pointer_release left")
    ms = 1000
    for _ in range(10):
        ms += 16
        grow(compositor, ms)
        frames.append(compositor.dump("-"))

    checked = misses = 0
    worst = None
    for index, frame in enumerate(frames):
        content = blue_box(frame)
        if content is None:
            continue
        seen, missed = seam_misses(frame, content)
        checked += seen
        misses += missed
        if missed and worst is None:
            worst = index
    print("warp: read %d columns over %d frames, %d of them had the backdrop "
          "under the bar" % (checked, len(frames), misses))
    if checked < 100:
        raise fx.ScenarioError("the frames were not read: %d columns" % checked)
    if misses:
        raise fx.ScenarioError(
            "the backdrop shows under the bar: %d columns (%d at the first "
            "such frame)" % (misses, worst))


# The owner's frame, on a window big enough for the crack to show: a 1 px ring,
# a 28 px bar and the rounded corners. The ring is one rect with the window's box
# cut out of it (the plate under the bar); the cut is a line the shader measures
# from an interpolated uv, and a mesh cell that straddled it put the cut where
# the field did not — a sliver of wallpaper along the seam, which is the light
# line the owner sees under the bar every time the window springs, a click
# included.
FRAMED = (BASE.replace("titlebar = none", "titlebar = float")
          .replace("border = 0", "border = 1")
          .replace("radius = 0", "radius = 8")
          + "titlebar_height = 28\nsmart_border = 0\nframe = geometry\n"
            "warp = %d\n" % AMPLITUDE)


# The same window with the owner's settings: `float_border = 0` is no ring at
# all, so nothing is drawn behind the bar and the two nodes that abut — the bar's
# rect and the window's buffer — have no plate to fall back on. That is the case
# the owner sees the strip in (TODO.md, section 1), and it is a different one
# from `FRAMED`: there the ring's plate covered the row, and the crack was inside
# the ring's own cut.
FRAMED_BARE = FRAMED + "float_border = 0\n"


def framed(compositor, label="framed"):
    """The seam under the bar is the frame, on every frame of a drag.

    Read column by column over the whole width of the window, on the frames of
    the drag and of the settle: a pixel of backdrop in the row above the
    content's first one is the crack, and a click alone (a press on the bar,
    which springs the model) is enough to open it on a big window."""
    compositor.ok("animation_clock 1000")
    compositor.ok("spawn_client %s --size 900x600 --color 0000ff" % CLIENT)
    compositor.ok("wait_mapped 1")
    compositor.ok("move 1 150 150")
    compositor.ok("settle")
    compositor.ok("focus 1")
    box = blue_box(compositor.dump("-"))
    if box is None:
        raise fx.ScenarioError("the window is not drawn")

    frames = []
    # The press alone: the model grabs the window's box and the springs pull it
    compositor.ok("pointer_motion %d %d" % (box[0] + 300, box[1] - 14))
    compositor.ok("pointer_press %d %d left super" % (box[0] + 300, box[1] - 14))
    compositor.ok("settle")
    frames.append(compositor.dump("-"))
    for step in range(1, 9):
        compositor.ok("pointer_motion %d %d"
                      % (box[0] + 300 + 18 * step, box[1] - 14 + 7 * step))
        compositor.ok("settle")
        frames.append(compositor.dump("-"))
    compositor.ok("pointer_release left")
    ms = 1000
    for _ in range(10):
        ms += 30
        grow(compositor, ms)
        frames.append(compositor.dump("-"))

    checked = misses = 0
    worst = None
    for index, frame in enumerate(frames):
        content = blue_box(frame)
        if content is None:
            continue
        left = content[0] + 12
        right = content[0] + content[2] - 12
        for x in range(left, right):
            top = None
            for y in range(max(content[1] - 60, 0), HEIGHT):
                if pixel(frame, x, y) == BLUE:
                    top = y
                    break
            if top is None or top < 8:
                continue
            # Mid-drag the body's left edge trails the bar's: the first blue row
            # of those columns is the body's edge with no bar over it, not the
            # seam. The seam is read where the bar is over the content.
            if all(pixel(frame, x, y) == (0, 255, 0)
                   for y in range(max(content[1] - 60, 0), top)):
                continue
            checked += 1
            if pixel(frame, x, top - 1) == (0, 255, 0):
                misses += 1
                if worst is None:
                    worst = (index, x, top - 1)
    print("warp: read %d columns over %d frames of the %s window, %d had "
          "the backdrop under the bar" % (checked, len(frames), label, misses))
    if checked < 2000:
        raise fx.ScenarioError("the frames were not read: %d columns" % checked)
    if misses:
        raise fx.ScenarioError(
            "the backdrop shows under the bar: %d columns (%r)"
            % (misses, worst))


def framed_bare(compositor):
    """The same seam with no ring behind the bar: the owner's `float_border = 0`.

    Two warped nodes with rounded corners abut here and nothing else is under
    them. Each one's shader measured the box edge to edge while the corner shape
    is measured on the box's pixel centres, so half a pixel at each edge fell
    outside the shape and was not drawn: a row of backdrop between the bar and
    the window, on every click. `corner_alpha()` holds the point at the edge
    instead (wlrain), and the row is the bar's.
    """
    framed(compositor, "bar-only")


def still(compositor):
    box = open_window(compositor)
    drag(compositor, box)
    moved = (box[0] + 100, box[1] + 100, WIN_W, WIN_H)
    drawn = blue_box(compositor.dump("-"))
    if drawn != moved:
        raise fx.ScenarioError("`warp = 0` drew %r for the %r box"
                               % (drawn, moved))
    grow(compositor, 1200)
    if blue_box(compositor.dump("-")) != moved:
        raise fx.ScenarioError("`warp = 0` moved the window on the next frame")


def move_off(compositor):
    box = open_window(compositor)
    drag(compositor, box)
    moved = (box[0] + 100, box[1] + 100, WIN_W, WIN_H)
    drawn = blue_box(compositor.dump("-"))
    if drawn != moved:
        raise fx.ScenarioError("`warp_move_wobble = 0` drew %r for the %r box"
                               % (drawn, moved))
    grow(compositor, 1200)
    if blue_box(compositor.dump("-")) != moved:
        raise fx.ScenarioError("`warp_move_wobble = 0` moved the window on the "
                               "next frame")


def destroyed(compositor):
    """A node on the list is destroyed in the middle of the drag.

    Closing a popup frees its buffer, and that buffer was on the list the last
    frame read: a list that keeps the pointer writes to freed memory on the next
    frame, which is what a resize did to a live session (`wet` died on a
    SIGSEGV in `warp_collect_rects`). The node goes, the drag goes on, and the
    window settles on the box it was dragged to.
    """
    compositor.ok("animation_clock 1000")
    compositor.ok("spawn_client %s --size %dx%d --color 0000ff --popup-toggle"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("wait_mapped 1")
    compositor.ok("settle")
    compositor.ok("focus 1")
    box = blue_box(compositor.dump("-"))
    if box is None:
        raise fx.ScenarioError("the window is not drawn")

    # The press is on the bar, which is where the model starts
    compositor.ok("pointer_press %d %d left" % (box[0] + 40, box[1] - 12))
    compositor.ok("pointer_motion %d %d" % (box[0] + 140, box[1] + 88))
    compositor.ok("settle")
    # The popup goes while the model is drawing, and the drag goes on
    compositor.ok("signal_client 1 USR1")
    compositor.ok("settle")
    compositor.ok("pointer_motion %d %d" % (box[0] + 200, box[1] + 128))
    compositor.ok("settle")
    if blue_box(compositor.dump("-")) is None:
        raise fx.ScenarioError("the window is not drawn after the node went")
    compositor.ok("pointer_release left")
    compositor.ok("settle")

    ms = 1030
    settled = None
    for _ in range(100):
        ms += 50
        grow(compositor, ms)
        settled = blue_box(compositor.dump("-"))
        if settled is not None and settled[2:] == (WIN_W, WIN_H - 24) \
                and settled[0] >= box[0] + 150:
            break
    if settled is None or settled[2:] != (WIN_W, WIN_H - 24):
        raise fx.ScenarioError("the window did not settle on its box: %r"
                               % (settled,))
    print("warp: after a node went mid-drag it settles at %r" % (settled,))


def run(extra, body, renderer=None):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(extra)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer=renderer) as compositor:
        if renderer is not None:
            with open(compositor.log_path, errors="replace") as file:
                log = file.read()
            if "Loading WLR_RENDERER option: %s" % renderer not in log:
                print("warp: skipped the %s run, this compositor did not open "
                      "that renderer on this machine" % renderer)
                return 0
        body(compositor)
    return 0


def main():
    if run(WOBBLY, wobbles) != 0:
        return 1
    if run(WOBBLY, wobbles, renderer="vulkan") != 0:
        return 1
    if run(WOBBLY, follows) != 0:
        return 1
    if run(DECORATED, decorated) != 0:
        return 1
    if run(SHADOWED, shadowed) != 0:
        return 1
    if run(SHADOWED, shadowed, renderer="vulkan") != 0:
        return 1
    if run(TITLED, titled) != 0:
        return 1
    if run(SUBSURFACED, subsurfaced) != 0:
        return 1
    if run(DECORATED, seamed) != 0:
        return 1
    if run(FRAMED, framed) != 0:
        return 1
    if run(FRAMED_BARE, framed_bare) != 0:
        return 1
    if run(FRAMED_BARE, framed_bare, renderer="vulkan") != 0:
        return 1
    if run(SHADOWED, rebuilt) != 0:
        return 1
    if run(DECORATED, destroyed) != 0:
        return 1
    if run(STILL, still) != 0:
        return 1
    if run(NO_MOVE, move_off) != 0:
        return 1
    print("warp: a dragged window trails behind its box and settles, and 0 is "
          "the box it always was")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("warp", main))
