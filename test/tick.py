#!/usr/bin/env python3
"""`wet --tick`: one forced pass of the watcher now.

The runtime files apply when they are written (the inotify watch), and the
session's control channel gets a `tick` command for a script or a diagnostic
that wants a deterministic pass anyway, even if the watcher already saw the
file: it reads the files again (a failure is retried; an unchanged file that was
applied is not re-applied), and `wet --tick` asks for it and waits for the
reply: the layout's windows are committed when it returns, and a file that does
not apply is a failure.
"""

import os
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600


def expect(condition, message):
    if not condition:
        raise SystemExit("tick: " + message)


def run_tick(compositor, expect_ok):
    """Runs `wet --tick` once the old harness connection is gone: the channel
    serves one connection at a time, so a retry says nothing more than that the
    compositor has not read the close yet."""
    environment = dict(os.environ)
    environment["XDG_RUNTIME_DIR"] = compositor.runtime
    environment["UMBRELLA_CONTROL"] = compositor.control_path
    deadline = time.monotonic() + 10
    while True:
        result = subprocess.run([EXE, "--tick"], capture_output=True, text=True,
                                env=environment, timeout=30)
        if (result.returncode == 0) == expect_ok:
            return result
        if time.monotonic() > deadline:
            raise SystemExit("tick: wet --tick: %d: %s"
                             % (result.returncode, result.stderr))
        time.sleep(0.05)


def reconnect(compositor):
    """The harness's own channel again, after the subprocess used it."""
    deadline = time.monotonic() + 10
    while True:
        try:
            compositor.channel = fx.Channel(compositor.control_path)
            compositor.ok("workspace")
            return
        except (OSError, fx.ScenarioError):
            if compositor.channel is not None:
                compositor.channel.close()
                compositor.channel = None
            if time.monotonic() > deadline:
                raise
            time.sleep(0.05)


def main():
    directory = tempfile.mkdtemp()
    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write("layout = tile\nborder = 0\ngaps = 0\nout_gaps = 0\n")
    os.environ["WET_CONFIG"] = config

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff0000 --title one"
                                % CLIENT)
        compositor.spawn_client("%s --size 300x200 --color 0000ff --title two"
                                % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        session_path = os.path.join(compositor.runtime, "wet", "session")
        state_path = os.path.join(compositor.runtime, "wet", "state")
        with open(session_path) as file:
            session = file.read()
        with open(session_path, "w") as file:
            file.write(session.replace(
                "workspace 1 layout tile mfact 55 nmaster 1",
                "workspace 1 layout tile mfact 70 nmaster 1"))
        # The channel serves one connection at a time: a second client while
        # the harness still holds it is answered `ERR busy` and not the silent
        # close that used to read as "no reply"
        environment = dict(os.environ)
        environment["XDG_RUNTIME_DIR"] = compositor.runtime
        environment["UMBRELLA_CONTROL"] = compositor.control_path
        result = subprocess.run([EXE, "--tick"], capture_output=True,
                                text=True, env=environment, timeout=30)
        expect(result.returncode != 0 and "busy" in result.stderr,
               "a second client on a busy channel: %d: %s"
               % (result.returncode, result.stderr))
        compositor.channel.close()
        run_tick(compositor, True)
        with open(state_path) as file:
            state = file.read()
        expect("workspace 1 - tile mfact 70 nmaster 1 windows 2" in state,
               "the tick did not apply mfact 70: %s" % state)
        expect("geom 0,0 560x600" in state and "geom 560,0 240x600" in state,
               "the tick returned before the new boxes landed: %s" % state)

        with open(session_path, "a") as file:
            file.write("nonsense\n")
        result = run_tick(compositor, False)
        expect(result.returncode != 0 and "unknown line `nonsense`" in result.stderr,
               "a bad session through --tick: %d: %s"
               % (result.returncode, result.stderr))
        with open(state_path) as file:
            state = file.read()
        expect("geom 0,0 560x600" in state and "geom 560,0 240x600" in state,
               "a bad session moved the windows: %s" % state)
        reconnect(compositor)

    print("tick: wet --tick applies a saved session now and fails on a bad one")


if __name__ == "__main__":
    sys.exit(fx.run("tick", main))
