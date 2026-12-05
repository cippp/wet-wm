#!/usr/bin/env python3
"""`vignette = <strength> <inner> <outer>`: a fullscreen rect that darkens the
edges of what is already on the screen.

The numbers are fractions of half the screen from its centre, so the middle of an
edge is 1 and a corner is the square root of 2 (see `fx_vignette` in wlrain). The
backdrop is solid green and the rect is black, so the green channel is the
darkening and nothing else: untouched in the middle, `1 - strength` at an edge
that is past `outer`, and something between when the sample sits inside the
falloff.

What it catches: the line not reaching the scene (no darkening at all), the rect
covering the whole screen with a flat alpha (`strength` at the centre too, which
is what a rect without the falloff looks like), and a falloff measured from a
corner instead of the centre (the four edges would not agree).

The second run has the setting at 0 — the state every effect is off in — and the
frame has to be byte for byte the one without the line: no node, no damage, no
difference.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600
CENTER = (WIDTH // 2, HEIGHT // 2)
# The middle of the right edge, and half of the way out along x
EDGE = (WIDTH - 1, HEIGHT // 2)
QUARTER = (CENTER[0] + WIDTH // 4, CENTER[1])
CORNER = (WIDTH - 1, HEIGHT - 1)

GREEN = (0, 255, 0)
STRENGTH = 0.8
INNER = 0.25
OUTER = 1.0

BASE = """\
layout = tile
gaps = 0
border = 0
titlebar = none
background = #00ff00
"""


def channel(image, at):
    return pixel(image, at[0], at[1])[1]


def smoothstep(a, b, x):
    u = min(max((x - a) / (b - a), 0.0), 1.0)
    return u * u * (3.0 - 2.0 * u)


def near(got, want, tolerance=4):
    return abs(got - want) <= tolerance


def check(compositor):
    frame = compositor.dump("-")
    center = channel(frame, CENTER)
    if center != GREEN[1]:
        raise fx.ScenarioError("the middle is green %d, not %d: the falloff "
                               "darkens the centre too" % (center, GREEN[1]))
    # Half of the half-width out is half way through the falloff
    u = (0.5 - INNER) / (OUTER - INNER)
    want_quarter = int(GREEN[1] * (1.0 - STRENGTH * smoothstep(
        INNER, OUTER, 0.5)) + 0.5)
    quarter = channel(frame, QUARTER)
    if not near(quarter, want_quarter):
        raise fx.ScenarioError("the quarter of the way out is green %d, not "
                               "%d (falloff %r)" % (quarter, want_quarter, u))
    want_edge = int(GREEN[1] * (1.0 - STRENGTH) + 0.5)
    edge = channel(frame, EDGE)
    if not near(edge, want_edge):
        raise fx.ScenarioError("the right edge is green %d, not %d: the "
                               "falloff did not reach full strength"
                               % (edge, want_edge))
    corner = channel(frame, CORNER)
    if not near(corner, want_edge):
        raise fx.ScenarioError("the corner is green %d, not %d: the falloff "
                               "is not measured from the centre"
                               % (corner, want_edge))


def run(extra, body):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(BASE + extra)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        body(compositor)
    return 0


def main():
    status = run("vignette = %g %g %g\n" % (STRENGTH, INNER, OUTER), check)
    if status != 0:
        return status

    def plain(compositor):
        frame = compositor.dump("-")
        if pixel(frame, EDGE[0], EDGE[1])[1] != GREEN[1]:
            raise fx.ScenarioError("the backdrop is not green at the edge: "
                                   "the frame is not the one to compare")

    # `vignette = 0 0 0` is the default, and a session that writes it draws
    # nothing extra: two runs, one with the line and one without, same bytes
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(BASE)
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        plain_frame = compositor.dump("-")

    path = os.path.join(directory, "config-zero")
    with open(path, "w") as file:
        file.write(BASE + "vignette = 0 0 0\n")
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        zero_frame = compositor.dump("-")
    if plain_frame["pixels"] != zero_frame["pixels"]:
        raise fx.ScenarioError("`vignette = 0 0 0` changed the frame")

    print("vignette: darkens the edges, the centre untouched, 0 is the frame "
          "without it")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("vignette", main))
