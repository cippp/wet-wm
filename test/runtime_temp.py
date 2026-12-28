#!/usr/bin/env python3
"""Temp files in `$XDG_RUNTIME_DIR/wet` carry the writer's pid and are cleaned up.

`state`, `settings` and `session` are written through a temp file and a
`rename`. The temp was a fixed `<file>.new` (and `<file>.script-new` in the
sample scripts), so two writers — the compositor and a script, or two scripts —
opened the same temp at once: the second truncated it and the rename put the
mixed bytes over the real file. The pid in the name keeps them apart, and a
temp left by a crashed writer is removed at startup.

What it checks:

* a leftover `*.new` or `*.script-new` in `wet/` is gone after startup, while
  other files and the `osd/` directory there stay;
* a write by the compositor creates `state.<pid>.new` and `settings.<pid>.new`
  with the pid `wet` reports, not `state.new`/`settings.new`, and leaves no
  `*.new` behind;
* `send-window.py` writes `session.<pid>.script-new` with its own pid;
* `toggle-blur.lua` writes `settings.<pid>.script-new` with its own pid.

Mutations caught: `file_write()` back to `%s.new` (no pid in the name);
`send-window.py` or `toggle-blur.lua` back to `.script-new`; `runtime_temp_clean`
not called (the stale temp is still there).
"""

import ctypes
import ctypes.util
import os
import select
import shutil
import struct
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

IN_CREATE = 0x00000100
IN_MOVED_FROM = 0x00000040
IN_MOVED_TO = 0x00000080
IN_NONBLOCK = 0o4000
IN_CLOEXEC = 0o2000000

CONFIG = "layout = tile\nmod = alt\n"


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


class Watcher:
    """The names that appear in a directory: inotify through libc."""

    def __init__(self, path):
        libc = ctypes.CDLL(ctypes.util.find_library("c"), use_errno=True)
        self.libc = libc
        self.fd = libc.inotify_init1(IN_NONBLOCK | IN_CLOEXEC)
        expect(self.fd >= 0, "inotify_init1 failed")
        mask = IN_CREATE | IN_MOVED_FROM | IN_MOVED_TO
        wd = libc.inotify_add_watch(self.fd, path.encode(), mask)
        expect(wd >= 0, "inotify_add_watch %s failed" % path)

    def collect(self, quiet=0.3, timeout=3.0):
        names = []
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            ready, _, _ = select.select([self.fd], [], [], quiet)
            if not ready:
                break
            data = os.read(self.fd, 65536)
            offset = 0
            while offset + 16 <= len(data):
                _, _, _, length = struct.unpack_from("iIII", data, offset)
                raw = data[offset + 16:offset + 16 + length]
                name = raw.split(b"\0", 1)[0].decode()
                if name:
                    names.append(name)
                offset += 16 + length
        return names

    def close(self):
        os.close(self.fd)


def main():
    runtime = tempfile.mkdtemp(prefix="wet-runtime-temp-")
    os.chmod(runtime, 0o700)
    wetdir = os.path.join(runtime, "wet")
    os.makedirs(os.path.join(wetdir, "osd"), 0o700)
    stale = ["state.999999.new", "settings.999999.script-new",
             "session.42.new"]
    for name in stale:
        with open(os.path.join(wetdir, name), "w") as file:
            file.write("half written\n")
    with open(os.path.join(wetdir, "keep.txt"), "w") as file:
        file.write("mine\n")

    directory = tempfile.mkdtemp(prefix="wet-runtime-temp-cfg-")
    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = config

    compositor = fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                               runtime=runtime)
    watcher = None
    try:
        compositor.ok("settle")
        # A. The stale temps are gone at startup; the rest is untouched
        for name in stale:
            expect(not os.path.exists(os.path.join(wetdir, name)),
                   "%s was left in wet/ after startup" % name)
        expect(os.path.exists(os.path.join(wetdir, "keep.txt")),
               "an unrelated file in wet/ was removed at startup")
        expect(os.path.isdir(os.path.join(wetdir, "osd")),
               "wet/osd was removed at startup")

        # The pid `wet` says it has
        with open(os.path.join(wetdir, "state")) as file:
            state = file.read()
        pid = None
        for line in state.splitlines():
            fields = line.split()
            if len(fields) >= 5 and fields[:3] == ["wet", "session", "pid"]:
                pid = fields[3]
        expect(pid is not None and pid.isdigit(),
               "no `wet session pid` line in state")

        # B. The compositor's own writes: temp names carry that pid
        watcher = Watcher(wetdir)
        compositor.ok("gaps 12")
        names = watcher.collect()
        expect("state.%s.new" % pid in names
               and "settings.%s.new" % pid in names,
               "the compositor did not write state.%s.new and "
               "settings.%s.new; saw %r" % (pid, pid, names))
        expect("state.new" not in names and "settings.new" not in names,
               "a temp without a pid was written: %r" % (names,))
        leftovers = [name for name in os.listdir(wetdir)
                     if name.endswith(".new")]
        expect(not leftovers,
               "temp files left in wet/: %r" % (leftovers,))

        # C. send-window.py: window on workspace 1, moved to 2 by the script
        compositor.spawn_client("%s --size 300x200 --color ff00ff" % CLIENT,
                                control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        env = dict(os.environ)
        env["XDG_RUNTIME_DIR"] = compositor.runtime
        env["UMBRELLA_CONTROL"] = compositor.control_path
        script = os.path.join(SCRIPTS, "send-window.py")
        process = subprocess.Popen([sys.executable, script, "2"], env=env,
                                   stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE)
        _, error = process.communicate(timeout=15)
        expect(process.returncode == 0,
               "send-window.py failed: %s" % error.decode().strip())
        names = watcher.collect()
        expect("session.%d.script-new" % process.pid in names,
               "send-window.py did not write session.%d.script-new; saw %r"
               % (process.pid, names))

        # D. toggle-blur.lua: the same, with lua's own pid
        if shutil.which("lua") is not None:
            lua = os.path.join(SCRIPTS, "toggle-blur.lua")
            process = subprocess.Popen(["lua", lua], env=env,
                                       stdout=subprocess.PIPE,
                                       stderr=subprocess.PIPE)
            _, error = process.communicate(timeout=15)
            expect(process.returncode == 0,
                   "toggle-blur.lua failed: %s" % error.decode().strip())
            names = watcher.collect()
            expect("settings.%d.script-new" % process.pid in names,
                   "toggle-blur.lua did not write settings.%d.script-new; "
                   "saw %r" % (process.pid, names))
        else:
            print("note: no lua, toggle-blur.lua's temp name not checked")

        # E. Nothing left behind by any of it
        watcher.collect(quiet=0.2, timeout=0.5)
        leftovers = [name for name in os.listdir(wetdir)
                     if name.endswith(".new") or name.endswith(".script-new")]
        expect(not leftovers,
               "temp files left in wet/: %r" % (leftovers,))
    finally:
        if watcher is not None:
            watcher.close()
        compositor.close()
        shutil.rmtree(runtime, ignore_errors=True)
        shutil.rmtree(directory, ignore_errors=True)
    print("runtime_temp: temp names carry the pid and startups clear stale ones")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("runtime_temp", main))
