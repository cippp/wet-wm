#!/usr/bin/env python3
"""The ring's colour moves to the window that has the focus.

The border is the only thing that says which window is in use, and it used to say
it on the frame the focus moved. Now it walks there: the window that takes the
focus fades its ring from `border_unfocused` to the focus colour, and the one that
loses it fades the other way over the same time.

Both rings are the same colour half way, which is the point of looking at them
together: the mix is `client->focus_strength` of the focus colour over the
unfocused one, and a frame of the ramp is a colour written into the rects the
ring is made of — the one animation here that builds no node and walks no buffer.

The clock is pinned, so the frames are named ones: `REST_CLOCK + 100` is half way
through the 200 ms this run asks for, and both rings are the mean of the two
colours there.

The config is `border = 4` with the ring a known red unfocused and the focus
colour the built-in `#005478`, and `animations = 0` so that nothing else moves
while it is looked at: the only thing animating in this scenario is the ring.

A second run has `animations[focus] = 0` and `animations = 200`: the same move of
the focus, with the same pinned clock, has both rings in their new colour at
once — the ring is not animated, the rest of `animations` is still there.

A third run is the other half of the same transition: `transparency` is on, so
the window that loses the focus is drawn quieter, and the dimming walks on the
same clock as the ring — half way both windows are 70% of themselves over the green
backdrop (green 77), because one is coming down from whole and the other up from
`opacity_unfocused`, and at the end they have swapped (green 0 and 153). A
dimming on a clock of its own would be at one end or the other.

A fourth run is `reload` in the middle of a ramp: the file is read again — the
same file, so nothing it asks for changes — and both rings are still half way
where they were, not at an end and not back at the start. A reload that reset the
strength would put one ring in the focus colour and the other in the unfocused one
on the frame it happened; a reload that restarted the ramp from its own beginning
would put them both back at the colour they had when the focus moved. What the
same clock shows after it is the ramp that was already running.

The third run is also what catches the ramp that would not turn round: the
window that mapped first loses the focus while it is still fading in, and a
`client_opacity_focus()` that skipped a ramp already running towards another
target left it whole for the rest of the session. The rest state is where that
shows — 40% before anything moves.

What it catches: a paint that ignores the strength (half way is the focused
colour already), a ramp that is not advanced (half way is still the unfocused
red), and a `focus` duration read from `animations` (the second run fades).

What it does not catch: whether the ramp is eased, and how it looks on a gradient
— the stops are mixed like the solid colour, one `client_focus_colour()` call
each, and no scenario reads a gradient's pixel against the time.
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
MASTER_W = 440
BORDER = 4
DURATION = 200
# The clock the two windows are mapped at, and the one they are looked at from
MAP_CLOCK = 1000
REST_CLOCK = 2000

# `border_unfocused`, and the focus colour the WM has built in (`effects.c`)
UNFOCUSED = (255, 0, 0)
FOCUSED = (0, 84, 120)
HALF = (128, 42, 60)

BASE = """\
layout = tile
gaps = 0
border = %d
titlebar = none
placement = center
border_unfocused = #ff0000
""" % BORDER


def check(got, want, what):
    if any(abs(a - b) > 6 for a, b in zip(got, want)):
        raise fx.ScenarioError("%s is %r, not %r" % (what, got, want))


def contents(compositor):
    """The content of each window, inside its ring: what the dimming changes."""
    frame = compositor.dump("-")
    return (pixel(frame, MASTER_W // 2, HEIGHT // 2),
            pixel(frame, MASTER_W + (WIDTH - MASTER_W) // 2, HEIGHT // 2))


def rings(compositor):
    """The master's ring on the left, and the stack's on the left of its own."""
    frame = compositor.dump("-")
    return (pixel(frame, 1, HEIGHT // 2),
            pixel(frame, MASTER_W + 1, HEIGHT // 2))


def focused_id(compositor):
    return int(compositor.ok("focused")[0].split()[1])


def run(extra, body):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(BASE + extra)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("animation_clock %d" % MAP_CLOCK)
        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        # Past the map's own ramps: one ring is the focus colour by now, and the
        # other the unfocused one, whatever the spawn did on the way there
        compositor.ok("animation_clock %d" % REST_CLOCK)
        compositor.ok("settle")
        body(compositor)
    return 0


def fade(compositor):
    """`animations[focus] = 200`: both rings walk the same 200 ms."""
    rest = rings(compositor)
    if sorted(rest) != [FOCUSED, UNFOCUSED]:
        raise fx.ScenarioError("the rings at rest are %r, not one focused and "
                               "one not" % (rest,))
    focused = rest.index(FOCUSED)
    # The other window takes the focus: two clients, 1 and 2, so 3 - the one in
    # use is the other
    compositor.ok("focus %d" % (3 - focused_id(compositor)))

    compositor.ok("animation_clock %d" % (REST_CLOCK + DURATION // 2))
    compositor.ok("settle")
    half = rings(compositor)
    for got, which in zip(half, ("master", "stack")):
        check(got, HALF, "the %s's ring half way" % which)

    compositor.ok("animation_clock %d" % (REST_CLOCK + DURATION))
    compositor.ok("settle")
    end = rings(compositor)
    want = [None, None]
    want[focused] = UNFOCUSED
    want[1 - focused] = FOCUSED
    for got, expected, which in zip(end, want, ("master", "stack")):
        check(got, expected, "the %s's ring at the end" % which)


def instant(compositor):
    """`animations[focus] = 0`: the ring changes colour on the frame it is asked."""
    rest = rings(compositor)
    focused = rest.index(FOCUSED)
    compositor.ok("focus %d" % (3 - focused_id(compositor)))
    # The same clock as before the focus moved, so a ramp would still be at
    # progress 0: the two rings have already swapped
    compositor.ok("animation_clock %d" % REST_CLOCK)
    compositor.ok("settle")
    want = [None, None]
    want[focused] = UNFOCUSED
    want[1 - focused] = FOCUSED
    for got, expected, which in zip(rings(compositor), want,
                                    ("master", "stack")):
        check(got, expected, "the %s's ring with `animations[focus] = 0`"
              % which)


def dim(compositor):
    """`animations[focus]` is the dimming's clock too, not one of its own."""
    # The window in use is whole, and the one that loses the focus walks down to
    # `opacity_unfocused` from this clock: `transparency` draws the windows
    # without the focus see-through, and it is the same transition the ring is on
    focused = rings(compositor).index(FOCUSED)
    content = contents(compositor)
    if content[focused][1] > 8:
        raise fx.ScenarioError("the focused window is not whole at rest: %r"
                               % (content[focused],))
    # The other one mapped first and lost the focus while it was still fading
    # in: the ramp turns round where it is, and it ends at `opacity_unfocused`
    if not 145 < content[1 - focused][1] < 161:
        raise fx.ScenarioError("the window that lost the focus while fading in "
                               "is not at 40%% at rest: %r"
                               % (content[1 - focused],))
    compositor.ok("focus %d" % (3 - focused_id(compositor)))

    compositor.ok("animation_clock %d" % (REST_CLOCK + DURATION // 2))
    compositor.ok("settle")
    half = contents(compositor)
    # Both are 70% of the window over the green backdrop: 0.3 * 255 = 77 — one
    # coming down from whole, one coming up from `opacity_unfocused`, on the same
    # clock as the ring and therefore on the same frame
    for got, which in zip(half, ("master", "stack")):
        if not 69 < got[1] < 85:
            raise fx.ScenarioError("the %s is not at 70%% half way: %r"
                                   % (which, got))

    compositor.ok("animation_clock %d" % (REST_CLOCK + DURATION))
    compositor.ok("settle")
    end = contents(compositor)
    if end[1 - focused][1] > 8:
        raise fx.ScenarioError("the window that took the focus is not whole at "
                               "the end: %r" % (end[1 - focused],))
    if not 145 < end[focused][1] < 161:
        raise fx.ScenarioError("the window that lost the focus is not at 40%% "
                               "at the end: %r" % (end[focused],))


def reloaded(compositor):
    """`reload` mid-ramp: the rings keep walking, from where they were."""
    focused = rings(compositor).index(FOCUSED)
    compositor.ok("focus %d" % (3 - focused_id(compositor)))
    compositor.ok("animation_clock %d" % (REST_CLOCK + DURATION // 2))
    compositor.ok("settle")
    for got, which in zip(rings(compositor), ("master", "stack")):
        check(got, HALF, "the %s's ring half way, before the reload" % which)

    compositor.ok("reload")
    # The same clock as before the reload: a ramp that restarted or reset shows
    # an end here, because a jump does not need the clock to move
    compositor.ok("animation_clock %d" % (REST_CLOCK + DURATION // 2))
    compositor.ok("settle")
    for got, which in zip(rings(compositor), ("master", "stack")):
        check(got, HALF, "the %s's ring half way, after the reload" % which)

    # And still on the clock it started on: the end is the frame it always was
    compositor.ok("animation_clock %d" % (REST_CLOCK + DURATION))
    compositor.ok("settle")
    want = [None, None]
    want[focused] = UNFOCUSED
    want[1 - focused] = FOCUSED
    for got, expected, which in zip(rings(compositor), want,
                                    ("master", "stack")):
        check(got, expected,
              "the %s's ring at the end, after a reload in the middle" % which)


def main():
    status = run("animations = 0\nanimations[focus] = %d\n" % DURATION, fade)
    if status != 0:
        return status
    status = run("animations = 200\nanimations[focus] = 0\n", instant)
    if status != 0:
        return status
    status = run("transparency = 1\nopacity_unfocused = 40\nanimations = 0\n"
                 "animations[focus] = %d\n" % DURATION, dim)
    if status != 0:
        return status
    status = run("animations = 0\nanimations[focus] = %d\n" % DURATION,
                 reloaded)
    if status != 0:
        return status
    print("focus_fade: the ring's colour walks to the window that has the "
          "focus, and `animations[focus] = 0` changes it at once")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("focus_fade", main))
