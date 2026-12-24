#!/usr/bin/env python3
"""`help [<command>]`: the channel's command table, readable from outside.

The commands the channel answers were one `control_add_command()` call each,
next to no description: a script could not ask what a running build has, and a
command added in one place was left out of whatever listed them by hand. They
are a table now (`control_commands[]` in `src/main.c`) and `help` prints it.

What this checks:

* `help` prints one usage line per command, with no name twice;
* the commands this WM is built on are in it — `help`, `quit`, `tick`, `rules`
  and the two words a script reaches for first;
* `help <command>` prints just that line, and the name is the first word of the
  usage it prints;
* a name that is not a command is an `ERR`, not an empty list that reads as "no
  such command in this build" only when someone looks closely.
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
"""


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError("control_help: " + message)


def main():
    directory = tempfile.mkdtemp()
    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = config

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        lines = compositor.ok("help")
        names = [line.split()[0] for line in lines if line.strip()]
        expect(len(names) >= 60,
               "the command table is short: %d lines" % len(names))
        expect(len(set(names)) == len(names),
               "a command is in the table twice: %s"
               % sorted(n for n in set(names) if names.count(n) > 1))
        for name in ("help", "quit", "tick", "rules", "reload", "settle",
                     "spawn_client", "dump_framebuffer", "dump"):
            expect(name in names,
                   "`%s` is not in the help list: %s" % (name, names))
        expect(any(line == "rules [<client id>]" for line in lines),
               "the rules command's usage is not what it says: %s"
               % [line for line in lines if line.startswith("rules")])

        # One command named: just its line, and not the table
        reply = compositor.ok("help rules")
        expect(reply == ["rules [<client id>]"],
               "`help rules` printed something else: %r" % (reply,))

        # A name that is not a command is an ERR
        failed = False
        try:
            compositor.ok("help nosuchcommand")
        except fx.ScenarioError:
            failed = True
        expect(failed, "`help nosuchcommand` was not refused")

    print("control_help: the command table lists every command once, `help "
          "<name>` prints one line and an unknown name is an ERR")


if __name__ == "__main__":
    main()
