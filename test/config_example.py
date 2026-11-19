#!/usr/bin/env python3
"""`config.example` is every key, and it has to stay readable.

The file is what a person copies to `~/.config/wet/config`, so a key that was
renamed, a duplicate binding, or a value the parser refuses would be the first
thing every new session reports. This scenario reads the shipped file, takes out
the two kinds of line that would act on the machine it runs on (`exec`, which
starts programs, and the picture in `background`, which nobody has), and
starts the compositor with it: the log has to say the config was taken, and it
has to say nothing about a line being refused or a key bound twice.

The other half is the one a reader cannot: the file names every key the parser
has, so a key added to the parser without a line here is caught — the file grows
and this does not, and a person copying the shipped file would never learn the
key exists. It is what the missing `new_window` was, and the check reads the key
list from `--dump-config` instead of a list kept by hand: the compositor is the
only one that knows its own keys.

What it catches: a key the parser does not know (the file is refused, and the
log says "keeping the defaults"), a value of the wrong shape, a binding
written on two lines — which is a warning, not an error, and would go unnoticed
without this — and a key the file forgets.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
EXAMPLE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..",
                       "config.example")

WIDTH, HEIGHT = 800, 600


def example_lines(path):
    """The example with the lines that would run a program taken out."""
    with open(path, "r") as file:
        lines = file.readlines()
    keep = []
    for line in lines:
        stripped = line.lstrip()
        if stripped.startswith("exec ") or stripped.startswith("exec="):
            continue
        if stripped.startswith("background = ") and "Pictures" in stripped:
            continue
        keep.append(line)
    return "".join(keep)


NUMBERED = ("workspace", "layout")


def line_key(text):
    """The key a config line names. A comment counts: the example documents most
    of its keys with a commented line, a form a person uncomments. `bind[...]`
    and `bind ..` are both `bind`, and `workspace 2` is the key `workspace`.
    """
    line = text.strip().lstrip("#").strip()
    match = re.match(r"^([A-Za-z_]+)\[", line)
    if match is not None:
        return match.group(1)
    words = line.split()
    if not words:
        return None
    key = words[0]
    if key in NUMBERED:
        return key
    return key.rstrip("=")


def keys_of(lines):
    keys = set()
    for text in lines:
        key = line_key(text)
        if key:
            keys.add(key)
    return keys


def compositor_keys():
    """Every key `--dump-config` prints with no config at all, which is every key
    the parser has.
    """
    # An empty config and not no config: without `$WET_CONFIG` the dump reads
    # the machine's own file, and a missing one is an error
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "empty")
    with open(path, "w") as file:
        file.write("# nothing but the defaults\n")
    environment = dict(os.environ)
    environment["WET_CONFIG"] = path
    result = subprocess.run([EXE, "--dump-config"], capture_output=True,
                            text=True, env=environment, timeout=30)
    shutil.rmtree(directory, ignore_errors=True)
    if result.returncode != 0:
        raise fx.ScenarioError("the dump of the defaults failed: %s"
                               % result.stderr.strip())
    # The dump's own header is comments, and `source:` is not a key
    return keys_of([line for line in result.stdout.splitlines()
                    if not line.startswith("#")])


def check_every_key(example):
    with open(example, "r") as file:
        documented = keys_of(file.read().splitlines())
    if len(documented) < 30:
        # A parse that found nothing would pass the comparison below
        raise fx.ScenarioError("only %d keys were read out of %s: %s"
                               % (len(documented), example,
                                  sorted(documented)))
    missing = sorted(compositor_keys() - documented)
    if missing:
        raise fx.ScenarioError("the example has no line for %s"
                               % ", ".join(missing))


def main():
    if not os.path.exists(EXAMPLE):
        raise fx.ScenarioError("%s is missing" % os.path.abspath(EXAMPLE))

    # Every key the parser has, before the file is looked at
    check_every_key(EXAMPLE)

    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(example_lines(EXAMPLE))
    os.environ["WET_CONFIG"] = path

    # The log is read as it is written, so the compositor's start-up lines are
    # already there when the first frame is drawn
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        deadline = time.monotonic() + 10
        log = ""
        while time.monotonic() < deadline:
            compositor.ok("settle")
            with open(compositor.log_path, "r", errors="replace") as file:
                log = file.read()
            if "wet: config" in log:
                break
        else:
            raise fx.ScenarioError("the config was never read")

        if "config from" not in log:
            raise fx.ScenarioError("the example was not taken: %s"
                                   % [line for line in log.splitlines()
                                      if "wet: config" in line])
        for line in log.splitlines():
            if "was already bound" in line or "keeping the defaults" in line:
                raise fx.ScenarioError("the example has a line the parser "
                                       "refuses or warns about: %s" % line)

    shutil.rmtree(directory, ignore_errors=True)
    print("config example: every line of the shipped file is taken")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("config_example", main))
