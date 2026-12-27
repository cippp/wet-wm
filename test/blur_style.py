#!/usr/bin/env python3
"""The blur's look presets: `blur_style = kawase|win11|macos`.

One scene, three configs: a translucent window over a solid white wallpaper and
over a solid black one, with the blur cache off so every capture blurs the
backdrop live. The assertions are the properties of the presets, not golden
images:

- `kawase`, the default, is the frame before the key existed: a capture with
  `blur_style = kawase` is byte for byte the capture without the line;
- `win11` and `macos` lay a dark tint over the blur, so both backdrops change:
  the white one gets darker by tens of LSB and the black one moves up a few;
- the two presets are different looks, so over white they differ from each
  other too (the saturation and the tint are different numbers);
- with `blur = 0 0` the key adds nothing: the frame is the same as with no
  style at all, byte for byte — there is no blur node to carry the tint.

Both renderers, because the tint lives in the last upsample of the chain, which
each renderer builds its own way (GLES2's blur2_effects.frag, Vulkan's
blur2_decode.frag with the effects folded into its push constants).
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_region_differs, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_X, WIN_Y, WIN_W, WIN_H = 200, 150, 400, 240
# Inside the window, clear of the border and the rounded corners: only the blur
# of the backdrop and the window's own half-transparent colour are there
REGION = (WIN_X + 40, WIN_Y + 40, WIN_W - 80, WIN_H - 80)
CENTER = (WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2)

WHITE = "ffffff"
BLACK = "000000"


def config(style=None, blur="3 5"):
    text = ("layout = float\n"
            "titlebar = none\n"
            # The window's own box is the region; no bar above it to move it
            "radius = 12\n"
            "border = 2\n"
            "smart_border = 0\n"
            "blur_cache = 0\n"
            "blur = %s\n" % blur)
    if style is not None:
        text += "blur_style = %s\n" % style
    return text


def write(path, text):
    with open(path, "w") as file:
        file.write(text)


def capture(compositor, wallpaper):
    compositor.ok("set_wallpaper solid %s" % wallpaper)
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

        plain = {wall: capture(compositor, wall) for wall in (WHITE, BLACK)}

        def frames(style, blur="3 5"):
            write(path, config(style, blur))
            compositor.ok("reload")
            return {wall: capture(compositor, wall) for wall in (WHITE, BLACK)}

        kawase = frames("kawase")
        for wall in (WHITE, BLACK):
            if kawase[wall] != plain[wall]:
                raise fx.ScenarioError(
                    "blur_style = kawase changed the %s frame on %s"
                    % (wall, renderer))

        win11 = frames("win11")
        macos = frames("macos")

        check_region_differs(kawase[WHITE], win11[WHITE], REGION,
                             "win11 over white on %s" % renderer, minimum=20.0)
        check_region_differs(kawase[BLACK], win11[BLACK], REGION,
                             "win11 over black on %s" % renderer, minimum=2.0)
        check_region_differs(kawase[WHITE], macos[WHITE], REGION,
                             "macos over white on %s" % renderer, minimum=25.0)
        check_region_differs(kawase[BLACK], macos[BLACK], REGION,
                             "macos over black on %s" % renderer, minimum=2.0)
        check_region_differs(win11[WHITE], macos[WHITE], REGION,
                             "win11 and macos over white on %s" % renderer,
                             minimum=4.0)

        # The tint is dark: the white backdrop's blurred interior gets darker
        # than the plain chain's, the black one a little lighter than black
        white_plain = pixel(kawase[WHITE], *CENTER)
        white_win11 = pixel(win11[WHITE], *CENTER)
        white_macos = pixel(macos[WHITE], *CENTER)
        black_plain = pixel(kawase[BLACK], *CENTER)
        black_win11 = pixel(win11[BLACK], *CENTER)
        if white_win11[1] > white_plain[1] - 15:
            raise fx.ScenarioError(
                "win11 is not darker over white on %s: %r vs %r"
                % (renderer, white_win11, white_plain))
        if white_macos[1] > white_plain[1] - 15:
            raise fx.ScenarioError(
                "macos is not darker over white on %s: %r vs %r"
                % (renderer, white_macos, white_plain))
        if black_win11[1] < black_plain[1] + 2:
            raise fx.ScenarioError(
                "win11 is not tinted over black on %s: %r vs %r"
                % (renderer, black_win11, black_plain))

        # With no blur there is no node to carry a tint: the key adds no step
        off_plain = frames(None, "0 0")
        off_win11 = frames("win11", "0 0")
        for wall in (WHITE, BLACK):
            if off_plain[wall] != off_win11[wall]:
                raise fx.ScenarioError(
                    "blur_style changed the frame with blur = 0 0 on %s (%s)"
                    % (renderer, wall))


def main():
    run("gles2")
    run("vulkan")
    print("blur_style: kawase is the frame of today, win11 and macos tint it, "
          "both renderers")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except fx.ScenarioError as error:
        print("blur_style: %s" % error, file=sys.stderr)
        sys.exit(1)
