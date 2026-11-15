#!/usr/bin/env python3
"""`config.example` is every key with its default, and it has to stay readable.

The file is what a person copies to `~/.config/new-wm/config`, so a key that was
renamed, a duplicate binding, or a value the parser refuses would be the first
thing every new session reports. This scenario reads the shipped file, takes out
the two kinds of line that would act on the machine it runs on (`exec`, which
starts programs, and the picture in `background`, which nobody has), and
starts the compositor with it: the log has to say the config was taken, and it
has to say nothing about a line being refused or a key bound twice.

What it catches: a key the parser does not know (the file is refused, and the
log says "keeping the defaults"), a value of the wrong shape, and a binding
written on two lines — which is a warning, not an error, and would go unnoticed
without this.
"""

import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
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


def main():
    if not os.path.exists(EXAMPLE):
        raise fx.ScenarioError("%s is missing" % os.path.abspath(EXAMPLE))

    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(example_lines(EXAMPLE))
    os.environ["NEW_WM_CONFIG"] = path

    # The log is read as it is written, so the compositor's start-up lines are
    # already there when the first frame is drawn
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        deadline = time.monotonic() + 10
        log = ""
        while time.monotonic() < deadline:
            compositor.ok("settle")
            with open(compositor.log_path, "r", errors="replace") as file:
                log = file.read()
            if "new-wm: config" in log:
                break
        else:
            raise fx.ScenarioError("the config was never read")

        if "config from" not in log:
            raise fx.ScenarioError("the example was not taken: %s"
                                   % [line for line in log.splitlines()
                                      if "new-wm: config" in line])
        for line in log.splitlines():
            if "was already bound" in line or "keeping the defaults" in line:
                raise fx.ScenarioError("the example has a line the parser "
                                       "refuses or warns about: %s" % line)

    shutil.rmtree(directory, ignore_errors=True)
    print("config example: every line of the shipped file is taken")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("config_example", main))
