#!/usr/bin/env python3
"""A window that opens and closes with a zoom (`window_transition = zoom`).

The open and the close are the renderer's built-in zooms (`ZOOM_IN` /
`ZOOM_OUT`, wlrain's `wlr_scene_node_set_animation_zoom()`): the window's frame
is drawn magnified about its middle, 12% at the start of the open and at the end
of the close, and on the frame itself at the other end. The clock is pinned, so
the frames are named ones: progress 0 when the window maps, 0.5 at half the
duration, 1 at the end where the slot is taken off.

What is asserted is the border ring, because a solid-colour window looks the
same magnified: the ring is a strip at the edge of the window's box, so under
magnification it is sampled from the content inside it and its pixels become
the client's red, and at the frame (progress 1 of the open, the closed window,
`animations = 0`) the ring is the focus colour again. The backdrop beside the
box and the window's middle stay where they are the whole time.

The Vulkan half runs in its own compositor, like the other scenario tests: if
this machine did not open that renderer the half is skipped, and a Vulkan build
that dropped the zoom's Vulkan branch fails the middle frames.

The last check is the option off: `animations = 0` with `window_transition =
zoom` starts nothing at all, and the frame is byte for byte the one with
`window_transition = fade` and `animations = 0`.

What it catches: the zoom not drawn (the ring is the focus colour at half); the
ring drawn on top of the zoom (the ring stays focus-coloured at half); the zoom
left in the open's slot at the end (the ring is missing at progress 1); the
close's copy not zoomed (the ring is the focus colour at half the close); a
`zoom` that still sets `animations = 0` frames (the two sessions' frames
differ).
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
BORDER = 8
DURATION = 200

# `rule = umbrella-toplevel * float center` puts the frame's corner at the
# middle of the screen minus the window's own size: (250, 200), the content at
# (258, 208) and the ring outside it at 250..257. Two pixels into the ring on
# each edge are these two points, and the window's middle is the screen's
FRAME_X = (WIDTH - WIN_W) // 2
FRAME_Y = (HEIGHT - WIN_H) // 2
RING_X = FRAME_X + 2
RING_Y = FRAME_Y + 2
MID_X = WIDTH // 2
MID_Y = HEIGHT // 2

RED = (255, 0, 0)      # the client's colour
BLUE = (0, 0, 255)     # `background = #0000ff`
RING = (0, 84, 120)    # the focus colour the WM has built in (`#005478`)

CONFIG = """\
background = #0000ff
layout = tile
rule = umbrella-toplevel * float center
border = %d
titlebar = none
shadow = 0
animations = %d
window_transition = zoom
""" % (BORDER, DURATION)

STILL = """\
background = #0000ff
layout = tile
rule = umbrella-toplevel * float center
border = %d
titlebar = none
shadow = 0
animations = 0
""" % BORDER


def write_config(path, text):
    with open(path, "w") as file:
        file.write(text)


def check(frame, x, y, want, what, tolerance=8):
    got = pixel(frame, x, y)
    if any(abs(a - b) > tolerance for a, b in zip(got, want)):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def animations(compositor):
    """The `animate` probe, as a list of lines."""
    return compositor.ok("animate")


def wait_for_fading(compositor, want, what, tries=40):
    """Frames until the probe's reply does (or does not) name a fading window."""
    for _ in range(tries):
        compositor.ok("settle")
        lines = animations(compositor)
        has = any(line.startswith("fading ") for line in lines)
        if has == want:
            return lines
    raise fx.ScenarioError("%s: the fading window %s (animate says %r)"
                           % (what, "never started" if want else "never ended",
                              animations(compositor)))


def still_frame(transition):
    """A session with `animations = 0` and one transition: the frame of a
    window that maps with nothing to animate."""
    directory = tempfile.mkdtemp(prefix="wet-zoom-still-")
    path = os.path.join(directory, "config")
    write_config(path, STILL + "window_transition = %s\n" % transition)
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        return compositor.dump("-")


def check_renderer(renderer):
    name = renderer or "gles2"

    # `animations = 0`: the window appears at once, and the zoom changes
    # nothing about that frame
    zoomed = still_frame("zoom")
    faded = still_frame("fade")
    if zoomed["pixels"] != faded["pixels"]:
        raise fx.ScenarioError(
            "`window_transition = zoom` with `animations = 0` on %s drew a "
            "different frame from `fade`" % name)
    check(zoomed, RING_X, MID_Y, RING, "the ring with no animations on %s"
          % name)

    directory = tempfile.mkdtemp(prefix="wet-zoom-")
    path = os.path.join(directory, "config")
    write_config(path, CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer=renderer) as compositor:
        try:
            compositor.ok("animation_clock 0")
        except fx.ScenarioError as error:
            if "no animation pass" not in str(error) and \
                    "cannot" not in str(error):
                raise
            print("zoom_animation: the renderer has no animation pass, the "
                  "zoom is not checked")
            return

        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")

        # The open starts at progress 0: magnified 12%, the ring is sampled
        # from the window's content and the backdrop beside the frame is the
        # backdrop
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, RING_X, MID_Y, RED, "the ring at the start of the open "
              "on %s" % name)
        check(frame, MID_X, RING_Y, RED, "the ring's top at the start of the "
              "open on %s" % name)
        check(frame, MID_X, MID_Y, RED, "the window at the start of the open "
              "on %s" % name)
        check(frame, 10, 10, BLUE, "the background at the start of the open "
              "on %s" % name)
        check(frame, FRAME_X - 4, MID_Y, BLUE, "the backdrop beside the ring "
              "at the start of the open on %s" % name)

        # Half way: magnified 6%, still the content at the ring
        compositor.ok("animation_clock %d" % (DURATION // 2))
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, RING_X, MID_Y, RED, "the ring half way through the open "
              "on %s" % name)
        check(frame, MID_X, RING_Y, RED, "the ring's top half way through the "
              "open on %s" % name)
        check(frame, MID_X, MID_Y, RED, "the window half way through the open "
              "on %s" % name)
        check(frame, 10, 10, BLUE, "the background half way through the open "
              "on %s" % name)

        # The end: the slot is taken off and the ring is the focus colour
        compositor.ok("animation_clock %d" % DURATION)
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, RING_X, MID_Y, RING, "the ring at the end of the open on "
              "%s" % name)
        check(frame, MID_X, RING_Y, RING, "the ring's top at the end of the "
              "open on %s" % name)
        check(frame, MID_X, MID_Y, RED, "the window at the end of the open on "
              "%s" % name)
        if animations(compositor):
            raise fx.ScenarioError("the open zoom is still running at 1 on "
                                   "%s: %r" % (name, animations(compositor)))

        # The close: the copy of the window zooms out over the same clock, the
        # ring sampled from the content again at half
        compositor.ok("signal_client 1 TERM")
        wait_for_fading(compositor, True, "the window that closed on %s" % name)
        compositor.ok("animation_clock %d" % (DURATION + DURATION // 2))
        compositor.ok("settle")
        frame = compositor.dump("-")
        check(frame, RING_X, MID_Y, RED, "the ring half way through the close "
              "on %s" % name)
        check(frame, MID_X, MID_Y, RED, "the window half way through the close "
              "on %s" % name)
        check(frame, 10, 10, BLUE, "the background half way through the close "
              "on %s" % name)

        compositor.ok("animation_clock %d" % (DURATION * 2))
        wait_for_fading(compositor, False, "the window that closed on %s"
                        % name)
        frame = compositor.dump("-")
        check(frame, MID_X, MID_Y, BLUE, "the backdrop where the window closed "
              "on %s" % name)
        check(frame, RING_X, MID_Y, BLUE, "the backdrop where the ring was on "
              "%s" % name)


def main():
    check_renderer(None)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer="vulkan") as probe:
        with open(probe.log_path, errors="replace") as file:
            log = file.read()
    if "Loading WLR_RENDERER option: vulkan" not in log:
        print("zoom_animation: the Vulkan half is skipped, this machine did "
              "not open that renderer")
    else:
        check_renderer("vulkan")

    print("zoom_animation: the open and the close zoom the frame about its "
          "middle, and `animations = 0` leaves it alone, on GLES2 and on "
          "Vulkan")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("zoom_animation", main))
