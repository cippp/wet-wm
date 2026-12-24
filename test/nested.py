#!/usr/bin/env python3
"""A session nested on the wayland backend: the mode a person actually runs.

Every other scenario drives the fixture, which is the headless backend and the
control channel — no input, no output of its own, no session code path. This one
starts the compositor the way a session does and puts it inside another one: a
headless `wet` is the parent, and the compositor under test is a window in it,
with `WLR_BACKENDS=wayland`.

That checks the parts the fixture never reaches: the backend autocreate taking a
nested output (WL-1), `wm_input_init()`, the window being drawn into the parent's
scene, and the config's `exec` lines starting a client that connects to the
nested socket. The assertion is at both ends: the nested compositor's own capture
shows the client's red window, and the parent's capture shows the same red where
the nested window is composed — a nested compositor that draws nothing would
pass the first check and fail the second.

Both compositors get a config file of their own, and the parent's is the reason
this paragraph exists: it is a WM like any other, so left alone it reads the one
in `$XDG_CONFIG_HOME` — a developer's config has an `exec` line and a layout, the
parent then holds a terminal as its master tile and the nested window is composed
somewhere else entirely (its red was at x=445, the stack column, not at 0,0). The
fixture's own config is empty, so the parent is the floating layout with one
window and the nested window is where this scenario says it is.
"""

import os
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel, read_ppm

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 200, 150

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)


def wayland_socket(compositor, timeout=10):
    """The socket name the compositor printed, read from its log."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        with open(compositor.log_path, "r", errors="replace") as log:
            match = re.search(r"wayland (\S+),", log.read())
        if match:
            return match.group(1)
        time.sleep(0.02)
    raise fx.ScenarioError("the compositor never printed its socket: %s"
                           % compositor.log_tail())


def pump_dump(compositor, x, y, want, what):
    """The settled frame in which one pixel is what the scenario means."""
    deadline = time.monotonic() + 10
    last = None
    while time.monotonic() < deadline:
        compositor.ok("settle")
        last = compositor.dump("-")
        if pixel(last, x, y) == tuple(want):
            return last
    raise fx.ScenarioError("%s: (%d, %d) never became %r" % (what, x, y, want))


def main():
    directory = tempfile.mkdtemp()
    config = os.path.join(directory, "config")
    # The window starts with the compositor, so this scenario does not need a
    # key or a client channel inside the nested one
    with open(config, "w") as file:
        file.write("exec = %s --size %dx%d --color ff0000\n"
                   % (CLIENT, WIN_W, WIN_H))

    # The parent's config: the defaults, and nothing of the person running the
    # suite. See the note above for what a real one does to the pixels here
    # No bar in the parent: the nested compositor's own output is then the
    # whole surface, at (0, 0), and the same pixel in both captures is the same
    # point of the nested session (a float's bar above it would shift the
    # parent's picture by its height)
    parent_config = os.path.join(directory, "parent-config")
    with open(parent_config, "w") as file:
        file.write("# one floating window, no exec, no bar\n"
                   "titlebar = none\n")
    os.environ["WET_CONFIG"] = parent_config

    # The parent is the fixture: headless, so this can run on a machine with no
    # seat and nothing appears on a person's screen
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as parent:
        nested_control = os.path.join(parent.runtime, "nested.sock")
        env = dict(os.environ)
        env.update({
            "XDG_RUNTIME_DIR": parent.runtime,
            "WAYLAND_DISPLAY": wayland_socket(parent),
            "WLR_BACKENDS": "wayland",
            "UMBRELLA_CONTROL": nested_control,
            "WET_CONFIG": config,
        })
        nested_log = open(os.path.join(directory, "nested.log"), "wb")
        nested = subprocess.Popen([EXE], env=env, stdout=nested_log,
                                  stderr=nested_log)
        try:
            deadline = time.monotonic() + 10
            while not os.path.exists(nested_control):
                if nested.poll() is not None:
                    raise fx.ScenarioError("the nested compositor exited: %s"
                                           % nested_log.name)
                if time.monotonic() > deadline:
                    raise fx.ScenarioError("the nested control socket never "
                                           "appeared")
                time.sleep(0.02)

            channel = fx.Channel(nested_control)
            outputs = [line for line in channel.ok("outputs")
                       if line.startswith("output ")]
            # The wayland backend is what brings this output: the fixture would
            # have the headless one, named HEADLESS-1
            if len(outputs) != 1 or " WL-1 " not in outputs[0]:
                raise fx.ScenarioError("the nested output is %r" % (outputs,))

            deadline = time.monotonic() + 10
            while True:
                try:
                    channel.ok("wait_mapped 1")
                    break
                except fx.ScenarioError as error:
                    if "no client 1" not in str(error) or \
                            time.monotonic() > deadline:
                        raise
                    time.sleep(0.05)
            capture = os.path.join(directory, "nested.ppm")
            channel.ok("dump - %s" % capture)
            frame = read_ppm(capture)
            check_pixel(frame, 100, 75, "the client in the nested compositor",
                        want=RED)
            check_pixel(frame, WIN_W + 40, 100,
                        "the nested compositor's own backdrop", want=BACKGROUND)

            # ...and the same pixels in the parent: the nested surface is
            # composed, not merely mapped somewhere
            # The parent has no red of its own: this pixel is the nested window,
            # drawn by the compositor above and composited here
            pump_dump(parent, 100, 75, RED, "the nested window in the parent")
        finally:
            nested.terminate()
            try:
                nested.wait(timeout=5)
            except subprocess.TimeoutExpired:
                nested.kill()
            nested_log.close()

    print("nested: a session on the wayland backend draws its client in the parent")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("nested", main))
