#!/usr/bin/env python3
"""The live config: `$XDG_RUNTIME_DIR/wet/settings` is an input.

The config file was watched for edits, so saving it moved a running session. It is
no longer watched: the file that moves a running session is the one the compositor
writes — `$XDG_RUNTIME_DIR/wet/settings`, the config in effect — and the config
file is read at startup and on `reload`. One watcher, so there is one answer to
which file is in effect: the runtime one, until a `reload` says otherwise.

What that has to be right about, each read in pixels:

* an edit to the settings file applies: the compositor is the second reader of a
  file it writes, and the tick that applies it is the same one that used to read
  the config file;
* after applying it, the file stays the dump of what is in effect — the
  compositor rewrites it when its bytes differ — and the compositor's own write
  is not read back as another edit: a loop of applies would rewrite the file
  every second, so a file that keeps its stamp through two ticks is what says
  there is none;
* `reload` still means the config file, and it wins: the runtime file is where a
  session is changed, the file is where it starts from, and a key that is pressed
  is a person asking for the second one;
* a file caught half-written is reported and changes nothing, and the next valid
  save applies: an editor saving is not a reason to keep what is on screen.

What it catches: a watcher that was deleted together with the config one (edits do
nothing), one that reads its own write back (the file changes every second), a
stamp that is not retaken after `reload` (the second edit is ignored), and a bad
line that takes the session down or is applied halfway.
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

# One window, no border and no gaps: with 0 gaps it is the whole screen, and the
# sampled pixels are either the window or the backdrop. The backdrop is green so
# that "the tile moved" is a colour and not a shade. The knob the test moves is
# `out_gaps` and not `gaps`: `gaps` is the space between two tiles, and a screen
# with one tile has none to put it between
CONFIG = """\
layout = tile
border = 0
out_gaps = 0
background = #00ff00
"""


def expect(condition, message):
    if not condition:
        raise SystemExit("settings_watch: " + message)


def path(compositor):
    return os.path.join(compositor.runtime, "wet", "settings")


def read(compositor):
    with open(path(compositor)) as file:
        return file.read()


def edit(compositor, old, new):
    """What a person does: change a line of the live file and save it.

    A whole line and not a substring, so that `gaps = 0` is not `out_gaps = 0`
    as well.
    """
    lines = read(compositor).splitlines()
    expect(old in lines, "the settings have no %r: %s" % (old, lines[:20]))
    lines = [new if line == old else line for line in lines]
    with open(path(compositor), "w") as file:
        file.write("\n".join(lines) + "\n")


def settings_lines(text):
    return [line for line in text.splitlines() if not line.startswith("#")]


def stamp(compositor):
    info = os.stat(path(compositor))
    return (info.st_mtime_ns, info.st_size)


def wait_pixel(compositor, x, y, want, what, timeout=10):
    """Renders until the pixel is what it should be, or says what it stayed at."""
    deadline = time.monotonic() + timeout
    got = None
    while time.monotonic() < deadline:
        got = pixel(compositor.dump(), x, y)
        if got == want:
            return
        time.sleep(0.05)
    raise SystemExit("settings_watch: %s: (%d, %d) stayed %r, not %r"
                     % (what, x, y, got, want))


def main():
    directory = tempfile.mkdtemp()
    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = config

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff0000" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")

        # The starting point in pixels: one tile, no gaps, the whole screen
        wait_pixel(compositor, 2, 2, RED, "the tile with no gaps")
        expect(pixel(compositor.dump(), WIDTH // 2, HEIGHT // 2) == RED,
               "the middle of the only window")
        expect("out_gaps = 0" in settings_lines(read(compositor)),
               "the settings the session started with")

        # A live edit: the gap is the file's, and the layout follows a second
        # later. The pixel under the old corner is the backdrop now — this is the
        # thing the config file used to do, moved to the file that keeps up
        edit(compositor, "out_gaps = 0", "out_gaps = 40")
        wait_pixel(compositor, 2, 2, GREEN, "the backdrop where the tile was")
        expect(pixel(compositor.dump(), WIDTH // 2, HEIGHT // 2) == RED,
               "the window, still drawn, a gap further in")

        # ...and the file is the dump of what is in effect, so the compositor
        # wrote it back with the value it applied
        text = read(compositor)
        expect(text.startswith("# written by the compositor, and read back"),
               "the settings after the edit: %r" % text[:120])
        expect("out_gaps = 40" in settings_lines(text),
               "the settings do not have the gap that was applied: %s"
               % settings_lines(text))

        # No loop: the compositor's own write is not an edit. An apply that was
        # read back would rewrite the file every second, so two seconds of the
        # same stamp is what says there is none
        before = stamp(compositor)
        time.sleep(2.5)
        expect(stamp(compositor) == before,
               "the settings file is rewritten every tick: %r, then %r"
               % (before, stamp(compositor)))

        # The one half-written save that parses: an empty file. A shell redirect
        # truncates before it writes, and "no lines" is a valid config — the
        # defaults — so a session flipped to the float layout for a moment would
        # be a script's edit costing a layout
        with open(path(compositor), "w") as file:
            file.write("")
        time.sleep(1.5)
        frame = compositor.dump()
        expect(pixel(frame, 2, 2) == GREEN
               and pixel(frame, WIDTH // 2, HEIGHT // 2) == RED,
               "an empty settings file moved the session")
        with open(compositor.log_path, errors="replace") as file:
            expect("settings is empty" in file.read(),
                   "an empty settings file was not reported")

        # `reload` is the config file, and it wins: the runtime file changes a
        # session, the file says where it starts from
        compositor.ok("reload")
        wait_pixel(compositor, 2, 2, RED, "the tile the config file asks for")
        expect("out_gaps = 0" in settings_lines(read(compositor)),
               "the settings after `reload`: %s"
               % settings_lines(read(compositor)))

        # The other half of the precedence: the config file is *not* watched, so
        # saving it while the session runs changes nothing, and `reload` is what
        # takes it. This is the watcher the settings file replaced, and this is
        # what says it stayed replaced
        with open(os.environ["WET_CONFIG"], "w") as file:
            file.write(CONFIG.replace("out_gaps = 0", "out_gaps = 20"))
        time.sleep(1.5)
        expect(pixel(compositor.dump(), 2, 2) == RED,
               "the config file was read without a `reload`")
        compositor.ok("reload")
        wait_pixel(compositor, 2, 2, GREEN, "the gap of the saved config file")
        # (30, 30) separates the two gaps: inside the tile at 20, outside at 40
        expect(pixel(compositor.dump(), 30, 30) == RED,
               "the tile of the saved config file is not 20 px in")

        # ...and the live file still works after a reload: a stamp that was not
        # retaken after one would make the next edit a no-op
        edit(compositor, "out_gaps = 20", "out_gaps = 40")
        wait_pixel(compositor, 30, 30, GREEN, "the tile of the live edit")

        # Same length and the same mtime: the stamp hashes the content, so this
        # edit still counts even when `stat` says nothing changed
        info = os.stat(path(compositor))
        edit(compositor, "out_gaps = 40", "out_gaps = 48")
        os.utime(path(compositor), ns=(info.st_atime_ns, info.st_mtime_ns))
        wait_pixel(compositor, 44, 44, GREEN, "an edit with the same stamp")

        # A line that does not parse: said once, and what is on screen stays.
        # Then a valid file applies again — an editor's half-written save is not
        # a session that has to be restarted
        with open(path(compositor), "w") as file:
            file.write("out_gaps = nope\n")
        time.sleep(1.5)
        expect(pixel(compositor.dump(), 2, 2) == GREEN,
               "a settings file that does not parse moved the session")
        with open(compositor.log_path, errors="replace") as file:
            log = file.read()
        expect("settings changed, keeping what is on screen" in log,
               "the log of a settings file that does not parse: %s"
               % log[-400:])

        # The whole file and not one line: a config is applied whole, and what
        # a person saves after a typo is the file they had
        with open(path(compositor), "w") as file:
            file.write(CONFIG)
        wait_pixel(compositor, 2, 2, RED, "the tile after a valid save")


main()
