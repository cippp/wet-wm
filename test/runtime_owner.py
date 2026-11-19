#!/usr/bin/env python3
"""One session per runtime directory: a second one keeps its own config.

`$XDG_RUNTIME_DIR/wet` belongs to the session that started there, and a second
compositor started from inside that session inherits the same directory — `~/wet`
in a terminal is exactly that, and it is how the wayland backend gets tried. Both
then had `state` and `settings`: the second one wrote the first one's files, and
since each session reads `settings` and writes it back as the config in effect,
the two answered each other once a second and forever — a real session and a
nested one, a `settings applied` line per second in both logs.

What this checks:

* the session that owns the directory writes it, and the second one says so and
  writes neither: the file keeps the owner's values and its stamp;
* the owner's log does not gain a `settings applied` from the other session's
  startup, which is what the two of them doing it to each other looked like.

What it catches: the lock not taken at all (the second session writes the file
and the first reads it back), a lock taken on a path the sessions do not share,
and one that is inherited by the clients the session starts (the directory stays
taken after the session is gone, and the next one runs without its files).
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

# The two sessions ask for different configurations, so the file says which one
# wrote it: the owner's gap is 0, the second one's would be 40
OWNER_CONFIG = """\
layout = tile
border = 0
out_gaps = 0
background = #00ff00
"""

SECOND_CONFIG = """\
layout = tile
border = 0
out_gaps = 40
background = #0000ff
"""


def expect(condition, message):
    if not condition:
        raise SystemExit("runtime_owner: " + message)


def settings_path(compositor):
    return os.path.join(compositor.runtime, "wet", "settings")


def stamp(compositor):
    info = os.stat(settings_path(compositor))
    return (info.st_mtime_ns, info.st_size)


def read(compositor):
    with open(settings_path(compositor)) as file:
        return file.read()


def main():
    directory = tempfile.mkdtemp()
    owner_config = os.path.join(directory, "owner-config")
    with open(owner_config, "w") as file:
        file.write(OWNER_CONFIG)
    second_config = os.path.join(directory, "second-config")
    with open(second_config, "w") as file:
        file.write(SECOND_CONFIG)
    os.environ["WET_CONFIG"] = owner_config

    second_log_path = os.path.join(directory, "second.log")
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as owner:
        # The starting point: the owner's own settings, and one window so that
        # the file has a state to describe as well
        owner.spawn_client("%s --size 300x200 --color ff0000" % CLIENT)
        owner.ok("wait_mapped 1")
        owner.ok("settle")
        before = stamp(owner)
        expect("out_gaps = 0" in read(owner), "the owner's settings: %s"
               % read(owner)[:200])

        # A second session, the way a person starts one: the same runtime
        # directory, and a config of its own
        env = dict(os.environ)
        env.update({
            "XDG_RUNTIME_DIR": owner.runtime,
            "UMBRELLA_CONTROL": os.path.join(owner.runtime, "second.sock"),
            "WET_CONFIG": second_config,
        })
        second_log = open(second_log_path, "wb")
        second = subprocess.Popen([EXE, "--test"], env=env,
                                  stdout=second_log, stderr=second_log)
        try:
            # The control socket is the second session saying it is up: this is
            # not a scenario about how long it takes
            deadline = time.monotonic() + 10
            while not os.path.exists(env["UMBRELLA_CONTROL"]):
                if second.poll() is not None:
                    raise SystemExit("runtime_owner: the second session "
                                     "exited: %s" % second_log.name)
                if time.monotonic() > deadline:
                    raise SystemExit("runtime_owner: the second session never "
                                     "started its channel")
                time.sleep(0.02)

            # Two ticks of the watcher, which is when the answer is decided: a
            # second session writing the settings at startup would have shown
            # as an apply by now, and the file would be its values
            time.sleep(2.5)
            with open(second_log_path, "r", errors="replace") as file:
                expect("another session owns" in file.read(),
                       "the second session did not say it is not the owner: %s"
                       % open(second_log_path, errors="replace").read()[-400:])
            with open(owner.log_path, errors="replace") as file:
                log = file.read()
            expect("settings applied" not in log,
                   "the owner applied the second session's settings: %s"
                   % log[-400:])
            expect(read(owner).count("out_gaps = 0") == 1,
                   "the settings are not the owner's any more: %s"
                   % read(owner)[:200])
            expect(stamp(owner) == before,
                   "the owner's settings file was rewritten: %r, then %r"
                   % (before, stamp(owner)))
        finally:
            second.terminate()
            try:
                second.wait(timeout=5)
            except subprocess.TimeoutExpired:
                second.kill()
            second_log.close()

    print("runtime_owner: the second session keeps its own config and writes "
          "nothing")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("runtime_owner", main))
