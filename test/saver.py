#!/usr/bin/env python3
"""wet-saver: a lock that is a picture — a veil, the session blurred under it,
and rain on top.

This is the one client of the lock this project ships, and what a scenario can
see is three things at once, because each of them is a different mechanism:

1. **The veil is translucent.** The window under the lock is green and the frame
   is the same green, dimmed — not the green and not black. A lock that painted
   an opaque colour would be a lock that hides the session; this one shows it,
   which is what makes the blur worth asking for.
2. **The rain moves.** Two captures a few hundred milliseconds apart differ, in
   thousands of pixels and not in all of them: the drops are drawn on the
   client's own surface, paced by `wl_surface_frame`, and a still picture is a
   client that stopped committing.
3. **The blur is the compositor's.** The same lock over a black-and-white
   checker: with `--no-blur` the checker's edges are sharp under the veil, and
   with the blur region the row has no edge left in it and a much narrower range.
   The veil and the rain are the client's, the blur is not.

And underneath, the two promises the lock already keeps, which the picture must
not lose: a key is refused, a window that maps while the veil is up stays under
it, and `--unlock-after` gives the session back with its focus.

Mutations caught: the veil's alpha dropped to nothing (part 1 is the green
window), the frame callback asked for *after* the commit instead of before (the
first frame is up, the rain never moves, part 2), the rain not drawn (part 2),
the blur region never set on the surface (part 3, the sharp edges), and the
unlock not keeping the compositor's black from the dead-locker path (the last
part reads the session's colour again).
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])
SAVER = os.path.abspath(sys.argv[3])

WIDTH, HEIGHT = 800, 600

GREEN = (0, 255, 0)
BLACK = (0, 0, 0)

CONFIG = """\
bind alt+return = spawn true
layout = tile
gaps = 0
out_gaps = 0
border = 0
titlebar = none
shadow = 0
radius = 0
animations = 0
blur = 3 5
background = #000000
"""

# The frame under the veil is green with 55% of black over it: 255 * 0.45 is 115,
# and the rounding of a premultiplied buffer is allowed a unit either way
VEILED = (0, 115, 0)
VEIL_SLACK = 2
PROBE = (400, 300)


def write_config(lines):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(lines)
    os.environ["WET_CONFIG"] = path
    return path


def color(compositor, probe=PROBE):
    return pixel(compositor.dump("-"), *probe)


def wait_until(compositor, what, predicate, timeout=10):
    """A frame that passes a test, polled: a lock surface gets its size and its
    first buffer a frame or two after the lock is granted."""
    deadline = time.monotonic() + timeout
    image = compositor.dump("-")
    while time.monotonic() < deadline and not predicate(image):
        time.sleep(0.02)
        image = compositor.dump("-")
    if not predicate(image):
        raise fx.ScenarioError("%s: the frame never got there" % what)
    return image


def logged(compositor, line, what):
    deadline = time.monotonic() + 10
    with open(compositor.log_path, errors="replace") as file:
        text = file.read()
    while time.monotonic() < deadline and line not in text:
        time.sleep(0.02)
        with open(compositor.log_path, errors="replace") as file:
            text = file.read()
    if line not in text:
        raise fx.ScenarioError("%s: no %r in the log" % (what, line))


def state_lines(compositor):
    with open(os.path.join(compositor.runtime, "wet", "state")) as file:
        return file.read().splitlines()


def windows(compositor):
    return sorted(line.strip().replace(" focused ", " ").replace(
        " unfocused ", " ") for line in state_lines(compositor)
        if line.startswith("client "))


def focused(compositor):
    return [line for line in state_lines(compositor)
            if line.startswith("client ") and " focused " in line]


def refused(compositor, command):
    try:
        compositor.ok(command)
    except fx.ScenarioError as error:
        if "locked" not in str(error):
            raise
        return
    raise fx.ScenarioError("%s was not refused by the saver's lock" % command)


def start(compositor):
    compositor.spawn_client("%s --size 400x300 --color 00ff00" % CLIENT)
    compositor.ok("wait_mapped 1")
    compositor.ok("settle")


def saver(compositor, *args):
    compositor.ok("spawn_client %s %s" % (SAVER, " ".join(args)))
    logged(compositor, "wet-saver: locked", "the saver took the lock")
    logged(compositor, "wet-saver: surface", "the saver's surface")


def row(image, y):
    """One row of the capture, as the red channel: the checker is black and
    white, so one channel is the whole picture."""
    width = image["width"]
    offset = y * width * 3
    return [image["pixels"][offset + x * 3] for x in range(width)]


def edges(values, threshold=8):
    """How many places the row steps: a sharp checker has one per cell, a blurred
    one has none."""
    return sum(1 for i in range(1, len(values))
               if abs(values[i] - values[i - 1]) > threshold)


def main():
    # 1. The veil is translucent: the window is under it, dimmed and visible
    write_config(CONFIG)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock 0")
        start(compositor)
        if color(compositor) != GREEN:
            raise fx.ScenarioError("the window before the saver: %r"
                                   % (color(compositor),))

        # No rain for this part: one pixel is the veil's answer and not a drop's
        saver(compositor, "--drops 0 --unlock-after 2500")
        wait_until(compositor, "the veil",
                   lambda image: pixel(image, *PROBE) != GREEN)

        got = color(compositor)
        if got == BLACK:
            raise fx.ScenarioError("the veil is opaque: the session is gone")
        if (abs(got[0] - VEILED[0]) > VEIL_SLACK
                or abs(got[1] - VEILED[1]) > VEIL_SLACK
                or abs(got[2] - VEILED[2]) > VEIL_SLACK):
            raise fx.ScenarioError("the veil: %r, not %r over the window"
                                   % (got, VEILED))

        # 2. Under the veil the lock is still a lock: the key is refused and a
        # window that maps is under it, which is a pixel that does not change
        refused(compositor, "key alt+return")
        compositor.spawn_client("%s --size 200x150 --color 0000ff" % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        # ...and what the veil shows is the session as it is under it: the two
        # windows tiled, the blue one where the green one was, dimmed and not the
        # blue the client painted
        for _ in range(6):
            got = color(compositor)
            if got == (0, 0, 255) or got == BLACK or got[2] > 140:
                raise fx.ScenarioError("a window mapped over the veil: %r"
                                       % (got,))
            time.sleep(0.05)

        # 3. The unlock gives the session back, and gives the focus back
        wait_until(compositor, "the session after the unlock",
                   lambda image: max(pixel(image, *PROBE)) > 200)
        if not focused(compositor):
            raise fx.ScenarioError("the unlock left no window with the keyboard")
        compositor.ok("settle")

        # 4. The rain: the same lock, drops on, and two captures that differ
        saver(compositor, "--drops 300 --unlock-after 3000")
        wait_until(compositor, "the rain's veil",
                   lambda image: pixel(image, *PROBE) != GREEN)
        first = compositor.dump("-")
        time.sleep(0.3)
        second = compositor.dump("-")
        if first["pixels"] == second["pixels"]:
            raise fx.ScenarioError("the rain did not move: the surface stopped "
                                   "committing")
        changed = sum(1 for i in range(0, len(first["pixels"]), 3)
                      if first["pixels"][i] != second["pixels"][i])
        total = first["width"] * first["height"]
        if changed < 500:
            raise fx.ScenarioError("the rain moved %d pixels of %d: a picture "
                                   "and not rain" % (changed, total))
        if changed > total // 4:
            raise fx.ScenarioError("the rain changed %d pixels of %d: the whole "
                                   "screen, not drops" % (changed, total))
        # The drops are on the veil and not under it: a drop is lighter than the
        # veil it falls on
        pixels = second["pixels"]
        brightest = max(pixels[i] + pixels[i + 1] + pixels[i + 2]
                        for i in range(0, len(pixels), 3))
        veil = sum(VEILED)
        if brightest < veil * 2:
            raise fx.ScenarioError("the drops are not over the veil: the "
                                   "brightest pixel is %d, the veil %d"
                                   % (brightest, veil))

    # 5. The blur: a checker with sharp edges under the veil, and none at all
    # when the surface asks for the effect
    def checker(flag):
        write_config("background = checker 40 #000000 #ffffff\n"
                     "blur = 3 5\nanimations = 0\n")
        with fx.Compositor(EXE, 400, 300, args=["--test"]) as compositor:
            compositor.ok("animation_clock 0")
            compositor.ok("settle")
            saver(compositor, "--drops 0 --unlock-after 2500 " + flag)
            image = wait_until(compositor, "the checker under the veil",
                               lambda image: max(image["pixels"]) > 60)
            return row(image, 150)

    sharp = checker("--no-blur")
    soft = checker("")
    if edges(sharp) < 5:
        raise fx.ScenarioError("the checker is not sharp without the blur: %d "
                               "edges" % edges(sharp))
    if (max(sharp) - min(sharp)) < 60:
        raise fx.ScenarioError("the checker's range without the blur is %d"
                               % (max(sharp) - min(sharp)))
    if edges(soft) != 0:
        raise fx.ScenarioError("the blur left %d edges in the checker"
                               % edges(soft))
    if (max(soft) - min(soft)) > (max(sharp) - min(sharp)) // 2:
        raise fx.ScenarioError("the blur did not soften the checker: %d vs %d"
                               % (max(soft) - min(soft),
                                  max(sharp) - min(sharp)))

    os.environ.pop("WET_CONFIG", None)
    print("saver: the veil shows the session, the rain moves on it, the blur "
          "behind it is the compositor's, and underneath it is a lock")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("saver", main))
