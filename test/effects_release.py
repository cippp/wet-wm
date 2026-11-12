#!/usr/bin/env python3
"""An output that stops drawing blur nodes gives the effect images back.

Ported from dwl's `effects_release.yaml`. A compositor cannot be told "effects
off" at runtime there, so the effects stop the way they do for a real one: the
blurred window closes and nothing in the scene asks for a blur any more.
`frame_stats`' `fx_bytes` is the renderer's own count of the memory it holds for
the output's effect images, so the assertions are on a number and not on a
picture:

* a translucent window with blur on makes it at least one byte;
* the window's process is killed and seventy frames go by, which is more than the
  sixty the renderers wait before releasing: the count has to be back to zero;
* the frame after the release shows the wallpaper where the window was, so
  nothing stale was left on screen;
* and a window that blurs again gets its images back — the release must not leave
  the renderer unable to allocate them (they are lazy, in both renderers).

What it catches: images kept for the rest of the session, and a release that
leaves the renderer in a state that cannot allocate them again.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

GREEN = (0, 255, 0)


def write_config(directory, lines):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("".join(line + "\n" for line in lines))
    return path


def fx_bytes(compositor):
    for line in compositor.ok("frame_stats"):
        if line.startswith("fx_bytes "):
            return int(line.split()[1])
    raise fx.ScenarioError("frame_stats: no fx_bytes line")


def wait_fx_bytes(compositor, at_least):
    """Frames until the renderer holds that much for the effect images."""
    for _ in range(100):
        if fx_bytes(compositor) >= at_least:
            return
    raise fx.ScenarioError("the renderer never held %d byte(s) of effect "
                           "images" % at_least)


def settle(compositor, frames=1):
    for _ in range(frames):
        compositor.ok("settle")


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = write_config(directory, [
        "# the defaults, and the blur the file cannot say",
        "blur = 2 4",
    ])

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("set_wallpaper solid 00ff00")
        # A translucent window: a blur is the only thing that shows through it
        compositor.spawn_client("%s --color 20202090 --size 600x400" % CLIENT)
        settle(compositor, 2)
        wait_fx_bytes(compositor, 1)

        # Nothing in the scene blurs any more, and the renderers release what
        # they were holding after sixty frames of it
        compositor.ok("signal_client 1 TERM")
        settle(compositor, 70)
        held = fx_bytes(compositor)
        if held != 0:
            raise fx.ScenarioError("the release kept %d byte(s) of effect "
                                   "images" % held)

        compositor.ok("settle")
        frame = compositor.dump("-")
        check_pixel(frame, WIDTH - 100, HEIGHT - 100,
                    "the wallpaper where the window was", want=GREEN)

        # ...and they come back for a window that blurs again
        compositor.spawn_client("%s --color 20202090 --size 300x200" % CLIENT)
        settle(compositor, 2)
        wait_fx_bytes(compositor, 1)

        if compositor.process.poll() is not None:
            raise fx.ScenarioError("the compositor exited: %s"
                                   % compositor.log_tail())

    print("effects release: the effect images go back to the renderer when "
          "nothing blurs, and come back")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("effects_release", main))
