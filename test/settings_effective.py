#!/usr/bin/env python3
"""Every knob the channel can move has to reach `settings`.

`settings` is the session's own dump of what is in effect: the config file's
values with the numbers a channel command moved since. The copy from `struct wm`
into the dumped `struct config` is a table (`effective_fields[]` in
`src/runtime.c`) and not a line per field, because a forgotten line is a knob
that silently resets to the file's value the next time the file is written.

What this checks: every setting a channel command can move — `gaps`,
`out_gaps`, `border`, the three `set_effects` knobs, `corner_radii`,
`animations`, `blur_cache`, the two opacity modes, and the wallpaper — is set
through the channel and read back in `settings`; and after all of them have
been set, one more write keeps every one of them (the reset the table is for).

What it catches: a settable field missing from the table, a command that moves
the field the compositor reads and not the one the dump reads, and a dump that
is written before the command has applied.

The knobs that only a `bind` or another tab's setting can move (`gradient`,
`frame`, `glow`, `drag_fade`, …) are in the table for the same reason but have
no channel command to walk them with; they are read back from a config file
instead — `test/config_dump.py` and the round-trip in `config_test.c`.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

CONFIG = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
blur = 1 4
shadow = 0
animations = 0
background = #00ff00
"""


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError("settings_effective: " + message)


def settings(compositor):
    path = os.path.join(compositor.runtime, "wet", "settings")
    with open(path) as file:
        return file.read()


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")

        # Every command a script can use to move a setting, and the line it
        # must leave in the settings file
        moves = [
            ("gaps 7", "gaps = 7"),
            ("out_gaps 5", "out_gaps = 5"),
            ("border 3", "border = 3"),
            ("set_effects blur 2 8", "blur = 2 8"),
            ("set_effects shadow 12", "shadow = 12"),
            ("set_effects radius 9", "corner_radii = 9 9 9 9"),
            ("corner_radii 1 2 3 4", "corner_radii = 1 2 3 4"),
            ("animations 250", "animations = 250"),
            ("blur_cache 1", "blur_cache = 1"),
            ("theater 1", "theater = 1"),
            ("transparency 1", "transparency = 1"),
            ("set_wallpaper solid ff0000", "background = #ff0000"),
        ]
        for command, line in moves:
            compositor.ok(command)
            text = settings(compositor)
            expect(line in text,
                   "`%s` did not reach settings (wanted %r):\n%s"
                   % (command, line, text))

        # ...and a later write from another command keeps what the earlier ones
        # set: the fields the table copies are the compositor's, not the file's
        compositor.ok("gaps 0")
        text = settings(compositor)
        expect("gaps = 0" in text, "gaps 0 did not apply:\n%s" % text)
        for line in ["out_gaps = 5", "border = 3", "blur = 2 8",
                     "shadow = 12", "corner_radii = 1 2 3 4",
                     "animations = 250", "blur_cache = 1",
                     "transparency = 1", "background = #ff0000"]:
            expect(line in text,
                   "a later write reset %r:\n%s" % (line, text))

        # `kill_wallpaper` is the other end of the backdrop
        compositor.ok("kill_wallpaper")
        text = settings(compositor)
        expect("background = #000000" in text,
               "kill_wallpaper did not reach settings:\n%s" % text)

    print("settings_effective: every settable knob reaches settings and a "
          "later write keeps the others")


if __name__ == "__main__":
    main()
