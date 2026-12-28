#!/usr/bin/env python3
"""The live files apply at once: `wet/` is watched with inotify, not a tick.

`settings`, `session` and `rules` in `$XDG_RUNTIME_DIR/wet` are read back when
somebody else writes them. That used to be a one-second timer (`SETTINGS_WATCH_MS`),
so a keybind could wait up to a second and every sample script called
the one-second timer to skip. The watch is on the directory: `IN_MOVED_TO` is an
atomic save (`sed -i`, vim, the scripts), `IN_CLOSE_WRITE` a plain `>` write and
`IN_DELETE` a removed file, and the pass runs when the event arrives.

What it checks (each edit must apply well before the one-second timer could):

* `session` replaced by a rename (`IN_MOVED_TO`) moves `mfact` twice in a row;
* `settings` written with a plain `>` (`IN_CLOSE_WRITE`) is applied;
* `rules` appended to with a plain `>>` is applied;
* `send-window.py` moves a window without calling `wet`, and with `--follow` it
  sends `workspace` only after `state` shows the window on the destination.

Mutations caught: the inotify watch not started (the edits wait for the timer,
past the deadline), the event handler not calling `runtime_watch_now()` (same),
the script calling the `wet` binary (the fake `wet` leaves its marker).
"""

import os
import stat
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])
SCRIPTS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..",
                       "scripts")

WIDTH, HEIGHT = 800, 600
DEADLINE = 0.35

CONFIG = """\
layout = tile
gaps = 0
border = 0
out_gaps = 0
new_window = bottom
titlebar = none
"""


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError("watch_fast: " + message)


def wait_for(predicate, what, timeout=DEADLINE):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        last = predicate()
        if last:
            return last
        time.sleep(0.01)
    raise fx.ScenarioError("watch_fast: %s (not applied in %.2f s; the "
                           "one-second timer is all that is left)" % (what,
                                                                     timeout))


def main():
    directory = tempfile.mkdtemp(prefix="wet-watch-fast-")
    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = config

    compositor = fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"])
    try:
        compositor.ok("settle")
        wetdir = os.path.join(compositor.runtime, "wet")
        session_path = os.path.join(wetdir, "session")
        settings_path = os.path.join(wetdir, "settings")
        rules_path = os.path.join(wetdir, "rules")
        state_path = os.path.join(wetdir, "state")

        def read(path):
            with open(path) as file:
                return file.read()

        def log_tail():
            with open(compositor.log_path, errors="replace") as file:
                return file.read()

        # 1. session replaced by a rename: IN_MOVED_TO, twice in a row
        for old, new in (("mfact 55", "mfact 70"), ("mfact 70", "mfact 65")):
            text = read(session_path)
            expect(old in text, "the session has no %r" % old)
            temporary = os.path.join(wetdir, "session.999999.script-new")
            with open(temporary, "w") as file:
                file.write(text.replace(old, new))
            os.rename(temporary, session_path)
            wait_for(lambda: new in read(state_path),
                     "session %s" % new)
            expect("workspace 1 - tile %s " % new in read(state_path),
                   "the state of workspace 1 after %s: %s"
                   % (new, read(state_path).splitlines()[:4]))

        # 2. settings with a plain `>` write: IN_CLOSE_WRITE
        before = len(log_tail())
        text = read(settings_path)
        expect("out_gaps = 0" in text, "the settings have no out_gaps = 0")
        with open(settings_path, "w") as file:
            file.write(text.replace("out_gaps = 0\n",
                                    "out_gaps = 12\n"))
        wait_for(lambda: "settings applied from" in log_tail()[before:],
                 "settings applied")
        wait_for(lambda: "out_gaps = 12" in read(settings_path),
                 "settings has out_gaps = 12")

        # 3. rules appended with a plain `>>`: IN_CLOSE_WRITE
        before = len(log_tail())
        with open(rules_path, "a") as file:
            file.write("rule = watch-fast-nothing * float\n")
        wait_for(lambda: "rules applied from" in log_tail()[before:],
                 "rules applied")

        # 4. send-window.py applies without calling `wet`: a fake `wet` on PATH
        # would leave a marker if the script called it
        fakebin = os.path.join(directory, "bin")
        os.makedirs(fakebin)
        marker = os.path.join(directory, "wet-was-called")
        fake = os.path.join(fakebin, "wet")
        with open(fake, "w") as file:
            file.write("#!/bin/sh\ntouch '%s'\nexit 1\n" % marker)
        os.chmod(fake, os.stat(fake).st_mode | stat.S_IEXEC)

        compositor.spawn_client("%s --size 300x200 --color ff00ff" % CLIENT,
                                control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")

        env = dict(os.environ)
        env["XDG_RUNTIME_DIR"] = compositor.runtime
        env["UMBRELLA_CONTROL"] = compositor.control_path
        env["PATH"] = fakebin + os.pathsep + env.get("PATH", "")
        script = os.path.join(SCRIPTS, "send-window.py")
        process = subprocess.Popen([sys.executable, script, "2"], env=env,
                                   stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE)
        _, error = process.communicate(timeout=15)
        expect(process.returncode == 0,
               "send-window.py failed: %s" % error.decode().strip())
        expect(not os.path.exists(marker),
               "send-window.py called `wet`")
        wait_for(lambda: "client 1 workspace 2 " in read(state_path),
                 "send-window.py's session edit applied")

        # 5. --follow: the workspace command comes after the window is on the
        # destination, and the state read the moment the script returns has
        # both the window and the screen there
        compositor.channel.close()
        compositor.channel = None
        process = subprocess.Popen([sys.executable, script, "3", "1",
                                    "--follow"], env=env,
                                   stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE)
        _, error = process.communicate(timeout=15)
        expect(process.returncode == 0,
               "send-window.py --follow failed: %s"
               % error.decode().strip())
        state = read(state_path)
        expect("client 1 workspace 3 " in state
               and "current workspace 3" in state,
               "send-window.py --follow returned before the window and the "
               "view were on 3: %s" % state.splitlines()[:8])
        deadline = time.monotonic() + 10
        while True:
            try:
                compositor.channel = fx.Channel(compositor.control_path)
                compositor.ok("workspace")
                break
            except (OSError, fx.ScenarioError):
                if compositor.channel is not None:
                    compositor.channel.close()
                    compositor.channel = None
                if time.monotonic() > deadline:
                    raise
                time.sleep(0.02)
    finally:
        compositor.close()
    print("watch_fast: session, settings and rules apply at once; the "
          "script moves windows without `wet`")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("watch_fast", main))
