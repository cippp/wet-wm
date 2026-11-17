#!/usr/bin/env python3
"""The shadow's four options: colour, focus colour, tiled windows, layer surfaces.

One shadow ring is sampled in pixels, four times, with the file changed between:

* the colour: the focused window's ring is `shadow_focus_color` (yellow here)
  and an unfocused one's is `shadow_color` (red);
* `shadow_tiled`: a lone tiled window, inset by `out_gaps`, has the ring in the
  margin around it — and none once the line is `0`;
* `shadow_layers`: a panel has one under it, which the background shows as a red
  line against the dark backdrop, and none once the line is `0`.

The backdrop is `#101010` on purpose: over the default green only one channel
would say anything, and the two colours asked for differ in exactly the channel
the screen is not.

What it catches: a shadow drawn in one colour whatever the config says, a focus
colour that never reaches the node that already exists (the ring stays the
colour it was built with), a tiled window that keeps its shadow when the option
is off, and a panel that gets nothing or keeps it after the line goes away.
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

WIDTH, HEIGHT = 800, 600

BACKGROUND = (16, 16, 16)

# A 300x200 window moved here: the ring reaches twelve pixels out of its edge
FLOAT = (200, 200)
FLOAT_RING = (198, 300)
# The lone tiled window is inset by out_gaps = 32, so its ring is in the margin
TILED_RING = (30, 300)
# ...and a 400x100 panel has its ring under it
PANEL_RING = (200, 102)

CONFIG = """layout = tile
out_gaps = 32
smart_border = 0
border = 0
radius = 0
shadow = 12
shadow_color = #ff0000
shadow_focus_color = #ffff00
background = #101010
"""


def pump(compositor, point, test, what, timeout=15):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        compositor.ok("settle")
        got = pixel(compositor.dump("-"), *point)
        if test(got):
            return got
    raise fx.ScenarioError("%s: %r is %r" % (what, point, got))


def yellow(got):
    return got[0] > 90 and got[1] > 90 and got[2] < 50


def red(got):
    return got[0] > 70 and got[1] < 40 and got[2] < 40


def background(got):
    return all(abs(channel - BACKGROUND[i]) < 8
               for i, channel in enumerate(got))


def write(path, text):
    with open(path, "w") as file:
        file.write(text)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    write(path, CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff00ff" % CLIENT,
                                control=True)
        compositor.ok("wait_mapped 1")

        # A floating window in the middle: the ring is the focus colour while it
        # has the focus
        compositor.ok("key f")
        compositor.ok("move 1 %d %d" % FLOAT)
        compositor.ok("focus 1")
        pump(compositor, FLOAT_RING, yellow, "the focused window's shadow")

        # ...and the resting colour once the focus goes nowhere
        compositor.ok("focus 0")
        pump(compositor, FLOAT_RING, red, "the unfocused window's shadow")

        # Tiled again: the ring is in the margin the out_gaps leaves
        compositor.ok("focus 1")
        compositor.ok("key f")
        pump(compositor, TILED_RING, yellow, "the tiled window's shadow")

        # ...and `shadow_tiled = 0` takes it away. Each write is followed by a
        # `reload`: the config file is read at startup and on the key, and the
        # file a watcher reads is the runtime one
        write(path, CONFIG + "shadow_tiled = 0\n")
        compositor.ok("reload")
        pump(compositor, TILED_RING, background,
             "the margin with shadow_tiled off")

        # A panel over the backdrop, with a shadow under it: `shadow_layers`
        write(path, CONFIG + "shadow_layers = 1\n")
        compositor.ok("reload")
        compositor.spawn_client(
            "%s --layer-shell --size 400x100 --color 00ffff" % CLIENT,
            control=True)
        compositor.ok("wait_mapped 2")
        # The window out of the way, so what is under the panel is the backdrop
        compositor.ok("key super+shift+3")
        pump(compositor, PANEL_RING, red, "the panel's shadow")

        # ...and the line off: the backdrop, and no ring
        write(path, CONFIG + "shadow_layers = 0\n")
        compositor.ok("reload")
        pump(compositor, PANEL_RING, background,
             "under the panel with shadow_layers off")

    print("shadow_options: one colour and one focus colour, a shadow on the "
          "tiling and on a panel only when the file asks for it")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("shadow_options", main))
