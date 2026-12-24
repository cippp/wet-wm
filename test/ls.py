#!/usr/bin/env python3
"""`--ls`: the state file, put back together as a tree.

`$XDG_RUNTIME_DIR/wet/state` is flat: one record per line, the outputs first, then
nine workspaces, then the windows. That shape is right for `grep` and `awk` and
wrong for a person looking at a session, because a window's line names its
workspace and its output but not the screen drawing it, and nine workspaces are
nine lines whichever screen is showing them. `wet --ls` reads that file back and
prints it per screen: the workspace that is on it, and the windows on that screen
and that workspace. It is what `lswt` is used for, without a protocol that has
neither outputs nor workspaces and without talking to the compositor at all.

What this checks is what the tree has to be right about:

* the file is the only input: a session that is not running has no state, and
  `--ls` says so instead of printing an empty tree;
* the windows are grouped by screen and workspace, in the order the file has them
  — the layout's, the master tile first — and the workspace on screen is marked
  and listed even with nothing on it;
* a screen that is off has nothing under it: what it would draw is what turning
  it back on brings, and a list of windows nobody can see is not a state;
* no window is lost and none is listed twice: the tree holds every window the
  file does, exactly once, which is the thing a grouping gets wrong.
"""

import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 300, 200
SECOND = (640, 480)

# No border and no gaps: where a window is drawn does not matter here, but a
# config of this scenario's own does — the names of the workspaces and the rules
# would otherwise come from whatever the person running the tests has in
# ~/.config/wet
CONFIG = """\
layout = tile
border = 0
gaps = 0
"""


def ls(runtime):
    environment = dict(os.environ)
    environment["XDG_RUNTIME_DIR"] = runtime
    return subprocess.run([EXE, "--ls"], capture_output=True, text=True,
                          env=environment, timeout=30)


def expect(condition, message):
    if not condition:
        raise SystemExit("ls: " + message)


def screens(output):
    """The tree as [(screen, [(workspace, [window])])].

    Indentation is the structure: a screen line is flush left, a workspace line
    is indented two (with a `*` on the one on screen), and a window is indented
    four. `--ls` prints those three shapes and nothing else, so this is also the
    check that it does not fall back to `cat`.
    """
    grouped = []
    for line in output.splitlines():
        if line.startswith("    "):
            expect(grouped and grouped[-1][1], "a window with no workspace "
                   "above it: %r" % line)
            grouped[-1][1][-1][1].append(line)
        elif line.startswith("  "):
            expect(grouped, "a workspace with no screen above it: %r" % line)
            grouped[-1][1].append((line, []))
        elif line.strip():
            grouped.append((line, []))
    return grouped


def screen(grouped, name):
    found = [entry for entry in grouped if entry[0].split()[0] == name]
    expect(len(found) == 1, "%s is listed %d times in %r"
           % (name, len(found), [entry[0] for entry in grouped]))
    return found[0]


def workspace(entry, number):
    found = []
    for header, windows in entry[1]:
        words = header.split()
        # `*` for the workspace on screen, `-` for the rest
        if words[0] in ("*", "-"):
            words = words[1:]
        if len(words) >= 2 and words[0] == "workspace" and words[1] == str(number):
            found.append((header, windows))
    expect(len(found) == 1, "workspace %d on %s is listed %d times"
           % (number, entry[0].split()[0], len(found)))
    return found[0]


def current(entry):
    """The mark on the workspace that is on this screen, or None."""
    for header, _ in entry[1]:
        if header.split()[0] == "*":
            return header
    return None


def ids(header, windows):
    return [line.split()[0] for line in windows]


def state_lines(compositor):
    with open(os.path.join(compositor.runtime, "wet", "state")) as file:
        return file.read().splitlines()


def state_windows(compositor):
    """The windows in the order the file has them, which is the layout's."""
    return [line.split()[1] for line in state_lines(compositor)
            if line.startswith("client ")]


def every_window(grouped):
    return [window.split()[0] for entry in grouped
            for _, windows in entry[1] for window in windows]


def main():
    directory = tempfile.mkdtemp()
    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = config

    # Nothing is running: the file is not there, and the answer says that rather
    # than printing a tree of nothing
    result = ls(tempfile.mkdtemp())
    expect(result.returncode != 0, "--ls with no session exits 0")
    expect("no session has written its state" in result.stderr,
           "the answer for no session: %r" % result.stderr)
    expect(result.stdout == "", "the tree of no session: %r" % result.stdout)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # One at a time, each settled before the next arrives: two windows
        # that map together would be in the client list in whichever order they
        # mapped, and the order is what this checks
        for count, colour in ((1, "ff0000"), (2, "0000ff")):
            compositor.spawn_client("%s --size %dx%d --color %s"
                                    % (CLIENT, WIN_W, WIN_H, colour))
            compositor.ok("wait_mapped %d" % count)
            compositor.ok("settle")

        grouped = screens(ls(compositor.runtime).stdout)
        expect(len(grouped) == 1, "one screen, but the tree has %r"
               % [entry[0] for entry in grouped])
        first = screen(grouped, "HEADLESS-1")
        expect(first[0] == "HEADLESS-1 %dx%d at 0,0 enabled" % (WIDTH, HEIGHT),
               "the screen: %r" % first[0])
        expect(len(first[1]) == 1, "one workspace is worth printing, the tree "
               "has %r" % [header for header, _ in first[1]])
        here = current(first)
        expect(here is not None and here.strip().startswith("* workspace 1 "),
               "the workspace on screen: %r" % here)
        header, windows = first[1][0]
        expect("windows 2" in header, "the count on the workspace: %r" % header)
        # The tree does not reorder: the windows are where the file put them,
        # which is where the layout walks them and not where a grouping would
        # find it convenient to put them
        order = state_windows(compositor)
        expect(len(order) == 2, "the state has %r" % order)
        expect(ids(header, windows) == order, "the tree's order is not the "
               "file's: %r, not %r" % (ids(header, windows), order))
        # ...and the focus is a word on one line and not on the other
        focused = [line.split()[1] for line in state_lines(compositor)
                   if line.startswith("client ") and " focused " in line]
        expect(len(focused) == 1, "the state has %d focused windows"
               % len(focused))
        expect([window for window in windows
                if window.split()[0] == focused[0] and "focused" in window],
               "the focused window %r is not the focused line: %r"
               % (focused[0], windows))
        # A window's line says the box it has and the size it asked for, in
        # columns of their own: the tree answers "why is this one that big"
        # without a `cat` of the file
        expect(all(" %dx%d " % (WIN_W, WIN_H) in window for window in windows),
               "the sizes asked for in the tree: %r" % windows)
        expect(all(len(window.split()) >= 7 for window in windows),
               "a window line lost a column: %r" % windows)

        # A second workspace: both of them have windows now, so both are printed,
        # and the mark moves with the session
        compositor.ok("key 2")
        compositor.spawn_client("%s --size %dx%d --color 00ff00"
                                % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 3")
        compositor.ok("settle")
        first = screen(screens(ls(compositor.runtime).stdout), "HEADLESS-1")
        expect(current(first).strip().startswith("* workspace 2 "),
               "the workspace on screen after `key 2`: %r" % current(first))
        header, windows = workspace(first, 2)
        expect(ids(header, windows) == ["3"], "the window on workspace 2: %r"
               % ids(header, windows))
        header, windows = workspace(first, 1)
        expect(sorted(ids(header, windows)) == ["1", "2"], "the windows left "
               "on workspace 1: %r" % ids(header, windows))

        # An empty workspace is still the workspace that is on screen: the tree
        # says which one it is and that it has nothing, instead of omitting it
        compositor.ok("key 3")
        compositor.ok("settle")
        first = screen(screens(ls(compositor.runtime).stdout), "HEADLESS-1")
        header, windows = workspace(first, 3)
        expect(windows == [], "the empty workspace has windows: %r" % windows)
        expect("windows 0" in header, "the count of the empty workspace: %r"
               % header)

        # A window on a second screen: it is under that screen and not under the
        # first one, which is the whole point of the tree over the flat file
        compositor.ok("key 1")
        compositor.ok("add_output %d %d" % SECOND)
        compositor.ok("pointer %d %d" % (WIDTH + 100, 100))
        before = set(state_windows(compositor))
        compositor.spawn_client("%s --size %dx%d --color ffff00"
                                % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 4")
        # `place` is the rule a new window goes through in a session; under the
        # fixture the client picks its own geometry, so the scenario asks for it
        added = set(state_windows(compositor)) - before
        expect(len(added) == 1, "the window that just mapped: %r" % added)
        new = added.pop()
        compositor.ok("place %s" % new)
        compositor.ok("settle")
        grouped = screens(ls(compositor.runtime).stdout)
        expect(len(grouped) == 2, "two screens, but the tree has %r"
               % [entry[0] for entry in grouped])
        second = screen(grouped, "HEADLESS-2")
        expect(second[0] == "HEADLESS-2 %dx%d at %d,0 enabled"
               % (SECOND[0], SECOND[1], WIDTH), "the second screen: %r"
               % second[0])
        header, windows = workspace(second, 1)
        expect(ids(header, windows) == [new], "the window on the second screen: "
               "%r, not %r" % (ids(header, windows), new))
        # The workspace's own count is the file's, and it is three now: the
        # header says what is under it and the whole, so a count over one line
        # does not read as one window
        expect("windows 1 of 3" in header, "the count on a workspace split "
               "across screens: %r" % header)
        header, windows = workspace(screen(grouped, "HEADLESS-1"), 1)
        expect(sorted(ids(header, windows)) == ["1", "2"], "the first screen "
               "kept its own windows: %r" % ids(header, windows))
        expect(sorted(every_window(grouped)) == sorted(state_windows(compositor)),
               "every window once across both screens: %r, not %r"
               % (every_window(grouped), state_windows(compositor)))

        # A screen that is off is drawing nothing: a header, and nothing under
        # it. Its window is not lost — the layout brought it back to the screen
        # that is left — so the tree still holds all four, once each
        compositor.ok("monitor HEADLESS-2 off")
        compositor.ok("settle")
        grouped = screens(ls(compositor.runtime).stdout)
        second = screen(grouped, "HEADLESS-2")
        # The layout has already let go of its box, so only the name and the
        # size are worth asserting: what says it is off is the word
        expect(second[0].startswith("HEADLESS-2 %dx%d at " % SECOND),
               "the screen that was switched off: %r" % second[0])
        expect(second[0].endswith(" disabled"), "the screen that was switched "
               "off: %r" % second[0])
        expect(second[1] == [], "a screen that is off has windows under it: %r"
               % second[1])
        expect(sorted(every_window(grouped)) == sorted(state_windows(compositor)),
               "the windows of the screen that went off: %r, not %r"
               % (every_window(grouped), state_windows(compositor)))

        # An app_id longer than the 127 characters the token used to be read
        # with still comes through: the read stopped inside the token and the
        # rest of the line was the tail of the app_id, so the window vanished
        long_id = "a" * 200
        compositor.spawn_client("%s --size %dx%d --color ffffff --app-id %s"
                                % (CLIENT, WIN_W, WIN_H, long_id))
        compositor.ok("wait_mapped 5")
        compositor.ok("settle")
        result = ls(compositor.runtime)
        expect(result.returncode == 0,
               "ls with a 200-character app_id: %s" % result.stderr)
        expect(long_id in result.stdout,
               "the 200-character app_id did not come through --ls: %r"
               % result.stdout)
        grouped = screens(result.stdout)
        expect(sorted(every_window(grouped)) == sorted(state_windows(compositor)),
               "the long app_id's window is missing from the tree: %r, not %r"
               % (every_window(grouped), state_windows(compositor)))


main()
