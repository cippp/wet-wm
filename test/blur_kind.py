#!/usr/bin/env python3
"""The blur's kernel: `blur_kind = kawase|box`.

One scene, a few configs: a translucent window over a 64 px checker, with the
blur cache off so every capture blurs the backdrop live. The assertions are the
properties of the key, not golden images:

- `kawase`, the default, is the frame before the key existed: a capture with
  `blur_kind = kawase` is byte for byte the capture without the line;
- `box` is a different kernel with the same reach, so the blurred checker
  under the window changes (the box filter's ramp is not the tent's);
- with `blur = 0 0` the key adds nothing: the frame is the same as with no
  kind at all, byte for byte — there is no blur node to carry the kernel.

Both renderers, because each builds its own chain (GLES2's blur*.frag, Vulkan's
blur*.frag and its own pipelines). The kernel itself, the uniform field and the
box's reach are pinned in wlrain's `blur_properties` on both renderers.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_region_differs

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_X, WIN_Y, WIN_W, WIN_H = 200, 150, 400, 240
# Inside the window, clear of the border and the rounded corners: only the blur
# of the backdrop and the window's own half-transparent colour are there
REGION = (WIN_X + 40, WIN_Y + 40, WIN_W - 80, WIN_H - 80)

CHECKER = "set_wallpaper checker 64 #000000 #ffffff"


def config(kind=None, blur="3 5"):
    text = ("layout = float\n"
            "titlebar = none\n"
            # The window's own box is the region; no bar above it to move it
            "radius = 12\n"
            "border = 2\n"
            "smart_border = 0\n"
            "blur_cache = 0\n"
            "blur = %s\n" % blur)
    if kind is not None:
        text += "blur_kind = %s\n" % kind
    return text


def write(path, text):
    with open(path, "w") as file:
        file.write(text)


def capture(compositor):
    compositor.ok(CHECKER)
    compositor.ok("settle")
    return compositor.dump("-")


def run(renderer):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    write(path, config())
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer=renderer) as compositor:
        compositor.ok("spawn_client %s --color 10101080 --size %dx%d"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))

        plain = capture(compositor)

        def frame(kind, blur="3 5"):
            write(path, config(kind, blur))
            compositor.ok("reload")
            return capture(compositor)

        kawase = frame("kawase")
        if kawase != plain:
            raise fx.ScenarioError(
                "blur_kind = kawase changed the frame on %s" % renderer)

        box = frame("box")
        check_region_differs(kawase, box, REGION,
                             "box and kawase over the checker on %s" % renderer,
                             minimum=1.5)

        # With no blur there is no node to carry a kernel: the key adds no step
        off_plain = frame(None, "0 0")
        off_box = frame("box", "0 0")
        if off_plain != off_box:
            raise fx.ScenarioError(
                "blur_kind changed the frame with blur = 0 0 on %s" % renderer)


def main():
    run("gles2")
    run("vulkan")
    print("blur_kind: kawase is the frame of today, box blurs differently, "
          "both renderers")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except fx.ScenarioError as error:
        print("blur_kind: %s" % error, file=sys.stderr)
        sys.exit(1)
