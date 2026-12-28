#!/usr/bin/env python3
"""The live session file: `$XDG_RUNTIME_DIR/wet/session` is an input.

`state` is the output-only view of the session; `session` is the working side of
it, written by the compositor and read back. A line is changed the way a shell
changes one — `sed` on a workspace's `layout`, `mfact` or `nmaster`, or on a
client's `workspace`, `output` or `layout` — and the compositor applies it when
the file is written (the inotify watch; `test/watch_fast.py` times it), without
a socket or Python.

What this checks:

* the file describes every workspace and client, and the compositor's own write
  is not read back as an edit;
* changing `mfact` or `nmaster` lays the windows out again: the boxes in `state`
  change, not only the workspace line;
* switching a workspace's layout from `tile` to `float` and back works on a line;
* a client's `workspace` moves it there (with the workspace window counts), its
  `layout` floats it, and its `output` moves it to another headless output;
* a line that does not read is refused with a message in the log and the screen
  stays as it was, and the next valid save applies.

What it catches: a watcher that only checks `settings` (the session edits do
nothing), a parser that applies half a bad file, a `session_write()` that rewrites
on every tick (the stamp changes without an edit), and client changes that update
the file but not the layout.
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
WIN_W, WIN_H = 300, 200

CONFIG = """\
layout = tile
gaps = 0
border = 0
out_gaps = 0
new_window = bottom
titlebar = none
"""


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError("session_watch: " + message)


def path(compositor, name):
    return os.path.join(compositor.runtime, "wet", name)


def read(compositor, name):
    with open(path(compositor, name)) as file:
        return file.read()


def write(compositor, name, text):
    with open(path(compositor, name), "w") as file:
        file.write(text)


def edit(compositor, old, new):
    """What a shell does: change one whole line and write the file."""
    lines = read(compositor, "session").splitlines()
    expect(old in lines, "the session has no %r: %s" % (old, lines))
    lines = [new if line == old else line for line in lines]
    write(compositor, "session", "\n".join(lines) + "\n")


def stamp(compositor):
    info = os.stat(path(compositor, "session"))
    return info.st_mtime_ns, info.st_size


def wait_state(compositor, predicate, what, timeout=10):
    deadline = time.monotonic() + timeout
    state = ""
    while time.monotonic() < deadline:
        state = read(compositor, "state")
        if predicate(state.splitlines()):
            return state.splitlines()
        time.sleep(0.05)
    raise fx.ScenarioError("session_watch: %s: state stayed %s"
                           % (what, "\n".join(state.splitlines())))


def workspace(lines, number):
    for line in lines:
        if line.startswith("workspace %d " % number):
            return line
    raise fx.ScenarioError("session_watch: no workspace %d: %s"
                           % (number, lines))


def client(lines, ident):
    for line in lines:
        if line.startswith("client %d " % ident):
            return line
    raise fx.ScenarioError("session_watch: no client %d: %s" % (ident, lines))


def box(lines, ident):
    fields = client(lines, ident).split()
    at = fields.index("geom")
    x, y = fields[at + 1].split(",")
    width, height = fields[at + 2].split("x")
    return int(x), int(y), int(width), int(height)


def widths(lines):
    return sorted(box(lines, ident)[2] for ident in (1, 2))


def heights(lines):
    return sorted(box(lines, ident)[3] for ident in (1, 2))


def main():
    directory = tempfile.mkdtemp()
    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = config

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff0000"
                                % (CLIENT, WIN_W, WIN_H))
        compositor.spawn_client("%s --size %dx%d --color 0000ff"
                                % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")

        # The file is there with both windows and every workspace, and its
        # header says what the lines mean
        text = read(compositor, "session")
        expect(text.startswith("# wet session:"),
               "the session header: %r" % text[:80])
        lines = text.splitlines()
        for number in range(1, 10):
            expect("workspace %d layout tile mfact 55 nmaster 1" % number
                   in lines,
                   "workspace %d is missing from the session: %s"
                   % (number, lines))
        for ident in (1, 2):
            expect("client %d workspace 1 output HEADLESS-1 layout tile"
                   % ident in lines,
                   "client %d is missing from the session: %s"
                   % (ident, lines))

        # No loop: the watcher ignores the compositor's own write
        before = stamp(compositor)
        time.sleep(1.5)
        expect(stamp(compositor) == before,
               "the session file was rewritten without an edit: %r, then %r"
               % (before, stamp(compositor)))

        # mfact on the workspace line: the layout reads it, so the boxes in
        # `state` are 560 and 240 wide, not only the workspace line changed
        edit(compositor, "workspace 1 layout tile mfact 55 nmaster 1",
             "workspace 1 layout tile mfact 70 nmaster 1")
        state = wait_state(compositor,
                           lambda lines: "mfact 70" in workspace(lines, 1),
                           "workspace 1 mfact 70")
        expect("workspace 1 - tile mfact 70 nmaster 1 windows 2"
               in state, "the workspace after mfact 70: %s"
               % workspace(state, 1))
        expect(widths(state) == [240, 560],
               "the tiles after mfact 70: %s"
               % [client(state, i) for i in (1, 2)])

        # nmaster on a line: two masters stack in full-width rows
        edit(compositor, "workspace 1 layout tile mfact 70 nmaster 1",
             "workspace 1 layout tile mfact 70 nmaster 2")
        state = wait_state(compositor,
                           lambda lines: "nmaster 2" in workspace(lines, 1),
                           "workspace 1 nmaster 2")
        expect(widths(state) == [800, 800]
               and heights(state) == [300, 300],
               "the tiles after nmaster 2: %s"
               % [client(state, i) for i in (1, 2)])

        # layout on a line: float and back to tile, with the boxes following
        edit(compositor, "workspace 1 layout tile mfact 70 nmaster 2",
             "workspace 1 layout float mfact 70 nmaster 2")
        state = wait_state(compositor,
                           lambda lines: "workspace 1 - float " in
                           workspace(lines, 1),
                           "workspace 1 layout float")
        expect("float mfact 70 nmaster 2 windows 2" in workspace(state, 1),
               "the workspace after layout float: %s"
               % workspace(state, 1))
        edit(compositor, "workspace 1 layout float mfact 70 nmaster 2",
             "workspace 1 layout tile mfact 70 nmaster 2")
        state = wait_state(compositor,
                           lambda lines: "workspace 1 - tile " in
                           workspace(lines, 1),
                           "workspace 1 layout tile again")
        expect(widths(state) == [800, 800]
               and heights(state) == [300, 300],
               "the tiles after layout tile again: %s"
               % [client(state, i) for i in (1, 2)])

        # A client's workspace: the window moves, and both workspace counts
        # follow it
        edit(compositor, "client 1 workspace 1 output HEADLESS-1 layout tile",
             "client 1 workspace 2 output HEADLESS-1 layout tile")
        state = wait_state(compositor,
                           lambda lines: client(lines, 1).split()[3] == "2",
                           "client 1 on workspace 2")
        expect("workspace 1 - tile mfact 70 nmaster 2 windows 1"
               in state, "workspace 1 after moving client 1: %s"
               % workspace(state, 1))
        expect("workspace 2 - tile mfact 55 nmaster 1 windows 1"
               in state, "workspace 2 after moving client 1: %s"
               % workspace(state, 2))
        edit(compositor, "client 1 workspace 2 output HEADLESS-1 layout tile",
             "client 1 workspace 1 output HEADLESS-1 layout tile")
        state = wait_state(compositor,
                           lambda lines: client(lines, 1).split()[3] == "1",
                           "client 1 back on workspace 1")
        expect("windows 2" in workspace(state, 1)
               and "windows 0" in workspace(state, 2),
               "the workspace counts after the move back: %s / %s"
               % (workspace(state, 1), workspace(state, 2)))

        # A client's layout: client 2 floats at its own size, the tiled window
        # gets the screen
        edit(compositor, "client 2 workspace 1 output HEADLESS-1 layout tile",
             "client 2 workspace 1 output HEADLESS-1 layout float")
        state = wait_state(compositor,
                           lambda lines: " float " in client(lines, 2),
                           "client 2 float")
        expect(box(state, 2)[2:] == (WIN_W, WIN_H),
               "the floating client's size: %s" % client(state, 2))
        expect(box(state, 1)[2:] == (WIDTH, HEIGHT),
               "the tiled client after client 2 floated: %s"
               % client(state, 1))

        # A second output, and the client line moves client 2 there
        reply = compositor.ok("add_output 400 300")
        second = [line for line in reply
                  if line.startswith("output ")][0].split()[1]
        compositor.ok("settle")
        edit(compositor,
             "client 2 workspace 1 output HEADLESS-1 layout float",
             "client 2 workspace 1 output %s layout float" % second)
        state = wait_state(compositor,
                           lambda lines: "output %s " % second
                           in client(lines, 2),
                           "client 2 on the second output")
        x, _, width, _ = box(state, 2)
        expect(x >= WIDTH and x + width <= WIDTH + 400,
               "the float on the second output: %s" % client(state, 2))

        # A line that does not read: reported once, nothing moves, and the
        # next valid save applies
        write(compositor, "session",
              read(compositor, "session").replace(
                  "workspace 1 layout tile mfact 70 nmaster 2",
                  "workspace 1 layout nonsense mfact 70 nmaster 2"))
        deadline = time.monotonic() + 10
        log = ""
        while time.monotonic() < deadline:
            with open(compositor.log_path, errors="replace") as file:
                log = file.read()
            if "session changed, keeping what is on screen" in log:
                break
            time.sleep(0.05)
        else:
            raise fx.ScenarioError("session_watch: the bad line was not "
                                   "reported: %s" % log[-300:])
        expect("workspace 1 - tile " in workspace(
            read(compositor, "state").splitlines(), 1),
            "a bad session line moved the workspace layout")
        expect("nonsense" in read(compositor, "session"),
               "a bad session line was rewritten away")
        write(compositor, "session",
              read(compositor, "session").replace(
                  "workspace 1 layout nonsense mfact 70 nmaster 2",
                  "workspace 1 layout tile mfact 60 nmaster 2"))
        state = wait_state(compositor,
                           lambda lines: "mfact 60" in workspace(lines, 1),
                           "workspace 1 mfact 60 after the fix")
        expect("nonsense" not in read(compositor, "session"),
               "the fixed session was not written back")

        # `close` on a client line: the request is made once and the canonical
        # write takes the word back out, so the next tick does not ask again
        # (the test client ignores xdg close, so the line stays until it dies)
        line = "client 2 workspace 1 output %s layout float" % second
        expect(line in read(compositor, "session").splitlines(),
               "client 2's session line before close: %s"
               % read(compositor, "session").splitlines())
        edit(compositor, line, line + " close")
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if line in read(compositor, "session").splitlines():
                break
            time.sleep(0.05)
        else:
            raise fx.ScenarioError(
                "session_watch: the close word was not consumed: %s"
                % read(compositor, "session"))

    print("session_watch: workspace lines and client lines move the live session")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("session_watch", main))
