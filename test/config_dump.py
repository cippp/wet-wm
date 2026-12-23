#!/usr/bin/env python3
"""`--dump-config`: the config the WM would read, in the file's own syntax.

The dump is the one thing about a session that can be asked for without one, and
it exists so that a script — or a person — can see what the compositor actually
took: the env string or the file, the defaults filled in, and the line each value
came from. This scenario runs the binary with no display at all and checks the
three properties that make it useful:

- the settings it prints are the ones the source names, with the default bindings
  spelled in the same canonical way a chord is written;
- feeding the dump back in gives the same lines, so the dump is a config and not
  just a log (this is what catches a key the dump forgets, or a value it writes
  in a form the parser does not take back);
- a line that does not read is a message on stderr with the line and the key,
  and the dump is still printed — the rest of the file is the config, and a
  script that reads the dump wants what the WM would take.
"""

import os
import subprocess
import sys
import tempfile

EXE = os.path.abspath(sys.argv[1])

ENTRIES = ("gaps=8;WM[snap]=4;layout 2=monocle;workspace 3=web;mod=alt;"
           "bind[Super+Return]=spawn foot;blur=2 6;"
           "background=contain ~/pictures/wall.jpg;exec=foot;invert=1;"
           "rule=firefox \"Private Browsing\" float workspace 3;"
           "rule=firefox * titlebar none tiled_first;"
           "rule=mpv * float follow exact size 320x180 pos 10 20 blur 0 "
           "shadow 0 opacity 80 invert 1 sticky maximize;"
           "rule=centerapp * center fullscreen;tile_spring=2;"
           "tile_spring_speed=1.5")

WANT = [
    "gaps = 8",
    "snap = 4",
    "layout 2 = monocle",
    "workspace 3 = web",
    "mod = alt",
    "bind[super+return] = spawn foot",
    "blur = 2 6",
    "background = contain ~/pictures/wall.jpg",
    "exec = foot",
    "invert = 1",
    "rule = firefox \"Private Browsing\" float workspace 3",
    "rule = firefox \"*\" titlebar none tiled_first",
    "rule = mpv \"*\" float follow exact size 320x180 pos 10 20 blur 0 "
    "shadow 0 opacity 80 invert 1 sticky maximize",
    "rule = centerapp \"*\" center fullscreen",
    "tile_spring = 2",
    "tile_spring_speed = 1.5",
]


def run(source):
    environment = dict(os.environ)
    environment.pop("WET_CONFIG", None)
    environment["WET_CONFIG"] = source
    return subprocess.run([EXE, "--dump-config"], capture_output=True,
                          text=True, env=environment, timeout=30)


def settings(text):
    return [line for line in text.splitlines() if not line.startswith("#")]


def main():
    result = run(ENTRIES)
    if result.returncode != 0:
        raise SystemExit("config_dump: the dump failed: %s"
                         % result.stderr.strip())
    if "# source: $WET_CONFIG" not in result.stdout:
        raise SystemExit("config_dump: the dump does not name its source")

    lines = settings(result.stdout)
    for want in WANT:
        if want not in lines:
            raise SystemExit("config_dump: the dump has no %r: %s"
                             % (want, lines))

    # The dump is a config: read it as one and it says the same thing
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "dump")
    with open(path, "w") as file:
        file.write("\n".join(lines) + "\n")
    again = run(path)
    if again.returncode != 0:
        raise SystemExit("config_dump: the dump does not parse back: %s"
                         % again.stderr.strip())
    if settings(again.stdout) != lines:
        raise SystemExit("config_dump: the dump changed by being read back: %s"
                         % [line for line in settings(again.stdout)
                            if line not in lines]
                         + [line for line in lines
                            if line not in settings(again.stdout)])

    # A typo: the line and the key on stderr, and the rest of the file in the
    # dump — one bad line costs its key, not the config
    bad = run("gaps = 8\nnonsense = 1\n")
    if bad.returncode != 0:
        raise SystemExit("config_dump: a typo refused the config: %s"
                         % bad.stderr.strip())
    if "line 2" not in bad.stderr or "nonsense" not in bad.stderr:
        raise SystemExit("config_dump: the message does not name the line and "
                         "the key: %s" % bad.stderr.strip())
    if "gaps = 8" not in bad.stdout:
        raise SystemExit("config_dump: the good line is not in the dump: %s"
                         % bad.stdout.strip())

    print("config dump: the effective config, and it parses back")
    return 0


if __name__ == "__main__":
    sys.exit(main())
