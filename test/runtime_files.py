#!/usr/bin/env python3
"""The two files in the runtime directory: `state` and `settings`.

A session has a state and a set of settings, and both were only visible through
the control channel — one command at a time, and only while the session is
running. `$XDG_RUNTIME_DIR/wet/state` says what is happening now and
`.../settings` says what the compositor is configured with, so a bar, a script
or `cat` sees the whole of it. The properties this checks are the ones that make
the files worth having:

* the state has a fixed shape: a record per line, the first word naming what the
  line is, the free text (a title) last, and the order fixed — so a scenario
  reads the lines instead of searching them;
* a window on another workspace is still a window of that workspace: switching
  changes the workspace on screen and not the one each window is on;
* the settings follow the channel: `gaps 20` and `set_effects blur 3 8` are what
  the file says afterwards, because it describes the compositor and not the file
  it read at startup;
* the settings file is a config: feeding it back to `--dump-config` gives the
  same lines, so a key the dump forgets (a background, say) is caught here too;
* and `state` is output only. A line written into it by hand is gone at the next
  change, because the compositor never reads it — the half that is read is
  `settings`, which is the live config and has a scenario of its own
  (`test/settings_watch.py`).
"""

import os
import re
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


def write_config(directory, lines):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("".join(line + "\n" for line in lines))
    return path


def read(compositor, name):
    path = os.path.join(compositor.runtime, "wet", name)
    with open(path) as file:
        return file.read()


def settings_lines(text):
    return [line for line in text.splitlines() if not line.startswith("#")]


def expect(condition, message):
    if not condition:
        raise SystemExit("runtime_files: " + message)


# The size of a tile depends on the screen, the gaps and the master factor, so
# the exact comparison blanks it; what it leaves is every other field, and the
# numbers themselves are the two checks below
BOX = re.compile(r" geom -?\d+,-?\d+ \d+x\d+ wanted \d+x\d+ ")


SESSION = re.compile(r"^wet session pid \d+ seq \d+$")


def without_box(lines):
    return [BOX.sub(" geom <box> ", line)
            if not SESSION.match(line) else "wet session pid <pid> seq <n>"
            for line in lines]


def box(line):
    """The `geom x,y wxh` of a client line, as a tuple of numbers."""
    fields = line.split()
    at = fields.index("geom")
    x, y = fields[at + 1].split(",")
    width, height = fields[at + 2].split("x")
    return int(x), int(y), int(width), int(height)


def wanted(line):
    """The size the client asked for when it mapped."""
    width, height = line.split()[line.split().index("wanted") + 1].split("x")
    return int(width), int(height)


def main():
    directory = tempfile.mkdtemp()
    config = write_config(directory, [
        "layout = tile",
        "gaps = 8",
        "workspace 2 = code",
        "blur = 2 4",
    ])
    os.environ["WET_CONFIG"] = config

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for colour in ("ff0000", "0000ff"):
            compositor.spawn_client("%s --size %dx%d --color %s"
                                    % (CLIENT, WIN_W, WIN_H, colour))
        # Both of them, and not whatever `settle` happens to catch: under a
        # loaded machine a frame can be drawn before the second one maps
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")

        # The whole file: the shape, the order and the fields, in one assertion.
        # The newest window is first because that is the order the layout walks
        # them — the master column is the head of this list
        want = [
            "wet state 2",
            "wet session pid <pid> seq <n>",
            "current workspace 1",
            "output HEADLESS-1 %dx%d at 0,0 enabled" % (WIDTH, HEIGHT),
        ]
        for workspace in range(1, 10):
            name = "code" if workspace == 2 else "-"
            windows = 2 if workspace == 1 else 0
            want.append("workspace %d %s tile mfact 55 nmaster 1 windows %d"
                        % (workspace, name, windows))
        for client, focus in ((2, "focused"), (1, "unfocused")):
            want.append("client %d workspace 1 output HEADLESS-1 tile %s normal "
                        "geom <box> app_id umbrella-toplevel title test window"
                        % (client, focus))

        state = read(compositor, "state").splitlines()
        expect(without_box(state) == want, "the state after two windows: %s"
               % "\n".join(state))

        # Another workspace: what is on screen changes, where the windows are
        # does not — a state that reported the current workspace for every
        # window would say both moved, and a bar would redraw two windows that
        # did not go anywhere
        compositor.ok("key 2")
        compositor.ok("settle")
        state = read(compositor, "state").splitlines()
        expect(state[2] == "current workspace 2",
               "the workspace on screen: %r" % state[2])
        windows = [line for line in state if line.startswith("client ")]
        expect(len(windows) == 2, "the windows in the state: %d"
               % len(windows))
        expect(all("workspace 1" in line for line in windows),
               "the windows stayed on the first workspace: %s"
               % "; ".join(windows))
        expect("workspace 1 - tile mfact 55 nmaster 1 windows 2" in state,
               "the first workspace still has both windows")
        expect("workspace 2 code tile mfact 55 nmaster 1 windows 0" in state,
               "the second one has none")

        # The two sizes on a window's line: the box the tile gave it, and the
        # size it asked for at map. They differ because the layout stretched it,
        # which is what makes the pair worth reading at all
        tiled = [line for line in state if line.startswith("client 2 ")][0]
        expect(wanted(tiled) == (WIN_W, WIN_H),
               "the size the window asked for: %r" % tiled)
        expect(box(tiled)[2:] != (WIN_W, WIN_H),
               "the layout did not stretch the window, so the two sizes say "
               "nothing: %r" % tiled)

        # Float and the focus are words on the client's line
        compositor.ok("key 1")
        compositor.ok("key f")
        compositor.ok("settle")
        state = read(compositor, "state").splitlines()
        floated = [line for line in state if line.startswith("client 2 ")]
        expect(len(floated) == 1, "the floated window: %s" % state)
        expect(without_box(floated)[0] ==
               "client 2 workspace 1 output HEADLESS-1 float focused normal "
               "geom <box> app_id umbrella-toplevel title test window",
               "the window that was floated: %r" % floated[0])
        # Out of the layout the window has its own box: the size it asked for,
        # not the one the layout stretched it to — the two numbers on the two
        # lines are what a person would have to compare by eye otherwise
        expect(box(floated[0])[2:] == (WIN_W, WIN_H),
               "the float has the size the window asked for (%dx%d): %r"
               % (WIN_W, WIN_H, floated[0]))
        expect(box(floated[0]) != box(tiled),
               "the float kept the tile's box, so the two lines say the same "
               "thing: %r" % floated[0])

        # A channel `move` is a box like any other, and the file has to say so
        # at once: a live tool that places a window reads `state`, and a file
        # that still has the box from before the command sends it looking for
        # the window where it used to be
        compositor.ok("move 2 40 50")
        compositor.ok("settle")
        state = read(compositor, "state").splitlines()
        moved = [line for line in state if line.startswith("client 2 ")][0]
        expect(box(moved)[:2] == (40, 50),
               "after `move 2 40 50` the state says %r, not 40,50: %r"
               % (box(moved)[:2], moved))

        # The settings: the file that was read, and where it came from
        text = read(compositor, "settings")
        expect("# source: %s" % config in text,
               "the settings name the source: %s" % text.splitlines()[:3])
        for line in ("layout = tile", "gaps = 8", "workspace 2 = code",
                     "blur = 2 4"):
            expect(line in settings_lines(text),
                   "the settings have %r: %s" % (line, settings_lines(text)))

        # ...and the channel's changes, which are what "in effect" means
        compositor.ok("gaps 20")
        compositor.ok("set_effects blur 3 8")
        compositor.ok("set_wallpaper checker 16 #ff0000 #0000ff")
        compositor.ok("settle")
        text = read(compositor, "settings")
        lines = settings_lines(text)
        for line in ("gaps = 20", "blur = 3 8",
                     "background = checker 16 #ff0000 #0000ff"):
            expect(line in lines, "the settings after the channels: %r missing "
                   "from %s" % (line, lines))
        expect("gaps = 8" not in lines, "the file's gap is not the one in "
               "effect: %s" % lines)

        # A config, not a log: the dump of the dump is the same file
        environment = dict(os.environ)
        environment["WET_CONFIG"] = os.path.join(compositor.runtime,
                                                    "wet", "settings")
        result = subprocess.run([EXE, "--dump-config"], capture_output=True,
                                text=True, env=environment, timeout=30)
        expect(result.returncode == 0, "the settings do not parse: %s"
               % result.stderr)
        expect(settings_lines(result.stdout) == lines,
               "the settings do not read back: %s" % result.stdout)

        # Not input: `state` is written and never read, so a window written into
        # it by hand is gone at the next change instead of becoming one. The
        # other half — `settings`, which is read — is `test/settings_watch.py`
        path = os.path.join(compositor.runtime, "wet", "state")
        with open(path, "w") as file:
            file.write("client 7 workspace 4 output forged tile focused normal "
                       "app_id forged title forged\n")
        compositor.ok("key 2")
        compositor.ok("settle")
        state = read(compositor, "state").splitlines()
        expect(state[0] == "wet state 2", "the state after an edit: %r"
               % state[0])
        expect(not any("forged" in line for line in state),
               "a hand-written window stayed in the state: %s" % state)


main()
