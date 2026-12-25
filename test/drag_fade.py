#!/usr/bin/env python3
"""The blurred backdrop of a dragged window goes away with the motion, and fades.

The blur under a window is a pass over its box, not triangles: while the box is
bent by the drag's mesh the pass cannot follow it, so it is painted away and the
sharp wallpaper shows through where the window bent out of its own box. On a
session that was bright green behind the window that was a green rim, and a cut
in the picture at the edge of a moving window is what the eye lands on.

`drag_fade = <ms>` is how long that takes, and the same number brings it back
when the drag ends and the window is its box again. `0`, the default, is the
picture changing on the frame the motion lands, which is what the drag did
before the line existed.

The clock is pinned, so the fade is a known progress on a named frame, not a
race: the window sits over a checkerboard, is drawn translucent, and the blur is
the only thing in its interior (a blurred checkerboard has a spread of 2, the
sharp one about 63). A half-way fade is a mix, so its spread is in between.

What it catches: a blur painted away at the press instead of at the motion (the
press frame is sharp, or a click's frame is), a fade that does not run (the
frame 100 ms in is already sharp with 200 ms asked for), a fade that never
finishes (sharp expected, the mix still there), a blur that does not come back
(the release's frames stay sharp), and a `0` that fades anyway.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_region_stats

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_X, WIN_Y, WIN_W, WIN_H = 200, 200, 300, 200

# Inside the window, clear of the border: with only the blur drawn there, the
# checkerboard becomes a smooth plate
REGION = (WIN_X + 30, WIN_Y + 30, WIN_W - 60, WIN_H - 60)

WALLPAPER = "set_wallpaper checker 16 #00ff00 #ffffff"

FADE = 200

CONFIG = """\
layout = float
placement = center
border = 0
titlebar = none
radius = 0
shadow = 0
blur = 3 5
blur_cache = 0
warp = 24
animations = 0
background = #00ff00
"""


# With `drag_blur_mesh = 1` the blur is drawn through the drag's mesh instead
# of being painted away: the box the window has now is still the source, but
# the picture of the blurred backdrop bends with the window. Read on the
# motion's frame of a 100 px drag from the top-left corner: the box is at
# WIN+100 and its top edge trails up to 24 px, so a square 8 px above the box
# near the top-right corner is inside the deformed window and outside its box.
MESH_BULGE = (WIN_X + 358, WIN_Y + 78, 8, 8)
# Inside the warp's bounding rectangle but outside the bent shape: the top
# edge trails up only near the bent corner, so the left part of the bounding
# rectangle is still sharp wallpaper. A blur drawn as a plain rectangle would
# cover it (mutation: unset the blur mesh -> this square blurs).
MESH_EMPTY = (WIN_X + 150, WIN_Y + 80, 4, 4)
MESH_OUTSIDE = (WIN_X + 390, WIN_Y + 70, 8, 8)


CONFIG_TILE = """\
layout = tile
gaps = 0
border = 0
titlebar = none
radius = 0
shadow = 0
blur = 3 5
blur_cache = 0
warp = 64
warp_smoothing = 1
animations = 0
background = #00ff00
mod = alt
drag_float_mod = super
"""

# A tile reorder drag (`mod` alone) lifts the window as a float for the length
# of the drag. The single tile starts at the whole screen, and 100 px in its box
# is at 100,100 (800x600); the top edge trails up 24 px, so the same square above
# its top edge is inside the bent shape and outside its box.
TILE_BULGE = (300, 75, 16, 8)
TILE_OUTSIDE = (300, 40, 16, 8)


def write_config(directory, fade, mesh=0, base=CONFIG):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(base + "drag_fade = %d\n" % fade)
        file.write("drag_blur_mesh = %d\n" % mesh)
    return path


def blurred(frame, what):
    check_region_stats(frame, REGION, what, std_max=[3, 3, 3],
                       range_max=[6, 6, 6])


def spread_between(frame, what, low, high):
    """How much the interior varies: a blurred checkerboard barely does, the
    sharp one does a lot, and a half faded one is a mix of the two."""
    stats = fx.region_stats(frame, REGION)
    # Red and blue: the checkerboard is green and white, so the green channel is
    # 255 on both squares and never varies, blurred or sharp
    for channel, name in ((0, "r"), (2, "b")):
        value = stats["std"][channel]
        if not low <= value <= high:
            raise fx.ScenarioError("%s: inside %s: std %s %.1f not in %d..%d"
                                   % (what, REGION, name, value, low, high))


def sharp(frame, what):
    spread_between(frame, what, 40, 255)


def half(frame, what):
    spread_between(frame, what, 10, 50)


class Drag:
    """A window over a checkerboard, and the clock the frames land on."""

    def __init__(self, compositor, client_args=""):
        self.compositor = compositor
        compositor.ok(WALLPAPER)
        compositor.ok("animation_clock 1000")
        compositor.ok("spawn_client %s --size %dx%d --color 10101080 %s"
                      % (CLIENT, WIN_W, WIN_H, client_args))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")
        compositor.ok("focus 1")
        self.x = WIN_X + 10
        self.y = WIN_Y + 10

    def clock(self, ms):
        self.compositor.ok("animation_clock %d" % ms)
        self.compositor.ok("settle")
        return self.compositor.dump("-")

    def press(self):
        self.compositor.ok("pointer_press %d %d left super" % (self.x, self.y))

    def move(self, dx, dy):
        self.compositor.ok("pointer_motion %d %d" % (self.x + dx, self.y + dy))

    def release(self):
        self.compositor.ok("pointer_release left")


def fades(compositor):
    drag = Drag(compositor)
    drag.clock(1000)
    blurred(compositor.dump("-"), "the window at rest has its blur")

    # The press makes the model and bends nothing: the picture is still the one
    # a window that is not being dragged has
    drag.press()
    blurred(drag.clock(1100), "a press with no motion keeps the blur")

    # 2 px is not a drag: the model bends a little and the blur stays, because
    # the rim it hides is a bend of whole pixels
    drag.move(2, 2)
    blurred(drag.clock(1200), "2 px of motion keeps the blur")

    # ...6 px is: past the threshold, and a window that has barely moved, so the
    # box the blur sits on is still the box the window was measured in. The fade
    # starts on the frame the motion lands, so that frame is still blurred
    drag.move(6, 6)
    blurred(drag.clock(1200), "the motion's own frame is still blurred")

    # Half of 200 ms in: the blurred backdrop is drawn at half alpha over the
    # sharp one, so the checkerboard is half a blur
    half(drag.clock(1300), "half way through the fade the blur is half there")

    # ...and the fade is over
    sharp(drag.clock(1400), "the fade is over and the backdrop is sharp")

    # Let go: the window goes back to being its box, and the blur comes back over
    # the same number, from the value it had
    drag.release()
    half(drag.clock(1500), "half way back the blur is half there again")
    blurred(drag.clock(1600), "the blur is back when the drag is over")


def protocol_blur(compositor):
    """A client that asks for the blur through ext-background-effect-v1 gets a
    node of the scene's own, under its surface, and not the window's blur: the
    drag has to paint that one away too, or the backdrop stays square under a
    window that is bending (seen with foot on the owner's panel)."""
    drag = Drag(compositor, "--blur-region 0,0,%d,%d" % (WIN_W, WIN_H))
    drag.clock(1000)
    blurred(compositor.dump("-"), "the window at rest has its protocol blur")

    # The clock is set before the motion, so the frame it lands on is the first
    # frame of the fade and not the last one
    drag.press()
    drag.clock(1200)
    drag.move(6, 6)
    blurred(drag.clock(1200), "the motion's own frame is still blurred")
    half(drag.clock(1300), "half way through the fade the protocol blur is "
                           "half there")
    sharp(drag.clock(1400), "the fade is over and the protocol blur is gone")

    drag.release()
    blurred(drag.clock(1600), "the protocol blur is back when the drag is over")


def mesh_blur(compositor):
    drag = Drag(compositor)
    drag.clock(1000)
    blurred(compositor.dump("-"), "the window at rest has its blur")

    drag.press()
    drag.clock(1200)
    drag.move(100, 100)
    frame = drag.clock(1200)
    # The window moved 100 px and is bent: the blur is not painted away, and
    # the square outside its box that the top edge bent into has the blurred
    # backdrop, deformed with it
    moved = (WIN_X + 100 + 30, WIN_Y + 100 + 30, WIN_W - 60, WIN_H - 60)
    blurred_region(frame, moved, "inside the moved window the blur stays")
    blurred_region(frame, MESH_BULGE,
                   "the bent corner outside the box has the deformed blur")
    # ...while a square in the warp's bounding rectangle but outside the bent
    # shape stays sharp: the deformed shape is the mesh, not a plain rectangle
    for region in (MESH_EMPTY, MESH_OUTSIDE):
        stats = fx.region_stats(frame, region)
        if stats["std"][0] < 40:
            raise fx.ScenarioError(
                "outside the bent window the backdrop is blurred: %s std r %.1f"
                % (region, stats["std"][0]))
    print("drag_fade: with drag_blur_mesh the blur bends with the drag; "
          "the corner outside the box is blurred (%s), and outside the bent "
          "shape the backdrop is sharp (%s and %s)"
          % (MESH_BULGE, MESH_EMPTY, MESH_OUTSIDE))


def blurred_region(frame, region, what):
    check_region_stats(frame, region, what, std_max=[3, 3, 3],
                       range_max=[6, 6, 6])


def mesh_tile(compositor):
    """The same mesh on a tile reorder drag: `mod` alone lifts the tile, and
    the blur under it must bend with the window there too, not be painted away
    or stay a rectangle outside the bent shape."""
    compositor.ok(WALLPAPER)
    compositor.ok("animation_clock 1000")
    compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("wait_mapped 1")
    compositor.ok("focus 1")
    compositor.ok("settle")
    compositor.ok("pointer_press 10 10 left alt")
    compositor.ok("pointer_motion 110 110")
    compositor.ok("animation_clock 1100")
    compositor.ok("settle")
    frame = compositor.dump("-")
    blurred_region(frame, (200, 200, 100, 100),
                   "inside the moved tile the blur stays")
    blurred_region(frame, TILE_BULGE,
                   "the bent top edge of the reordered tile has the blur")
    stats = fx.region_stats(frame, TILE_OUTSIDE)
    if stats["std"][0] < 40:
        raise fx.ScenarioError(
            "outside the bent tile the backdrop is blurred: %s std r %.1f"
            % (TILE_OUTSIDE, stats["std"][0]))
    compositor.ok("pointer_release left")
    compositor.ok("settle")


def no_fade(compositor):
    drag = Drag(compositor)
    drag.press()
    drag.clock(1100)
    drag.move(6, 6)
    sharp(drag.clock(1100), "with drag_fade = 0 the blur goes on the motion's "
                            "frame")


def main():
    directory = tempfile.mkdtemp()
    os.environ["WET_CONFIG"] = write_config(directory, FADE)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        fades(compositor)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        protocol_blur(compositor)

    os.environ["WET_CONFIG"] = write_config(directory, 0)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        no_fade(compositor)

    for renderer in ("gles2", "vulkan"):
        os.environ["WET_CONFIG"] = write_config(directory, 0, mesh=1)
        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                           renderer=renderer) as compositor:
            with open(compositor.log_path, errors="replace") as file:
                log = file.read()
            if "Loading WLR_RENDERER option: %s" % renderer not in log:
                print("drag_fade: skipped the %s mesh run, this compositor did "
                      "not open that renderer on this machine" % renderer)
                continue
            mesh_blur(compositor)

        os.environ["WET_CONFIG"] = write_config(directory, 0, mesh=1,
                                                base=CONFIG_TILE)
        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                           renderer=renderer) as compositor:
            with open(compositor.log_path, errors="replace") as file:
                log = file.read()
            if "Loading WLR_RENDERER option: %s" % renderer not in log:
                continue
            mesh_tile(compositor)

    print("drag_fade: the blur of a dragged window goes away with the motion, "
          "fades over the number asked for, and comes back; with "
          "drag_blur_mesh it bends with the drag instead, on a float and on "
          "a tile reorder")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("drag_fade", main))
