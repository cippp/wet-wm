#!/usr/bin/env python3
"""A copy reaches a paste, and the middle button's selection does too.

The globals are the easy half: wlroots creates them and a client stops asking.
The half that was missing is what happens to the source a client offers — the
seat's request is a signal, and if nobody answers it the selection is never
stored. A client then copies "successfully" and every paste in the compositor
reads nothing, which is exactly what a user calls "copy and paste does not
work".

wl-clipboard is the client, because it is the one every session has and the one
that speaks both selections. It reaches the compositor through
wlr-data-control (the protocol a clipboard manager uses, and the one that works
without the focus a serial would need), and that path goes through the same
`wlr_seat_request_set_selection()` a terminal's Ctrl+C does — the handler under
test is the one line that stores the source.

The assertions are one property each:

* a copy of a text is what the paste reads, byte for byte, with no newline
  added and none lost;
* a second copy replaces the first: the seat holds one source, not a list, so a
  paste after two copies reads the second;
* the primary selection is separate from the clipboard — the same two steps, and
  the clipboard's text is still there afterwards;
* and a copy through data-control is not a special case for the primary
  selection: both are the seat's, and both handlers are the same.

The scenario is only registered when wl-clipboard is installed (meson looks for
it), because there is no other client here that speaks these protocols.
"""

import os
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
COPY = os.path.abspath(sys.argv[2])
PASTE = os.path.abspath(sys.argv[3])

WIDTH, HEIGHT = 800, 600

CONFIG = "layout = tile\n"


def write_config(directory):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    return path


def display_name(compositor):
    """The socket the compositor made, as it says in its own log.

    The name is the compositor's to pick (`wl_display_add_socket_auto()`), and a
    scenario that assumed `wayland-0` would pass on a machine where nothing else
    had taken it and fail on one where something had.
    """
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        with open(compositor.log_path, "r", errors="replace") as log:
            match = re.search(r"fx-test: wayland (\S+),", log.read())
        if match is not None:
            return match.group(1)
        time.sleep(0.05)
    raise fx.ScenarioError("the compositor never named its socket: %s"
                           % compositor.log_tail())


class Clipboard:
    """wl-clipboard against the compositor the harness started."""

    def __init__(self, compositor, directory):
        self.directory = directory
        self.count = 0
        self.env = dict(os.environ)
        self.env["XDG_RUNTIME_DIR"] = compositor.runtime
        self.env["WAYLAND_DISPLAY"] = display_name(compositor)

    def run(self, command):
        """The command's exit code and output.

        `wl-copy` forks a process that keeps the selection alive and inherits
        the pipes, so a captured pipe would never close: the output goes to a
        file and the call returns when the one command it started does.
        """
        self.count += 1
        path = os.path.join(self.directory, "run-%d" % self.count)
        with open(path, "w") as out:
            try:
                code = subprocess.run(command, env=self.env,
                                      stdin=subprocess.DEVNULL, stdout=out,
                                      stderr=out, timeout=10).returncode
            except subprocess.TimeoutExpired:
                raise fx.ScenarioError("%s did not finish" % command[0])
        with open(path) as out:
            return code, out.read()

    def copy(self, text, primary=False):
        command = [COPY] + (["--primary"] if primary else []) + [text]
        code, output = self.run(command)
        if code != 0:
            raise fx.ScenarioError("copying %r failed: %s" % (text, output))

    def paste(self, primary=False, what=None):
        command = [PASTE, "--no-newline"] + (["--primary"] if primary else [])
        code, output = self.run(command)
        if code != 0:
            raise fx.ScenarioError("pasting %s failed: %s"
                                   % (what or "the clipboard", output))
        return output


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = write_config(directory)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        clipboard = Clipboard(compositor, directory)

        # A copy is what the paste reads, and a second copy replaces it: the seat
        # keeps one source, so the text after the second one is the text a paste
        # has to find
        clipboard.copy("first text")
        got = clipboard.paste()
        if got != "first text":
            raise fx.ScenarioError("the paste read %r, not the text copied"
                                   % got)
        clipboard.copy("second text")
        got = clipboard.paste()
        if got != "second text":
            raise fx.ScenarioError("a second copy did not replace the first: "
                                   "the paste read %r" % got)

        # The primary selection is its own: the middle button's paste is set by
        # selecting, not by copying, so a copy on one must leave the other alone
        clipboard.copy("middle text", primary=True)
        got = clipboard.paste(primary=True)
        if got != "middle text":
            raise fx.ScenarioError("the primary paste read %r, not the text "
                                   "selected" % got)
        got = clipboard.paste()
        if got != "second text":
            raise fx.ScenarioError("the selection changed the clipboard: the "
                                   "paste read %r" % got)

    print("clipboard: a copy is what the paste reads, and the primary selection "
          "is its own")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("clipboard", main))
