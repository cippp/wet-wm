#!/usr/bin/env python3
"""A window's state reaches `state` when it changes, and not at the next change.

`$XDG_RUNTIME_DIR/wet/state` is what a bar reads to draw a window: the maximize
button pressed, the title bar gone. The file is written by `arrange()`, which is
where a layout change, a new window and a workspace switch arrive — and a window
that goes back to normal is laid out again, so it lands there too. Maximize and
fullscreen are the other two states, and they keep the box the window was given
instead of joining a layout: nothing in that path called `arrange()`, so the file
went on saying `normal` until something unrelated happened (a window mapping, a
workspace switch, a close), and a bar had a button that did nothing.

The assertion is the file alone: the command is sent and the file is read, with no
other event in between, so a write that only happens on some later change is a
failure. Each transition is the opposite of the one before it — normal, maximized,
fullscreen, maximized again, normal — because a file that never changes and a file
that changes every time both have to be told apart.

The way out is the other half: a window the layout places takes its box from
`arrange()`, and the saved box is for the ones it does not (a floating window, or
one on a workspace laid out floating). Asking the saved box first was a configure
`arrange()` undid in the same pass — the client was finally told the size it
already had, so it had nothing to commit, and the ack `place()` waits for never
came: the channel's answer to the key was never sent, which is how this was found
(unmaximizing froze every command behind it).

The mutation is the `runtime_changed()` at the end of `client_set_state()`: without
it the first read still says `normal` and the scenario times out. Reverting the
saved-box condition instead hangs the channel, and a scenario that never gets an
answer is a failure too.

A state is not a setting: `settings` is the live file a session reads back, and a
maximize has no reason to rewrite it — the bytes would be the same and the moment
would not, which is a change anyone watching that file sees. The file is read
before the first maximize and after it, and the mutation is that state write going
back through `runtime_changed()`.
"""

import os
import re
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 200, 150

CONFIG = "border = 4\nlayout = tile\n"

# The state word, then the box the window has (a file from an older build has
# none) and the names
STATE = re.compile(r"^client (\d+) .* (normal|maximized|fullscreen)"
                   r" (?:geom -?\d+,-?\d+ \d+x\d+ wanted \d+x\d+ )?app_id ")


def read_state(compositor, client):
    """The state word on the client's line, or None while it is not there."""
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        for line in file.read().splitlines():
            match = STATE.match(line)
            if match is not None and int(match.group(1)) == client:
                return match.group(2)
    return None


def read_settings(compositor):
    """The live settings file: its bytes and the moment it was written."""
    path = os.path.join(compositor.runtime, "wet", "settings")
    with open(path, "rb") as file:
        written = os.stat(path).st_mtime_ns
        return file.read(), written


def expect(compositor, client, want, what):
    """Polls the file only: any other command could be what wrote it."""
    deadline = time.monotonic() + 10
    seen = None
    while time.monotonic() < deadline:
        seen = read_state(compositor, client)
        if seen == want:
            return
    raise fx.ScenarioError("%s: the state says %r, expected %r"
                           % (what, seen, want))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff0000"
                                % (CLIENT, WIN_W, WIN_H), control=True)
        compositor.ok("wait_mapped 1")
        expect(compositor, 1, "normal", "the window that just mapped")
        settings = read_settings(compositor)

        # Super+Shift+m, and the file alone says so
        compositor.ok("key super+shift+m")
        expect(compositor, 1, "maximized", "a maximized window")

        # Fullscreen is the larger state, and it keeps what it left for the way
        # back — the file says which one is on screen now
        compositor.ok("key super+shift+f")
        expect(compositor, 1, "fullscreen", "a fullscreen window")
        if read_settings(compositor) != settings:
            raise fx.ScenarioError("maximize and fullscreen rewrote the settings "
                                   "file: a state is not a setting")
        compositor.ok("key super+shift+f")
        expect(compositor, 1, "maximized", "the window back from fullscreen")

        compositor.ok("key super+shift+m")
        expect(compositor, 1, "normal", "the window back from maximize")

        # The client's own request in a tile: nothing, the tile's box is the
        # layout's and the client decides nothing about it
        compositor.client_command("maximize on")
        expect(compositor, 1, "normal", "a tiled window the client maximized")
        # A float's box is its own, so the same request is taken there
        compositor.ok("key super+f")
        compositor.client_command("maximize on")
        expect(compositor, 1, "maximized", "the float the client maximized")
        compositor.client_command("maximize off")
        expect(compositor, 1, "normal", "the float the client unmaximized")

    print("state_maximize: maximize and fullscreen are in the state file when "
          "they happen")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("state_maximize", main))
