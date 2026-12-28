#!/usr/bin/env python3
"""A second write during an apply is not lost: `settings` and `session`.

Both files are watched and applied in the compositor's event loop. An apply reads
the file, changes the session, and then writes the state back. A second write
that lands between the read and the write-back was overwritten by the older dump
and stayed gone: the file matched the compositor's own stamp, so the watcher
skipped it and nothing in the log said a line was lost. The write-back now
happens only when the file still has the content the compositor last read or
wrote; an edit that is waiting for the watcher is left for it.

What it checks (a sweep over the gap between the two writes, plus a zero-gap
case repeated):

* `settings`: write `out_gaps = 40`, wait the pause, write `out_gaps = 50`; the
  file ends with 50, and the pixel at (45, 45) is the backdrop — the tile is 50
  px in, not 40 — and the centre is still the window;
* `session`: write `mfact 70`, wait the pause, write `mfact 65`; the file keeps
  65 and `state` has `workspace 1 ... mfact 65`;
* a single write still applies (the reset before each case), and a case does
  not apply more than once per write.

What it catches: removing the stamp guard from `settings_write()` lets the dump
of 40 overwrite 50 (or the dump of 70 overwrite 65), and the sweep fails on the
file and the pixel; removing it from `session_write()` fails the session sweep.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

RED = (255, 0, 0)
GREEN = (0, 255, 0)

CONFIG = """\
layout = tile
gaps = 0
border = 0
out_gaps = 0
background = #00ff00
new_window = bottom
titlebar = none
"""

# The two values the settings cases end at: 50 puts the tile's corner past
# (45, 45), 40 leaves it on the window.
A = 40
B = 50
PAUSES = list(range(0, 61, 5))


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError("write_race: " + message)


def swap(path, text, prefix, new):
    """Replaces the line with this prefix and writes the file with a rename,
    as an editor and the scripts do: the event is IN_MOVED_TO and the reader
    never sees a truncated file."""
    lines = text.splitlines()
    for index, line in enumerate(lines):
        if line.startswith(prefix):
            lines[index] = new
            break
    else:
        raise fx.ScenarioError("write_race: %s has no line %r: %s"
                               % (path, prefix, lines[:20]))
    temporary = "%s.%d.test-new" % (path, os.getpid())
    with open(temporary, "w") as file:
        file.write("\n".join(lines) + "\n")
    os.rename(temporary, path)


def read(path):
    with open(path) as file:
        return file.read()


def line_in(path, prefix, value):
    return ("%s = %s" % (prefix, value)) in read(path).splitlines()


def wait(condition, what, timeout=1.5):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if condition():
            return
        time.sleep(0.01)
    raise fx.ScenarioError("write_race: %s (not applied in %.2f s)"
                           % (what, timeout))


def log_count(path, needle, start):
    with open(path, errors="replace") as file:
        return file.read()[start:].count(needle)


def main():
    directory = tempfile.mkdtemp(prefix="wet-write-race-")
    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = config

    compositor = fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"])
    try:
        compositor.spawn_client("%s --size 300x200 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        wetdir = os.path.join(compositor.runtime, "wet")
        settings_path = os.path.join(wetdir, "settings")
        session_path = os.path.join(wetdir, "session")
        state_path = os.path.join(wetdir, "state")

        settings_base = read(settings_path)
        session_base = read(session_path)
        session_line = "workspace 1 layout tile mfact 55 nmaster 1"
        expect(session_line in session_base.splitlines(),
               "the session has no %r: %s"
               % (session_line, session_base.splitlines()[:4]))

        # --- settings: out_gaps 40 then 50, across the sweeps ---------------
        def reset_settings():
            swap(settings_path, settings_base, "out_gaps = ", "out_gaps = 0")
            wait(lambda: line_in(settings_path, "out_gaps", 0)
                 and pixel(compositor.dump(), 2, 2) == RED,
                 "the out_gaps 0 reset")
            return settings_base

        def settings_case(pause):
            base = reset_settings()
            start = len(open(compositor.log_path, errors="replace").read())
            swap(settings_path, base, "out_gaps = ", "out_gaps = %d" % A)
            if pause:
                time.sleep(pause / 1000.0)
            swap(settings_path, base, "out_gaps = ", "out_gaps = %d" % B)
            deadline = time.monotonic() + 1.5
            frame = None
            while time.monotonic() < deadline:
                if line_in(settings_path, "out_gaps", B):
                    frame = compositor.dump()
                    if pixel(frame, 45, 45) == GREEN \
                            and pixel(frame, WIDTH // 2, HEIGHT // 2) == RED:
                        break
                time.sleep(0.01)
            else:
                lines = [line for line in read(settings_path).splitlines()
                         if line.startswith("out_gaps")]
                raise fx.ScenarioError(
                    "write_race: settings pause %d ms: the second write "
                    "(out_gaps = %d) was lost, the file has %s; log: %s"
                    % (pause, B, lines, compositor.log_tail()[-400:]))
            expect(pixel(frame, 45, 45) == GREEN,
                   "settings pause %d ms: the tile's corner is still at 40"
                   % pause)
            applied = log_count(compositor.log_path, "settings applied from",
                                start)
            expect(applied <= 2,
                   "settings pause %d ms: %d applies for two writes"
                   % (pause, applied))

        for pause in PAUSES:
            settings_case(pause)
        for _ in range(20):
            settings_case(0)

        # --- session: mfact 70 then 65, across the sweeps --------------------
        def wait_mfact(value):
            wait(lambda: ("workspace 1 - tile mfact %d " % value)
                 in read(state_path),
                 "the state with mfact %d" % value)

        def reset_session():
            swap(session_path, session_base, "workspace 1 layout ",
                 "workspace 1 layout tile mfact 55 nmaster 1")
            wait_mfact(55)
            expect("workspace 1 layout tile mfact 55 nmaster 1"
                   in read(session_path).splitlines(),
                   "the session reset to mfact 55")
            return session_base

        def session_case(pause):
            base = reset_session()
            start = len(open(compositor.log_path, errors="replace").read())
            swap(session_path, base, "workspace 1 layout ",
                 "workspace 1 layout tile mfact 70 nmaster 1")
            if pause:
                time.sleep(pause / 1000.0)
            swap(session_path, base, "workspace 1 layout ",
                 "workspace 1 layout tile mfact 65 nmaster 1")
            deadline = time.monotonic() + 1.5
            while time.monotonic() < deadline:
                if ("workspace 1 layout tile mfact 65 nmaster 1"
                        in read(session_path).splitlines()
                        and "workspace 1 - tile mfact 65 "
                        in read(state_path)):
                    break
                time.sleep(0.01)
            else:
                raise fx.ScenarioError(
                    "write_race: session pause %d ms: the second write "
                    "(mfact 65) was lost; state has %s; log: %s"
                    % (pause,
                       [line for line in read(state_path).splitlines()
                        if line.startswith("workspace 1 ")],
                       compositor.log_tail()[-400:]))
            applied = log_count(compositor.log_path, "session applied from",
                                start)
            expect(applied <= 2,
                   "session pause %d ms: %d applies for two writes"
                   % (pause, applied))

        for pause in PAUSES:
            session_case(pause)
        for _ in range(20):
            session_case(0)
    finally:
        compositor.close()
    print("write_race: a second write during an apply survives in settings "
          "and session")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("write_race", main))
