#!/usr/bin/env python3
"""The tile's arc: a window the layout moves on a spring, when tile_spring=1.

The eased slide has its own test (slide.py); this is the spring's half. The
clock is pinned, so the spring is stepped with the intervals the test feeds
it — one `animation_clock` step of 16 ms is one frame of the arc:

* one step after `key f` the window is between the tile it left and the box
  it floats to, and the `animate` probe still reports the slide running;
* stepped to the end it is on the float's box exactly, and the master fills
  the rest of the screen — the springs settle on the box they were given, to
  the pixel, with nothing drawn past it (no residue where the overshoot
  reached);
* with `animations = 0` and `animations[slide] = 0` the arc still runs: the
  spring's feel is its own, not the animation's duration;
* with `tile_spring = 0` the same toggle is the eased slide of slide.py:
  half way the window is where the eased curve puts it, so the option is the
  only difference.

The blur half: a translucent window over the checkerboard, blur on. The blur
node follows the box animation_apply() builds — the animated one — so while
the window is mid-flight the backdrop under it, between the box it floats to
and the box it is at, is still blurred (the checker's contrast is eaten
there). A blur computed from the final box would leave that strip sharp.
After the settle, everything outside the float's box and its sampling ring
is the pure checker again: no smear left where the arc was.
"""

import os
import re
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 300, 200
MASTER_W = 440
FLOAT_X = (WIDTH - WIN_W) // 2
FLOAT_Y = (HEIGHT - WIN_H) // 2

RED = (255, 0, 0)
BLUE = (0, 0, 255)
CHECKER_A = (204, 136, 68)
CHECKER_B = (34, 68, 119)
STEP = 16

CONFIG = """\
layout = tile
gaps = 0
border = 0
titlebar = none
placement = center
animations = 200
tile_spring = 1
"""

CONFIG_EASED = CONFIG.replace("tile_spring = 1", "tile_spring = 0")
CONFIG_NO_ANIM = CONFIG.replace("animations = 200",
                                "animations = 0\nanimations[slide] = 0")

CONFIG_BLUR = """\
layout = tile
gaps = 0
border = 0
titlebar = none
placement = center
animations = 200
tile_spring = 1
blur = 2 4
background = checker 4 cc8844 224477
"""

# Open and close with the fades off: the spring's half is the box moving, so the
# window that maps is whole on its first frame and the only movement is the one
# the layout gives the windows already on screen
CONFIG_OPEN = CONFIG + "animations[open] = 0\n"


def sliding(compositor):
    return [line for line in compositor.ok("animate")
            if line.startswith("sliding ")]


def check(frame, x, y, want, what, tol=8):
    got = pixel(frame, x, y)
    if any(abs(a - b) > tol for a, b in zip(got, want)):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def is_checker(frame, x, y, tol=6):
    got = pixel(frame, x, y)
    return (all(abs(a - b) <= tol for a, b in zip(got, CHECKER_A)) or
            all(abs(a - b) <= tol for a, b in zip(got, CHECKER_B)))


def blue_left_edge(frame):
    """The left edge of the blue window, wherever it is drawn: the leftmost
    blue pixel over the whole frame, from the raw PPM bytes. The search is
    pixel-aligned — a raw find also matches across two pixels' bytes (a
    green pixel's 00 ff 00 against a red one's ff 00 00 has a 00 00 ff in
    the middle), which is a blue that is not there."""
    w, h, px = frame["width"], frame["height"], frame["pixels"]
    best = None
    signature = b"\x00\x00\xff"
    for row in range(h):
        start = row * w * 3
        search = start
        end = start + w * 3
        while search < end:
            idx = px.find(signature, search, end)
            if idx < 0:
                break
            if (idx - start) % 3 == 0:
                x = (idx - start) // 3
                if best is None or x < best:
                    best = x
                break
            search = idx + 1
    return best


def checker_contrast(frame, x, y):
    """How much of the checker's own contrast is left between two adjacent
    cells: with 4 px cells under a radius-4 blur the backdrop is flattened
    (almost none left) and sharp it is the full 68-point green step."""
    a = pixel(frame, x, y)
    b = pixel(frame, x + 32, y)
    return abs(a[1] - b[1])


def measure_arc(compositor, start_ms):
    """Toggle the single tiled window to its float and return the left edge of
    every frame of the arc, plus the number of frames it took."""
    compositor.ok("key f")
    lefts = []
    for k in range(1, 400):
        compositor.ok("animation_clock %d" % (start_ms + k * STEP))
        compositor.dump("-")
        frame = compositor.dump("-")
        left = blue_left_edge(frame)
        if left is None:
            raise fx.ScenarioError("the window is not on screen at step %d"
                                   % (k,))
        lefts.append(left)
        if not sliding(compositor):
            break
    if sliding(compositor):
        raise fx.ScenarioError("the arc has not ended after %d frames: %r"
                               % (len(lefts), sliding(compositor)))
    return lefts, len(lefts)


def bounce_heights(lefts, final_left):
    """How far each trip past the float's left edge went, in order. A trip is
    one run of frames with the left edge past the final one; the gap between
    two trips is the window coming back to the target's other side."""
    heights = []
    peak = None
    for left in lefts:
        if left > final_left:
            if peak is None or left > peak:
                peak = left
        elif peak is not None:
            heights.append(peak - final_left)
            peak = None
    if peak is not None:
        heights.append(peak - final_left)
    return heights


def check_bounces(heights, want, what):
    if len(heights) != want:
        raise fx.ScenarioError("%s: %d bounces, not %d (heights %r)"
                               % (what, len(heights), want, heights))
    for previous, current in zip(heights, heights[1:]):
        if current >= previous:
            raise fx.ScenarioError(
                "%s: bounces do not get smaller: %r" % (what, heights))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        try:
            compositor.ok("animation_clock 0")
        except fx.ScenarioError as error:
            if "no animation pass" not in str(error) and \
                    "cannot" not in str(error):
                raise
            print("tile_spring: the renderer has no animation pass, the "
                  "arc is not checked")
            return 0

        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        compositor.ok("animation_clock %d" % 10000)
        compositor.ok("settle")

        # The arc: stepped in 16 ms frames, the window leaves the tile,
        # overshoots the box it floats to by a few pixels — the eased slide
        # never passes its target, so the overshoot is what says the arc is
        # the spring's — and settles on it exactly.
        #
        # What is visible mid-flight is the client's own buffer at the
        # animated corner (the client answers the new size a frame or two
        # later), so the left edge is measured wherever the blue is drawn.
        frame = compositor.dump("-")
        rest_left = blue_left_edge(frame)
        if rest_left is None:
            raise fx.ScenarioError("the master is not on screen at rest")
        compositor.ok("key f")
        lefts = []
        for k in range(1, 60):
            compositor.ok("animation_clock %d" % (10000 + k * STEP))
            # The springs step in the frame the clock's change renders, and
            # what they applied shows in the next one: the first dump advances
            # the arc, the second draws what it advanced to
            compositor.dump("-")
            frame = compositor.dump("-")
            if k == 1:
                # A client that has already answered the configure with the
                # smaller float's buffer must still fill the box the frame is
                # springing through: the content is drawn at the animated size,
                # not left at the top-left with the backdrop inside the frame.
                deadline = time.monotonic() + 2.0
                while True:
                    text = "\n".join(compositor.ok("scene_dump 2"))
                    surface = re.search(r"surface=(\d+)x(\d+)", text)
                    if surface and (int(surface.group(1)),
                                    int(surface.group(2))) == (WIN_W, WIN_H):
                        break
                    if time.monotonic() > deadline:
                        raise fx.ScenarioError(
                            "the client did not take the float's size in "
                            "the first step of the arc")
                    frame = compositor.dump("-")
                frame = compositor.dump("-")
                shown = re.search(r"shown=(\d+)x(\d+)", text)
                pos = re.search(r"client 2 at (-?\d+),(-?\d+)", text)
                if shown is None or pos is None:
                    raise fx.ScenarioError(
                        "the scene dump has no shown box: %r" % (text,))
                sw, sh = int(shown.group(1)), int(shown.group(2))
                bx, by = int(pos.group(1)), int(pos.group(2))
                check(frame, bx + sw - 6, by + sh - 6, BLUE,
                      "the content fills the animated box at its far corner")
            left = blue_left_edge(frame)
            if left is None:
                raise fx.ScenarioError("the floating window is not on screen "
                                       "at step %d" % (k,))
            lefts.append(left)
            if k == 1 and not (rest_left < left
                               < rest_left + (FLOAT_X - 50)):
                raise fx.ScenarioError("one step in, the window is not "
                                       "between the boxes: left edge %d "
                                       "(rest %d, lefts %r)"
                                       % (left, rest_left, lefts))
            if not sliding(compositor):
                break
        final_left = FLOAT_X + rest_left
        overshoot = max(lefts) - final_left
        expect = overshoot >= 2
        if not expect:
            raise fx.ScenarioError("the arc does not overshoot the box it "
                                   "floats to: max left %d, final %d"
                                   % (max(lefts), final_left))
        if sliding(compositor):
            raise fx.ScenarioError("the arc has not ended: %r"
                                   % (sliding(compositor),))
        frame = compositor.dump("-")
        if blue_left_edge(frame) != final_left:
            raise fx.ScenarioError("the arc does not settle on the box it "
                                   "was given: left %d, the box's %d"
                                   % (blue_left_edge(frame), final_left))
        # Nothing drawn where the overshoot reached: the master fills the
        # rest of the screen with no blue left past the float's box
        y = FLOAT_Y + WIN_H // 2
        check(frame, FLOAT_X + WIN_W - 5, y, BLUE,
              "the float on its box, to the pixel")
        check(frame, WIDTH - 20, y, RED,
              "the master filling the rest of the screen")
        check(frame, FLOAT_X + WIN_W + 8, y, RED,
              "no residue where the overshoot would have reached")

        # Retarget mid-arc: a second toggle while the arc is running is the
        # same movement with the velocity it had, stepped from the frame it
        # is on — not from the start of the arc, which would step the springs
        # by the whole elapsed time in one frame and throw the window. The
        # float goes back to the tile and is sent to the float again eight
        # frames in; the step after the retarget must be no bigger than the
        # steps before it. The clock is pinned, so the interval is exact.
        compositor.ok("animation_clock %d" % 20000)
        compositor.ok("settle")
        compositor.ok("key f")
        before = []
        for k in range(1, 9):
            compositor.ok("animation_clock %d" % (20000 + k * STEP))
            compositor.dump("-")
            frame = compositor.dump("-")
            before.append(blue_left_edge(frame))
        compositor.ok("key f")
        compositor.ok("animation_clock %d" % (20000 + 9 * STEP))
        compositor.dump("-")
        frame = compositor.dump("-")
        after = blue_left_edge(frame)
        if after is None:
            raise fx.ScenarioError("the retargeted window is not on screen")
        step_before = abs(before[-1] - before[-2])
        step_after = abs(after - before[-1])
        if step_after > max(step_before * 2, step_before + 8):
            raise fx.ScenarioError(
                "the retarget steps the springs by more than a frame: "
                "before %r, the step after %d is %d px (a %d px frame)"
                % (before, before[-1], step_after, step_before))
        for k in range(9, 60):
            compositor.ok("animation_clock %d" % (20000 + k * STEP))
            compositor.dump("-")
            if not sliding(compositor):
                break
        if sliding(compositor):
            raise fx.ScenarioError("the retargeted arc has not ended: %r"
                                   % (sliding(compositor),))
        frame = compositor.dump("-")
        if blue_left_edge(frame) != final_left:
            raise fx.ScenarioError("the retargeted arc does not end on the "
                                   "float's box: left %d, the box's %d"
                                   % (blue_left_edge(frame), final_left))


        # `tile_spring = 1` with every animation off (`animations = 0` and
        # `animations[slide] = 0`): the spring's feel is its own, so the arc
        # still runs when the fades and the eased slide are off. The window
        # is on the float box after the retarget; it goes back to the tile
        # and out again, and the out arc has the overshoot the spring has
        with open(path, "w") as file:
            file.write(CONFIG_NO_ANIM)
        compositor.ok("reload")
        compositor.ok("animation_clock %d" % 25000)
        compositor.ok("key f")
        for k in range(1, 60):
            compositor.ok("animation_clock %d" % (25000 + k * STEP))
            compositor.dump("-")
            if not sliding(compositor):
                break
        if sliding(compositor):
            raise fx.ScenarioError("the arc back to the tile has not ended: "
                                   "%r" % (sliding(compositor),))
        base = 25000 + k * STEP
        compositor.ok("key f")
        lefts = []
        for k in range(1, 60):
            compositor.ok("animation_clock %d" % (base + k * STEP))
            compositor.dump("-")
            frame = compositor.dump("-")
            lefts.append(blue_left_edge(frame))
            if not sliding(compositor):
                break
        if not sliding(compositor) and len(lefts) < 2:
            raise fx.ScenarioError(
                "the arc does not run with animations = 0: no arc")
        if sliding(compositor):
            raise fx.ScenarioError("the arc with animations = 0 has not "
                                   "ended: %r" % (sliding(compositor),))
        if max(lefts) - final_left < 2:
            raise fx.ScenarioError(
                "the arc with animations = 0 does not overshoot: max left "
                "%d, final %d" % (max(lefts), final_left))
        frame = compositor.dump("-")
        if blue_left_edge(frame) != final_left:
            raise fx.ScenarioError(
                "the arc with animations = 0 does not end on the float's "
                "box: left %d, the box's %d"
                % (blue_left_edge(frame), final_left))

        # `tile_spring = 0`: the same toggle is the eased slide, whose half
        # way is where the eased curve puts the window. The master is on the
        # float's box after the arc, so it goes back to the tile first
        with open(path, "w") as file:
            file.write(CONFIG_EASED)
        compositor.ok("reload")
        compositor.ok("settle")
        compositor.ok("key f")
        compositor.ok("settle")
        compositor.ok("key f")
        compositor.ok("animation_clock %d" % (30000 + 100))
        frame = compositor.dump("-")
        check(frame, FLOAT_X + 50, y, BLUE,
              "the eased slide half way, with tile_spring = 0")
        compositor.ok("animation_clock %d" % (30000 + 400))
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, FLOAT_X + WIN_W - 5, y, BLUE,
              "the eased slide ends on the box")

        # The blur half: a translucent window over the checkerboard, the blur
        # following the animated box. The two opaque windows go first: the
        # checker has to be visible for the contrast to mean anything
        with open(path, "w") as file:
            file.write(CONFIG_BLUR)
        compositor.ok("reload")
        compositor.ok("settle")
        compositor.ok("signal_client 1 TERM")
        compositor.ok("signal_client 2 TERM")
        compositor.ok("settle")
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff80"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 3")
        compositor.ok("animation_clock %d" % 40000)
        compositor.ok("settle")

        # At rest the window is tiled over the whole screen: blurred
        # everywhere. The toggle floats it to the centre; one step in, the
        # strip between the box it floats to and the box it is at is still
        # blurred backdrop under the window — the blur follows the animated
        # box, not the final one
        compositor.ok("key f")
        compositor.ok("animation_clock %d" % (40000 + STEP))
        compositor.dump("-")
        frame = compositor.dump("-")
        strip = checker_contrast(frame, 600, HEIGHT // 2)
        if strip > 15:
            raise fx.ScenarioError(
                "the backdrop under the mid-flight window is sharp "
                "(contrast %d): the blur is not on the animated box"
                % (strip,))

        # Settled: the float's box is blurred inside and the pure checker
        # outside — no smear left where the arc passed
        compositor.ok("animation_clock %d" % (40000 + 20 * 200))
        compositor.ok("settle")
        frame = compositor.dump("-")
        inside = checker_contrast(frame, FLOAT_X + 50, FLOAT_Y + WIN_H // 2)
        if inside > 15:
            raise fx.ScenarioError("the blur is not under the settled float "
                                   "(contrast %d)" % (inside,))
        for x, y2, what in ((10, HEIGHT // 2, "left of the float"),
                            (WIDTH - 10, HEIGHT // 2, "right of the float"),
                            (FLOAT_X + WIN_W // 2, 10, "above the float"),
                            (FLOAT_X + WIN_W // 2, HEIGHT - 10,
                             "below the float")):
            if not is_checker(frame, x, y2):
                raise fx.ScenarioError("the checker is not back %s: (%d, %d) "
                                       "is %r" % (what, x, y2,
                                                  pixel(frame, x, y2)))

    # Open and close of a tiled window: the new window is in its tile on the
    # frame it maps — it does not fly there from (0, 0) with its own buffer
    # size — while the window already on screen springs to the box the layout
    # gives it. Closing the new window gives the remaining one the whole screen
    # on the same spring.
    with open(path, "w") as file:
        file.write(CONFIG_OPEN)
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        compositor.ok("settle")
        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        if sliding(compositor):
            raise fx.ScenarioError("the first window slid into its tile: %r"
                                   % (sliding(compositor),))
        # The window's first buffer can land after the map: pump until the
        # tile has it, so a slow client under load is not read as a green pixel
        deadline = time.monotonic() + 5
        while True:
            compositor.ok("settle")
            frame = compositor.dump("-")
            if pixel(frame, WIDTH // 2, HEIGHT // 2) == RED:
                break
            if time.monotonic() > deadline:
                check(frame, WIDTH // 2, HEIGHT // 2, RED,
                      "the first window in its tile at once")
            time.sleep(0.02)

        compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        running = sliding(compositor)
        if len(running) != 1 or not running[0].startswith("sliding 1 "):
            raise fx.ScenarioError(
                "the new tiled window slid from the corner, or the existing "
                "one did not spring: %r" % (running,))
        # The client answers the configure with a buffer of the tile's size:
        # wait for it without moving the pinned clock, so the window already on
        # screen is still at the box it is leaving
        deadline = time.monotonic() + 2.0
        while time.monotonic() < deadline:
            frame = compositor.dump("-")
            if (abs(pixel(frame, MASTER_W - 40, HEIGHT // 2)[2] - 255) <= 8
                    and abs(pixel(frame, MASTER_W - 40, HEIGHT // 2)[0]) <= 8):
                break
            time.sleep(0.01)
        else:
            raise fx.ScenarioError("the new window is not in its tile: (%d, "
                                   "%d) is %r" % (MASTER_W - 40, HEIGHT // 2,
                                       pixel(compositor.dump("-"),
                                             MASTER_W - 40, HEIGHT // 2)))
        check(frame, MASTER_W - 40, HEIGHT // 2, BLUE,
              "the new window in its tile on the frame it maps")
        if blue_left_edge(frame) != 0:
            raise fx.ScenarioError("the new window's left edge is %d, not "
                                   "the master column's 0"
                                   % (blue_left_edge(frame),))
        compositor.ok("animation_clock 10000")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, MASTER_W + 20, HEIGHT // 2, RED,
              "the existing window in the stack after its spring")
        check(frame, MASTER_W // 2, HEIGHT // 2, BLUE,
              "the new window still in the master column")

        compositor.ok("signal_client 2 TERM")
        compositor.ok("settle")
        running = sliding(compositor)
        if len(running) != 1 or not running[0].startswith("sliding 1 "):
            raise fx.ScenarioError(
                "closing the new window did not spring the remaining one to "
                "the whole screen: %r" % (running,))
        compositor.ok("animation_clock 20000")
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, WIDTH // 2, HEIGHT // 2, RED,
              "the remaining window over the whole screen after the close")

    # More bounces and speed: a single window toggles from its full-screen
    # tile to its centered float. `tile_spring = 2` and `3` make that many
    # trips past the target, each smaller than the one before; `tile_spring_speed`
    # gives the same number of bounces in less time, not fewer bounces.
    def one_arc(compositor, config, base):
        with open(path, "w") as file:
            file.write(config)
        compositor.ok("reload")
        compositor.ok("settle")
        frame = compositor.dump("-")
        rest_left = blue_left_edge(frame)
        if rest_left is None:
            raise fx.ScenarioError("the window is not on screen at rest")
        final_left = FLOAT_X + rest_left
        lefts, frames = measure_arc(compositor, base)
        frame = compositor.dump("-")
        if blue_left_edge(frame) != final_left:
            raise fx.ScenarioError(
                "the arc does not end on the float's left edge: %d, want %d"
                % (blue_left_edge(frame), final_left))
        return bounce_heights(lefts, final_left), frames

    def back_to_tile(compositor, base):
        compositor.ok("key f")
        compositor.ok("animation_clock %d" % (base + 10000))
        compositor.ok("settle")
        if sliding(compositor):
            raise fx.ScenarioError("the way back to the tile did not end: %r"
                                   % (sliding(compositor),))

    with open(path, "w") as file:
        file.write(CONFIG.replace("tile_spring = 1", "tile_spring = 2"))
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        compositor.ok("settle")
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("animation_clock 10000")
        compositor.ok("settle")

        heights, _ = one_arc(compositor, CONFIG.replace(
            "tile_spring = 1", "tile_spring = 2"), 10000)
        check_bounces(heights, 2, "tile_spring = 2")
        back_to_tile(compositor, 20000)

        heights, _ = one_arc(compositor, CONFIG.replace(
            "tile_spring = 1", "tile_spring = 3"), 30000)
        check_bounces(heights, 3, "tile_spring = 3")
        back_to_tile(compositor, 40000)

        slow_heights, slow_frames = one_arc(compositor, CONFIG.replace(
            "tile_spring = 1",
            "tile_spring = 2\ntile_spring_speed = 0.5"), 50000)
        check_bounces(slow_heights, 2, "tile_spring_speed = 0.5")
        back_to_tile(compositor, 60000)

        fast_heights, fast_frames = one_arc(compositor, CONFIG.replace(
            "tile_spring = 1",
            "tile_spring = 2\ntile_spring_speed = 2.0"), 70000)
        check_bounces(fast_heights, 2, "tile_spring_speed = 2.0")
        if fast_frames * 2 >= slow_frames:
            raise fx.ScenarioError(
                "tile_spring_speed does not change the duration: 0.5 took "
                "%d frames, 2.0 took %d" % (slow_frames, fast_frames))

    print("tile_spring: the arc runs, settles on the box it was given, "
          "bounces get smaller, speed changes the clock and the blur "
          "follows the animated box")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("tile_spring", main))
