#!/usr/bin/env python3
"""A client with two windows has one text field, and it follows the keyboard.

text-input-v3 is the client's half of an input method: the field announces
itself, and the compositor tells it which surface the keyboard is on. The field
belongs to the *client*, not to a surface, so a program that opens a second
window (a menu item that opens a dialog, which is how Firefox's About window is
reached) has one field that moves from the first surface to the second.

The protocol asks for `leave` before `enter`: a field that is told to enter a
surface while it is still on another has two of them, and wlroots refuses the
second enter outright (`assert(text_input->focused_surface == NULL)`), which is
the whole compositor going down with an abort. Nothing in the pixels can show
that — a client that never hears about the second surface still draws — so the
client prints both events and the scenario reads the order:

* the first window takes the focus as it maps: one `enter`, no `leave`;
* the second window of the same program maps and takes the focus: `leave` for
  the first surface, then `enter` for the second;
* and back, with `focus 1`: `leave` and `enter` again, so a compositor that
  only handles the first move is not enough.

The client is one connection (`--second-window`, made by the `second` command),
which is what makes the two windows one client. Two processes would be two
clients, each with its own field, and nothing would move between them.

Mutations caught: no `leave` before `enter` (the compositor aborts on wlroots'
assert, so the next channel command fails), an `enter` that is never sent at all
(the log stays short), and a `leave` sent to a field the focus never left (the
event arrives for the wrong surface, which the log's order shows).
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

# A tiling layout, so a window that maps is placed and takes the focus
CONFIG = "border = 4\ngaps = 0\nshadow = 0\nlayout = tile\n"


def events(compositor):
    """Every text input event the client printed, in the order it arrived."""
    with open(compositor.log_path, "r", errors="replace") as log:
        return [line.split("text input ", 1)[1].strip()
                for line in log.read().splitlines() if "text input " in line]


def expect(compositor, want, what):
    """Waits for the events to reach `want`: they travel on the client's own
    socket, so the compositor's reply to the command before them says nothing
    about whether the client has read them yet."""
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        seen = events(compositor)
        if seen == want:
            return
        if len(seen) > len(want):
            break
        compositor.ok("settle")
    raise fx.ScenarioError("%s: the field was told %r, expected %r: %s"
                           % (what, events(compositor), want,
                              compositor.log_tail()))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["NEW_WM_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff0000 "
                                "--text-input --second-window 0000ff"
                                % CLIENT, control=True)
        compositor.ok("wait_mapped 1")

        # The window that mapped has the keyboard, and its field is told so
        expect(compositor, ["enter"], "the first window")

        # The same program opens a second window: the field leaves the first
        # surface before it enters the second, and the compositor stays up
        compositor.client_command("second")
        compositor.ok("wait_mapped 2")
        expect(compositor, ["enter", "leave", "enter"], "the second window")

        # The window that took the focus is the second one, not the first
        reply = compositor.channel.command("focused")
        if "focused 2" not in reply:
            raise fx.ScenarioError("the focus after the second window: %r"
                                   % reply.strip())

        # And back: the move is not a one-way street the code could special-case
        compositor.ok("focus 1")
        expect(compositor, ["enter", "leave", "enter", "leave", "enter"],
               "the first window again")

    print("text_input_focus: the field follows the keyboard between two "
          "windows of one client")


sys.exit(fx.run("text_input_focus", main))
