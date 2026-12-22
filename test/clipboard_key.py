#!/usr/bin/env python3
"""A copy from the focused client, with the serial a key gave it.

`test/clipboard.py` drives the clipboard through wl-clipboard, which speaks
wlr-data-control — the protocol a clipboard manager uses, and the one that needs
no serial because it is not the keyboard's. The path a person takes is the other
one: a terminal that receives Ctrl+C calls `wl_data_device.set_selection`, and
the compositor only accepts it with a serial it gave *that* client in an input
event. Both end in the same handler (`request_set_selection`), but a client with
no serial, or a compositor that hands out serials the check refuses, is a copy
that silently does nothing — and there is no clipboard manager to notice.

So the client copies itself. `test-toplevel` grew a `copy <text>` command: it
keeps the serial of the last key it was sent, offers the text as `text/plain`,
and calls `set_selection` with that serial, exactly as a terminal does. The
scenario gives it a key (`key_send`, which is a real keyboard event to the seat
and not a shortcut), then copies, then reads the clipboard back with `wl-paste`
— a different client, so the text has to have travelled through the seat.

* the first copy is what a paste reads, byte for byte;
* a second key and a second copy replace it — the seat holds one source, and a
  stale serial from the first key would not be the one a real client quotes;
* and the paste still works after the source was replaced, which is what a
  clipboard that leaks its source would fail.

Mutations caught: `key_send` not sent before the copy (the client refuses: it has
no serial, and the reply says so), and the serial taken from the wrong event
(passing 0 is what the client does without one, and wlroots rejects it).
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

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])
PASTE = os.path.abspath(sys.argv[3])

WIDTH, HEIGHT = 800, 600

# A key the compositor sends to the focused surface: any keycode would do, and
# 38 is the one xkb calls `a`
KEYCODE = 38

CONFIG = "layout = tile\n"


def display_name(compositor):
    """The socket the compositor made, as its log says (`wayland-0` is not a
    promise: it is whatever was free)."""
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        with open(compositor.log_path, "r", errors="replace") as log:
            match = re.search(r"wayland (\S+),", log.read())
        if match is not None:
            return match.group(1)
        time.sleep(0.05)
    raise fx.ScenarioError("the compositor never named its socket: %s"
                           % compositor.log_tail())


def paste(compositor, directory, count):
    """What wl-paste reads, as another client of the same compositor."""
    env = dict(os.environ)
    env["XDG_RUNTIME_DIR"] = compositor.runtime
    env["WAYLAND_DISPLAY"] = display_name(compositor)
    path = os.path.join(directory, "paste-%d" % count)
    with open(path, "w") as out:
        code = subprocess.run([PASTE, "--no-newline"], env=env,
                              stdin=subprocess.DEVNULL, stdout=out, stderr=out,
                              timeout=10).returncode
    with open(path) as out:
        text = out.read()
    if code != 0:
        raise fx.ScenarioError("pasting failed: %s" % text)
    return text


def copy(compositor, text):
    """Asks the client to copy, once it has a serial from the key. The
    compositor's commit wait can answer on an earlier commit the client had in
    flight, so the control command can reach the client before the key event
    does; the client's refusal names that and the command is asked again."""
    deadline = time.monotonic() + 5
    while True:
        try:
            compositor.client_command("copy %s" % text)
            return
        except fx.ScenarioError as error:
            if "has had no input event to take a serial from" not in str(error):
                raise
            if time.monotonic() > deadline:
                raise
        time.sleep(0.01)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # The key colour is what a key press paints: the repaint it causes is
        # the proof that the event (and its serial) reached the client, and
        # `commit` is how the scenario waits for it — the copy command travels
        # on the control socket and would otherwise be handled before the key,
        # which arrives on the Wayland one. The wait is armed before the key goes
        # out, so the repaint cannot slip between it and the reply
        compositor.spawn_client("%s --size 300x200 --color ff0000"
                                " --key-color 00ff00" % CLIENT, control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("focus 1")

        compositor.ok("key_send %d commit" % KEYCODE)
        copy(compositor, "hello from the keyboard")
        first = paste(compositor, directory, 1)
        if first != "hello from the keyboard":
            raise fx.ScenarioError("the paste read %r, not the text the client "
                                   "copied" % first)

        # A second key, and a second copy: the seat keeps one source
        compositor.ok("key_send %d commit" % KEYCODE)
        copy(compositor, "second text")
        second = paste(compositor, directory, 2)
        if second != "second text":
            raise fx.ScenarioError("a second copy did not replace the first: "
                                   "the paste read %r" % second)

    print("clipboard_key: a focused client's copy, with a key's serial, is what "
          "a paste reads")


sys.exit(fx.run("clipboard_key", main))
