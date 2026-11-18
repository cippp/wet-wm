#!/usr/bin/env python3
"""The clipboard, both ways, between the two shells.

A session has Wayland clients and X11 ones, and the clipboard is one: what is
copied in one is what is pasted in the other. Nobody here implements that bridge —
wlroots' Xwayland keeps both a data source and an X selection owner, and the two
clients in this scenario are the ones a person would use: `wl-copy`/`wl-paste` on
the Wayland side, `xclip` on the X11 one.

Two properties, one direction each:

* what a Wayland client copies, an X11 client pastes: `wl-copy` sets the seat's
  selection, the xwm claims X's CLIPBOARD with its own window, and `xclip -o` reads
  it back;
* what an X11 client copies, a Wayland client pastes: `xclip` takes the X
  selection, the xwm turns the incoming transfer into a data source, and
  `wl-paste` reads that.

What the scenario found, and why it starts an xterm first: wlroots refuses to hand
the selection to an X11 client unless a **focused X11 window** exists (`denying
read access to selection (CLIPBOARD): no xwayland surface focused`) — an X client
with no window of its own is not allowed to read the Wayland clipboard. That is a
policy of the fork, not of this WM, and it is why the terminal is here at all.

The other thing it pins is the start order: Xwayland runs with the compositor
(not lazily) precisely so that a Wayland copy made before the first X11 client
connected is still there for it — the xwm only hears about a Wayland selection
from the seat's change event, and a server that is not running has no xwm to hear
it.

Mutations: `wlr_xwayland_set_seat()` dropped from `main.c` (neither direction
works — the xwm never gets the seat, so it never claims the selection and never
sees the seat's own).

Skipped when the machine has no Xwayland, xterm, xclip or wl-clipboard.
"""

import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600

CONFIG = "layout = tile\n"

FROM_WAYLAND = "hello from wayland"
FROM_X11 = "hello from x11"

# A terminal that stays up and does nothing: the focused X11 window wlroots wants
# before it lets an X11 client read the Wayland clipboard
KEEP = """\
#!/bin/sh
cat > /dev/null
"""


def session_names(compositor):
    """The two names the clients need: X's display and the Wayland socket.

    Both are the compositor's own (`xwayland` on the channel, and the line it
    prints at startup for the harness), and neither is in this process's
    environment: wet sets `DISPLAY` for the programs it starts, not for its
    parent.
    """
    display = compositor.ok("xwayland")[0].split()[1]
    with open(compositor.log_path) as file:
        line = [line for line in file if line.startswith("wet: wayland ")][-1]
    # `wet: wayland wayland-0, control /tmp/...`
    wayland = line.split()[2].rstrip(",")
    return display, wayland


def run(program, args, env, stdin=None, timeout=20):
    result = subprocess.run([program] + args, input=stdin, env=env,
                            capture_output=True, timeout=timeout)
    if result.returncode != 0:
        raise fx.ScenarioError("%s failed: %s"
                               % (program, result.stderr.decode().strip()))
    return result.stdout


def copy_from_wayland(program, env, text):
    """`wl-copy` stays alive as the selection's owner: it is started and left,
    and the paste is what proves it owns it."""
    process = subprocess.Popen([program], stdin=subprocess.PIPE, env=env,
                               stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL)
    process.stdin.write(text.encode())
    process.stdin.close()
    return process


def copy_from_x11(program, env, text):
    # One loop: the selection is served as many times as it is asked for, and the
    # process goes when this scenario is done with it
    process = subprocess.Popen([program, "-selection", "clipboard", "-loops",
                                "1"], stdin=subprocess.PIPE, env=env,
                               stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL)
    process.stdin.write(text.encode())
    process.stdin.close()
    return process


def main():
    for program in ("Xwayland", "xterm", "xclip", "wl-copy", "wl-paste"):
        if shutil.which(program) is None:
            print("xwayland_clipboard: skipped, %s is not on this machine"
                  % program)
            return

    directory = tempfile.mkdtemp()
    keep = os.path.join(directory, "keep.sh")
    with open(keep, "w") as file:
        file.write(KEEP)
    os.chmod(keep, 0o755)

    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("xterm -T wetx11 -fa monospace -fs 12 -e %s"
                                % keep)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")

        display, wayland = session_names(compositor)
        base = dict(os.environ, XDG_RUNTIME_DIR=compositor.runtime)
        x_env = dict(base, DISPLAY=display)
        w_env = dict(base, WAYLAND_DISPLAY=wayland)

        # Wayland -> X11
        owner = copy_from_wayland("wl-copy", w_env, FROM_WAYLAND)
        # The selection is set when the compositor has it, which is a round trip
        # after the copy: the paste is what waits for it, so a moment here keeps
        # the two from racing, and the assertion says what arrived
        got = None
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            time.sleep(0.05)
            result = subprocess.run(["xclip", "-selection", "clipboard", "-o"],
                                    env=x_env, capture_output=True, timeout=20)
            if result.returncode == 0 and result.stdout:
                got = result.stdout.decode()
                break
            time.sleep(0.05)
        if got != FROM_WAYLAND:
            raise fx.ScenarioError("the X11 client read %r, expected %r"
                                   % (got, FROM_WAYLAND))

        # X11 -> Wayland
        owner_ = copy_from_x11("xclip", x_env, FROM_X11)
        got = None
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            result = subprocess.run(["wl-paste", "--no-newline"], env=w_env,
                                    capture_output=True, timeout=20)
            if result.returncode == 0 and result.stdout.decode() == FROM_X11:
                got = result.stdout.decode()
                break
            time.sleep(0.05)
        if got != FROM_X11:
            raise fx.ScenarioError("the Wayland client read %r, expected %r"
                                   % (result.stdout.decode(), FROM_X11))

        for process in (owner, owner_):
            process.terminate()

    print("xwayland_clipboard: the clipboard crosses the two shells, both ways")


sys.exit(fx.run("xwayland_clipboard", main))
