#!/usr/bin/env python3
"""A translucent notification blurs the wallpaper under it, and only under it.

dwl's `layer_shell_blur`: a layer-shell surface with a translucent white fill
over a green and white checkerboard. Behind the surface the checks have to be
melted — a blur — and just below it the wallpaper has to be the raw checker
again, because a blur that leaks outside the surface is a smeared band on the
screen. The surface is the one place a layer shell blur is wanted, so this is the
scenario that says the blur node is the surface's size and not the output's.

Two things about this client that the dwl original did not need. The half-white
is `80808080` and not `ffffff80`: the buffer is ARGB8888, which the compositor
takes as premultiplied, and the client writes the colour it was given as it was
given — so half of white is (128, 128, 128) with alpha 128, and `ffffff80` is
plain white. The measured effect is what the assertions use, in both directions:

* inside the surface: nearly every pixel has the same red — the checks and their
  green are gone — so the checks were blurred; the band is the blur of green and
  white at half white over it;
* just below the surface: the pixels are the raw checker, both the green cells
  (red 0) and the white ones (red 255), which a blur leaking out of the surface
  would not leave;
* and `set_effects blur 0 0` puts the checks back inside, which is what says the
  first assertion is about the blur and not about the compositing of a
  translucent surface.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
SURFACE_W, SURFACE_H = 300, 120
MARGIN = 24

# The surface's box: anchored to the top-right corner with a margin, so this is
# where the compositor places it
SURFACE_X = WIDTH - MARGIN - SURFACE_W
SURFACE_Y = MARGIN

INSIDE = (SURFACE_X + 20, SURFACE_Y + 20, SURFACE_W - 40, SURFACE_H - 40)
BELOW = (SURFACE_X, SURFACE_Y + SURFACE_H + 16, SURFACE_W, 80)

# Half of white, premultiplied
HALF_WHITE = "80808080"

# The band the blurred checker lands in: green and white at half white over them
# averages to a red of about 190, and the blur leaves a couple of levels either
# side of it
BLURRED_RED = (180, 205)


def counts(frame, rect, test):
    """How many pixels of a box pass `test`, and how many are in the box."""
    x, y, w, h = rect
    hits = 0
    for yy in range(y, y + h):
        for xx in range(x, x + w):
            if test(pixel(frame, xx, yy)):
                hits += 1
    return hits, w * h


def run(compositor):
    compositor.ok("settle")
    compositor.ok("set_wallpaper checker 16 #00ff00 #ffffff")
    reply = compositor.channel.line(
        "spawn_client %s --color %s --size %dx%d --layer-shell"
        " --anchor top-right --margin %d --layer overlay"
        % (CLIENT, HALF_WHITE, SURFACE_W, SURFACE_H, MARGIN))
    compositor.ok("wait_mapped %s" % reply.split()[-1])
    compositor.ok("settle")
    frame = compositor.dump()

    # Behind the surface the checks are melted: one red value, not two
    blurred, total = counts(frame, INSIDE,
                            lambda p: BLURRED_RED[0] <= p[0] <= BLURRED_RED[1])
    if blurred < total * 0.95:
        raise fx.ScenarioError(
            "the wallpaper behind the notification is not blurred: %d of %d "
            "pixels are in the blurred band, the rest are the raw checker "
            "(green %r, white %r)"
            % (blurred, total, pixel(frame, INSIDE[0], INSIDE[1]),
               pixel(frame, INSIDE[0] + 8, INSIDE[1])))

    # ...and outside it the wallpaper is the raw checker, both cells
    green, total = counts(frame, BELOW, lambda p: p[0] <= 20 and p[1] >= 235)
    if green < total * 0.3:
        raise fx.ScenarioError(
            "the green cells below the notification are gone: %d of %d "
            "pixels are green, so the blur leaks outside the surface"
            % (green, total))
    white, total = counts(frame, BELOW, lambda p: p[0] >= 250 and p[2] >= 250)
    if white < total * 0.3:
        raise fx.ScenarioError(
            "the white cells below the notification are gone: %d of %d "
            "pixels are white, so the blur leaks outside the surface"
            % (white, total))

    # The blur is what melted them: without it the checks are back under the
    # same translucent surface
    compositor.ok("set_effects blur 0 0")
    compositor.ok("settle")
    frame = compositor.dump()
    blurred, total = counts(frame, INSIDE,
                            lambda p: BLURRED_RED[0] <= p[0] <= BLURRED_RED[1])
    if blurred > total * 0.2:
        raise fx.ScenarioError(
            "the checks are still melted with the blur off: %d of %d pixels "
            "are in the blurred band" % (blurred, total))


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = os.path.join(directory, "config")
    with open(os.environ["NEW_WM_CONFIG"], "w") as file:
        file.write("layout = tile\nborder = 0\ngaps = 0\nout_gaps = 0\n"
                   "blur = 2 6\n")

    # Asked for by name, not taken from the environment: the two renderers are
    # two claims here, and a suite that runs under `WLR_RENDERER=vulkan` would
    # otherwise check the same one twice
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer="gles2") as compositor:
        with open(compositor.log_path, errors="replace") as file:
            log = file.read()
        if "Loading WLR_RENDERER option: gles2" not in log:
            print("layer_shell_blur: the GLES2 half is skipped, this machine "
                  "did not open that renderer")
            return 0
        run(compositor)

    # dwl has the same capture twice, once per renderer (`vk_layer_shell_blur`),
    # and the second one is not a copy: the Vulkan renderer draws the blur with
    # its own pass and blends in linear light, so a node that is the surface's
    # size and a band that stays under it are two separate claims. Skipped, not
    # failed, where the machine has no Vulkan: the suite is worth running there
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer="vulkan") as compositor:
        with open(compositor.log_path, errors="replace") as file:
            log = file.read()
        if "Loading WLR_RENDERER option: vulkan" not in log:
            print("layer_shell_blur: the Vulkan half is skipped, this machine "
                  "did not open that renderer")
            return 0
        run(compositor)

    print("layer_shell_blur: the backdrop under a translucent layer surface is "
          "blurred, the wallpaper outside it is not, and the blur is what does "
          "the melting — on GLES2 and on Vulkan")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("layer_shell_blur", main))
