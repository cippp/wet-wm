#!/usr/bin/env python3
"""The `state` file's contract for scripts: one record per line, named fields,
and the free text last.

A script reads `$XDG_RUNTIME_DIR/wet/state` without a parser of its own, so the
shape of each line is a promise and not only what the current writer happens to
print. The keys are stable words, `app_id` is one token, the optional `sticky`
flag sits before `title`, and `title` is the rest of the line — spaces, quotes
and keywords included. A control character in a title, an app_id or a workspace
name is a space (`_` in a token) so a window stays one line.

What this checks:

* a client with spaces, quotes and `app_id`/`title` words in its title still has
  one line, and the title read after ` title ` is exact;
* a title with a newline stays on one line, with a space where the newline was;
* a sticky window shows `sticky` before `title`, not after it;
* workspace names may have spaces; the fields after the name are readable from
  the right (`layout`, `mfact`, `nmaster`, `windows`);
* the shell lines from the documentation pull the id, app_id and title out;
* `wet --ls` reads the same lines and prints the clean titles.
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

CONFIG = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
workspace 2 = code words
infobar = top
rule = pinned * float sticky
"""


def expect(condition, message):
    if not condition:
        raise SystemExit("state_format: " + message)


def read(compositor, name):
    path = os.path.join(compositor.runtime, "wet", name)
    with open(path) as file:
        return file.read()


def client_line(lines, ident):
    found = [line for line in lines if line.startswith("client %d " % ident)]
    expect(len(found) == 1,
           "client %d is on %d lines, not one: %s" % (ident, len(found), lines))
    return found[0]


def main():
    directory = tempfile.mkdtemp()
    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = config

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client(
            "%s --size 300x200 --color ff0000 --app-id quoted-app "
            "--title 'quoted \"title\" with app_id fake'" % CLIENT)
        compositor.ok("wait_mapped 1")

        compositor.spawn_client(
            "%s --size 300x200 --color 00ff00 --app-id lines "
            "--title \"$(echo line; echo next)\"" % CLIENT)
        compositor.ok("wait_mapped 2")

        compositor.spawn_client(
            "%s --size 300x200 --color 0000ff --app-id pinned "
            "--title 'pin \"me\"'" % CLIENT)
        compositor.ok("wait_mapped 3")
        compositor.ok("settle")

        state = read(compositor, "state").splitlines()
        expect(state[0] == "wet state 2", "the header: %r" % state[0])
        # The second line names the session and how many writes it has made:
        # `--ls` warns when the pid is gone and a poller skips a seq it saw
        expect(state[1].startswith("wet session pid "),
               "the session line: %r" % state[1])
        fields = state[1].split()
        expect(len(fields) == 6 and fields[2] == "pid"
               and fields[4] == "seq",
               "the session line's shape: %r" % state[1])
        expect(fields[3] == str(compositor.process.pid),
               "the session line's pid: %r" % state[1])

        workspace = [line for line in state
                     if line.startswith("workspace 2 ")]
        expect(len(workspace) == 1, "workspace 2: %s" % state)
        expect(workspace[0] ==
               "workspace 2 code words tile mfact 55 nmaster 1 windows 0",
               "a workspace name with spaces: %r" % workspace[0])
        words = workspace[0].split()
        expect(words[-7:] == ["tile", "mfact", "55", "nmaster", "1",
                              "windows", "0"],
               "the workspace fields from the right: %s" % words)
        expect(" ".join(words[2:-7]) == "code words",
               "the workspace name from the right: %s" % words)

        first = client_line(state, 1)
        expect(first.endswith(
            'app_id quoted-app title quoted "title" with app_id fake'),
            "the title with spaces and quotes: %r" % first)
        expect(" app_id quoted-app title " in first,
               "the stable keys around app_id and title: %r" % first)

        second = client_line(state, 2)
        expect(second.endswith(" app_id lines title line next"),
               "a newline in the title is a space and still one line: %r"
               % second)
        expect(len(second.splitlines()) == 1,
               "the newline split the title: %r" % second)

        third = client_line(state, 3)
        expect(third.endswith(' app_id pinned sticky title pin "me"'),
               "sticky is before the title, so the title is the rest: %r"
               % third)
        expect(" title pin \"me\" sticky" not in third,
               "sticky stayed after the title: %r" % third)

        # The shell lines the documentation shows, on the state file
        path = os.path.join(compositor.runtime, "wet", "state")
        script = """\
line=$(grep '^client 1 ' "$1")
id=$(printf '%s\\n' "$line" | awk '{print $2}')
app=$(printf '%s\\n' "$line" | sed 's/.* app_id \\([^ ]*\\) title .*/\\1/')
title=$(printf '%s\\n' "$line" | sed 's/.* title //')
printf '%s\\n%s\\n%s\\n' "$id" "$app" "$title"
"""
        result = subprocess.run(["/bin/sh", "-c", script, "sh", path],
                                capture_output=True, text=True, timeout=30)
        expect(result.returncode == 0,
               "the shell extraction failed: %s" % result.stderr)
        expect(result.stdout.splitlines() ==
               ["1", "quoted-app",
                'quoted "title" with app_id fake'],
               "the shell extraction: %r" % result.stdout)

        script = """\
line=$(grep '^client 3 ' "$1")
printf '%s\\n' "$line" | grep ' sticky title '
printf '%s\\n' "$line" | sed 's/.* title //'
"""
        result = subprocess.run(["/bin/sh", "-c", script, "sh", path],
                                capture_output=True, text=True, timeout=30)
        expect(result.returncode == 0,
               "the sticky shell extraction failed: %s" % result.stderr)
        expect(result.stdout.splitlines()[-1] == 'pin "me"',
               "the sticky title from the shell: %r" % result.stdout)

        environment = dict(os.environ)
        environment["XDG_RUNTIME_DIR"] = compositor.runtime
        result = subprocess.run([EXE, "--ls"], capture_output=True, text=True,
                                env=environment, timeout=30)
        expect(result.returncode == 0,
               "wet --ls failed: %s" % result.stderr)
        expect('quoted "title" with app_id fake' in result.stdout,
               "wet --ls lost the quoted title: %s" % result.stdout)
        expect('pin "me"' in result.stdout and ' sticky' not in
               [line for line in result.stdout.splitlines()
                if 'pin "me"' in line][0],
               "wet --ls put sticky in the title: %s" % result.stdout)
        expect("line next" in result.stdout,
               "wet --ls lost the sanitized title: %s" % result.stdout)
        expect("is gone" not in result.stderr,
               "wet --ls warned about a live session: %s" % result.stderr)

        # A state left by a session that ended: the tree is still printed, and
        # stderr says the pid that wrote it is not there any more
        stale = tempfile.mkdtemp()
        os.makedirs(os.path.join(stale, "wet"))
        lines = read(compositor, "state").splitlines()
        lines[1] = "wet session pid 2147483646 seq 3"
        with open(os.path.join(stale, "wet", "state"), "w") as file:
            file.write("\n".join(lines) + "\n")
        environment = dict(os.environ)
        environment["XDG_RUNTIME_DIR"] = stale
        result = subprocess.run([EXE, "--ls"], capture_output=True, text=True,
                                env=environment, timeout=30)
        expect(result.returncode == 0,
               "wet --ls failed on a stale state: %s" % result.stderr)
        expect("is gone" in result.stderr and "2147483646" in result.stderr,
               "wet --ls did not warn about the dead session: %s"
               % result.stderr)
        expect('quoted "title" with app_id fake' in result.stdout,
               "the stale state was not printed: %s" % result.stdout)

    print("state_format: state lines keep title last, sticky before it, and "
          "one record per line")


if __name__ == "__main__":
    sys.exit(fx.run("state_format", main))
