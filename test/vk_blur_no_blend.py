#!/usr/bin/env python3
"""On Vulkan the blur runs on the two-pass render pass, and the counter says so.

dwl's `vk_blur_no_blend`: the effects read the composition back from the blend
image, which only the two-pass pass has. The one-pass paths render straight onto
the output image, which the compositor allocated without a sampled usage — there
is no blur there, and `wlr_vk_render_pass` skips the effect and counts it in
`blur_no_blend`. So on Vulkan that counter has to stay 0: a compositor that fell
back to one pass would still draw a picture (a translucent surface over a blurred
backdrop and over a sharp one look nothing alike), but it would be drawing it
without the effect, in silence.

Three assertions, because the counter alone cannot fail in the right way:

* `frame_stats` reports `effect_nodes 1` — the layer surface's blur node exists,
  so "no blur node" is not the reason the counter is zero;
* `blur_no_blend` is 0, which is the scenario's subject;
* the capture: behind the half-blue surface the green and white checks are one
  colour (the blurred backdrop under a translucent surface), where a skipped
  blur would leave both cells of the raw checker showing through.

The scenario is Vulkan's alone: the counter is incremented by the Vulkan renderer
and a GLES2 run would pass it without testing anything. So the compositor is
started with Vulkan asked for by name, and the run checks the log for the
device it opened: a compositor that fell back to GLES2 skips the scenario
instead of passing it.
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

SURFACE_X = WIDTH - MARGIN - SURFACE_W
SURFACE_Y = MARGIN
INSIDE = (SURFACE_X + 20, SURFACE_Y + 20, SURFACE_W - 40, SURFACE_H - 40)

# Half of blue, premultiplied: the compositor reads an ARGB8888 buffer as
# premultiplied, and the test client writes the colour it is given
HALF_BLUE = "00008080"

# Where the blurred checker under the half-blue surface lands: the blur averages
# green and white, and the surface halves what is left
BLURRED = {"red": (55, 75), "green": (120, 135), "blue": (180, 200)}


def stats(compositor):
    values = {}
    for line in compositor.ok("frame_stats"):
        key, value = line.split(" ", 1)
        values[key] = value
    return values


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = os.path.join(directory, "config")
    with open(os.environ["NEW_WM_CONFIG"], "w") as file:
        file.write("layout = tile\nborder = 0\ngaps = 0\nout_gaps = 0\n"
                   "blur = 2 6\n")

    # The environment may ask for another renderer for the rest of the suite;
    # this scenario is about what Vulkan does, so it asks for Vulkan itself.
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                       renderer="vulkan") as compositor:
        compositor.ok("settle")
        compositor.ok("set_wallpaper checker 16 #00ff00 #ffffff")
        reply = compositor.channel.line(
            "spawn_client %s --color %s --size %dx%d --layer-shell"
            " --anchor top-right --margin %d --layer overlay"
            % (CLIENT, HALF_BLUE, SURFACE_W, SURFACE_H, MARGIN))
        compositor.ok("wait_mapped %s" % reply.split()[-1])
        compositor.ok("settle")

        with open(compositor.log_path, errors="replace") as file:
            log = file.read()
        if "Loading WLR_RENDERER option: vulkan" not in log:
            print("vk_blur_no_blend: skipped, this compositor did not open the "
                  "Vulkan renderer on this machine, and the counter below is "
                  "that renderer's alone")
            return 0

        counters = stats(compositor)
        if counters.get("effect_nodes") != "1":
            raise fx.ScenarioError(
                "the layer surface holds %r effect node(s), not its blur: the "
                "counter below would be zero for the wrong reason"
                % counters.get("effect_nodes"))
        if counters.get("blur_no_blend") != "0":
            raise fx.ScenarioError(
                "the Vulkan renderer skipped the blur %s time(s): the pass is "
                "not the two-pass one, which is where the blend image comes from"
                % counters.get("blur_no_blend"))

        frame = compositor.dump()
        x, y, w, h = INSIDE
        melted = 0
        for yy in range(y, y + h):
            for xx in range(x, x + w):
                red, green, blue = pixel(frame, xx, yy)
                if (BLURRED["red"][0] <= red <= BLURRED["red"][1]
                        and BLURRED["green"][0] <= green <= BLURRED["green"][1]
                        and BLURRED["blue"][0] <= blue <= BLURRED["blue"][1]):
                    melted += 1
        if melted < w * h * 0.95:
            raise fx.ScenarioError(
                "the checks behind the surface are not melted by the blur: "
                "%d of %d pixels are in the blurred band (the corners read %r "
                "and %r)" % (melted, w * h, pixel(frame, x, y),
                             pixel(frame, x + 8, y)))

        # A frame later the same thing, so the counter is not a first-frame
        # accident of the swapchain
        compositor.ok("settle")
        counters = stats(compositor)
        if counters.get("blur_no_blend") != "0":
            raise fx.ScenarioError(
                "the blur was skipped after the first frame: blur_no_blend is %s"
                % counters.get("blur_no_blend"))

    print("vk_blur_no_blend: on Vulkan the layer surface's blur draws (the "
          "checks are melted) and the renderer never reports a blur skipped for "
          "a missing blend image")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("vk_blur_no_blend", main))
