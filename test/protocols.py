#!/usr/bin/env python3
"""What a terminal is offered before it draws, and what it can ask for.

foot opens with a warning per protocol the compositor does not have — the first
lines of a fresh window are "compositor does not implement the xdg-toplevel-icon
protocol", "... the XDG system bell protocol", "... server-side cursors",
"fractional scaling", "text input ... IME will be disabled" — and every one of
them is a global that was never created, not a feature that was missing. This is
the list it asks for, and what each one is here:

* `xdg_activation_v1` — a window asks to be brought forward, and the answer is
  the focus. The only one of the six with a policy, so the only one a scenario
  can watch: a second window with the control channel asks, and `focused` says
  whether it worked.
* `wp_viewporter` — what fractional scaling is drawn through: foot checks for it
  *and* `wp_fractional_scale_manager_v1` and calls either one missing "fractional
  scaling not implemented".
* `wp_cursor_shape_manager_v1` — the pointer's shape by name instead of a cursor
  per client. A session's business: the fixture has no cursor to set.
* `xdg_toplevel_icon_manager_v1` — a window's icon, for a bar this compositor
  does not have. The global is the whole answer a client needs.
* `zwp_text_input_manager_v3` — a client's input fields, told which surface the
  keyboard went to. No input method is connected, so nothing is composed.
* `xdg_system_bell_v1` — a window rings the bell; there is no sound here.

The assertions:

* every one of the six is in the globals the test client printed
  (`--log-globals`), which is the same list foot read before it warned: a
  compositor that loses one gets its warning back, and the assertion names it;
* a window that asks to be activated takes the focus (`focused` goes from 1 to
  2), which is what putting the six there was worth for the one of them with
  behaviour;
* a window on another workspace is not brought forward: the focus stays where
  the person left it — an activation that stole the screen under someone typing
  would be the worse half of having the protocol. It is not dropped either: the
  window is marked urgent and the infobar's cell is what offers the move (checked
  in `test/infobar.py`, which has a bar; here the focus is the assertion).

The mutation is one line either way: with a `*_init()` call taken out of
`main.c` its interface is missing from the printed globals and the first
assertion names it; with `handle_request_activate()` not calling
`wm_set_focus()` the focus never leaves the first window.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

# The globals and what each is, for the failure message: a missing one is read
# in foot's first line, not here
GLOBALS = {
    "xdg_activation_v1": "the activation",
    "wp_viewporter": "the viewporter fractional scaling draws through",
    "wp_cursor_shape_manager_v1": "the cursor shapes",
    "xdg_toplevel_icon_manager_v1": "the window icons",
    "zwp_text_input_manager_v3": "the text input",
    "xdg_system_bell_v1": "the bell",
}

CONFIG = "layout = tile\n"


def globals_seen(compositor):
    """The interface names the test client was offered, in registry order."""
    with open(compositor.log_path, "r", errors="replace") as log:
        lines = [line for line in log.read().splitlines()
                 if "umbrella: global " in line]
    return [line.split("umbrella: global ", 1)[1].split()[0] for line in lines]


def focused(compositor):
    """The window with the focus, off the channel's own answer."""
    reply = compositor.ok("focused")
    if len(reply) != 1 or not reply[0].startswith("focused "):
        raise fx.ScenarioError("focused answered %r" % (reply,))
    return int(reply[0].split()[1])


def wait_focused(compositor, want, what):
    """`focused` is the compositor's answer to something asynchronous, so the
    scenario asks until it is the one it means."""
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        got = focused(compositor)
        if got == want:
            return
        compositor.ok("settle")
    raise fx.ScenarioError("%s: the focus is on client %d, expected %d"
                           % (what, focused(compositor), want))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # Red first: it is the window that will be activated *from*, and the one
        # whose log names the globals
        compositor.spawn_client("%s --size 300x200 --color ff0000 "
                                "--log-globals" % CLIENT)
        compositor.ok("wait_mapped 1")
        # Blue second, with the channel: it is the one that asks to be brought
        # forward, and it has the focus because it mapped last
        compositor.spawn_client("%s --size 300x200 --color 0000ff"
                                % CLIENT, control=True)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")

        seen = globals_seen(compositor)
        for interface, what in GLOBALS.items():
            if interface not in seen:
                raise fx.ScenarioError("%s (%s) is not offered: %s"
                                       % (interface, what, seen))

        wait_focused(compositor, 2, "the window that mapped last")

        # The focus goes to the red one, and the blue one asks for it back
        compositor.ok("focus 1")
        wait_focused(compositor, 1, "`focus 1`")
        compositor.client_command("activate")
        wait_focused(compositor, 2, "the activation")

        # The same ask from a window on another workspace: it is not shown, so
        # it is not brought forward, and the focus stays on the red one
        compositor.ok("key super+shift+2")
        wait_focused(compositor, 1, "the blue window sent to workspace 2")
        compositor.client_command("activate")
        compositor.ok("settle")
        compositor.ok("settle")
        if focused(compositor) != 1:
            raise fx.ScenarioError("an activation from workspace 2 took the "
                                   "focus: client %d" % focused(compositor))

    print("protocols: the six globals foot asks for, and the activation behind "
          "one of them")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("protocols", main))
