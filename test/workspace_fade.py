#!/usr/bin/env python3
"""`workspace_transition = fade`: a workspace switch dips through black.

The same two workspaces `workspace_slide.py` builds are switched, but the windows
stay where the layout put them and the picture goes to black and comes back:
the old workspace fades out over the first half of `animations[slide]`, is taken
out of the scene at the halfway black frame, and the new one fades in from black
over the second half. The clock is pinned so every frame lands on a known
progress.

At each checked frame the pixels are:

* progress 0: the old workspace, full colour;
* 0.25: the old workspace at half strength (blue becomes `(0, 0, 128)`);
* 0.5: the old workspace gone and the new one still at black;
* 0.75: the new workspace at half strength (red `(128, 0, 0)`, white
  `(128, 128, 128)`);
* 1: the new workspace at full colour and nothing animating.

With `animations = 0` the same switch lands immediately on the new workspace:
the duration is the switch's, so there is no fade to run.

What it catches: the old workspace not fading out (its pixel stays full blue at
0.25), the new one not hidden before halfway (red/white appears early), the two
fades overlapping instead of meeting at black, the incoming one not enabled at
halfway (the halfway frame is not the new workspace's black but the backdrop),
and the fade left running after its end.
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
DURATION = 200
SWITCH_CLOCK = 4000
MASTER_X = 220
STACK_X = 500
EDGE_X = 750
LINE = HEIGHT // 2

RED = (255, 0, 0)
WHITE = (255, 255, 255)
BLUE = (0, 0, 255)
BLUE_HALF = (0, 0, 128)
RED_HALF = (128, 0, 0)
WHITE_HALF = (128, 128, 128)
BLACK = (0, 0, 0)

BASE = """\
layout = tile
gaps = 0
border = 4
titlebar = none
placement = center
workspace_transition = fade
"""


def check_pixel(compositor, x, want, what):
    got = pixel(compositor.dump("-"), x, LINE)
    if any(abs(a - b) > 8 for a, b in zip(got, want)):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, LINE, got, want))


def columns(compositor):
    frame = compositor.dump("-")
    return (pixel(frame, MASTER_X, LINE), pixel(frame, STACK_X, LINE))


def check_columns(compositor, want, what):
    got = sorted(columns(compositor))
    want = sorted(want)
    # The same 8-level tolerance `check_pixel()` has: half of 255 is 127 or
    # 128 depending on the GPU's rounding (NV118 gives 127 on the MX130)
    if len(got) != len(want) or any(
            any(abs(a - b) > 8 for a, b in zip(g, w))
            for g, w in zip(got, want)):
        raise fx.ScenarioError("%s: the two columns are %r, not %r"
                               % (what, got, want))


def setup(compositor):
    """Two windows on the first workspace, one on the second; each switch made
    during setup is run past its own end."""
    compositor.ok("animation_clock 1000")
    compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("wait_mapped 2")
    compositor.ok("animation_clock 2000")
    compositor.ok("settle")
    compositor.ok("workspace 2")
    compositor.ok("animation_clock 2100")
    compositor.ok("settle")
    compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("wait_mapped 3")
    compositor.ok("animation_clock 3000")
    compositor.ok("settle")


def animate_lines(compositor):
    return compositor.ok("animate")


def fade(compositor):
    setup(compositor)
    check_pixel(compositor, MASTER_X, BLUE, "the second workspace before the switch")
    check_pixel(compositor, STACK_X, BLUE, "the second workspace before the switch")

    compositor.ok("animation_clock %d" % SWITCH_CLOCK)
    compositor.ok("workspace 1")
    compositor.ok("settle")

    # Progress 0: the old workspace is still at full strength, the new one is
    # not on screen yet
    check_pixel(compositor, MASTER_X, BLUE, "the first frame of the fade")
    check_pixel(compositor, STACK_X, BLUE, "the first frame of the fade")
    lines = animate_lines(compositor)
    if not any(line.startswith("workspace_fade ") for line in lines):
        raise fx.ScenarioError("the fade is not reported by animate: %r" % (lines,))

    # Quarter way: the old workspace is half way to black
    compositor.ok("animation_clock %d" % (SWITCH_CLOCK + DURATION // 4))
    compositor.ok("settle")
    check_pixel(compositor, MASTER_X, BLUE_HALF, "the old workspace at a quarter")
    check_pixel(compositor, STACK_X, BLUE_HALF, "the old workspace at a quarter")

    # Halfway: the old workspace is gone, and the new one is at black
    compositor.ok("animation_clock %d" % (SWITCH_CLOCK + DURATION // 2))
    compositor.ok("settle")
    check_columns(compositor, (BLACK, BLACK), "the halfway frame of the fade")
    if not any(line.startswith("workspace_fade ")
               for line in animate_lines(compositor)):
        raise fx.ScenarioError("the fade ended at halfway")

    # Three quarters: the new workspace is half way in from black
    compositor.ok("animation_clock %d" % (SWITCH_CLOCK + 3 * DURATION // 4))
    compositor.ok("settle")
    check_columns(compositor, (RED_HALF, WHITE_HALF),
                  "the new workspace at three quarters")

    # End: the new workspace is at full strength and nothing is running
    compositor.ok("animation_clock %d" % (SWITCH_CLOCK + DURATION))
    compositor.ok("settle")
    check_columns(compositor, (RED, WHITE), "the end of the fade")
    frame = compositor.dump("-")
    got = pixel(frame, EDGE_X, LINE)
    if any(abs(a - b) > 8 for a, b in zip(got, WHITE)) and \
            any(abs(a - b) > 8 for a, b in zip(got, RED)):
        raise fx.ScenarioError("the right edge at the end is %r, not the "
                               "incoming workspace" % (got,))
    lines = animate_lines(compositor)
    if lines:
        raise fx.ScenarioError("a fade is still running: %r" % (lines,))


def instant(compositor):
    setup(compositor)
    compositor.ok("animation_clock %d" % SWITCH_CLOCK)
    compositor.ok("workspace 1")
    compositor.ok("settle")
    check_columns(compositor, (RED, WHITE),
                  "the switch with `animations = 0`")
    lines = animate_lines(compositor)
    if lines:
        raise fx.ScenarioError("a fade with `animations = 0`: %r" % (lines,))


def run(extra, body, renderer=None):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(BASE + extra)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer=renderer) as compositor:
        if renderer is not None:
            with open(compositor.log_path, errors="replace") as file:
                log = file.read()
            if "Loading WLR_RENDERER option: %s" % renderer not in log:
                return 2
        body(compositor)
    return 0


def main():
    extra = "animations = 0\nanimations[slide] = %d\n" % DURATION
    # Asked for by name: the two renderers are two claims here, and a suite
    # that runs under `WLR_RENDERER=vulkan` would check the same one twice
    for renderer in ("gles2", "vulkan"):
        status = run(extra, fade, renderer=renderer)
        if status == 2:
            print("workspace_fade: the %s half is skipped, this machine did not "
                  "open that renderer" % renderer)
            continue
        if status != 0:
            return status
    status = run("animations = 0\n", instant, renderer="gles2")
    if status == 2:
        print("workspace_fade: the GLES2 instant half is skipped")
    elif status != 0:
        return status
    print("workspace_fade: a workspace switch fades out to black and back, "
          "and with no animation it lands on the first frame — on GLES2 and "
          "Vulkan")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("workspace_fade", main))
