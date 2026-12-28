#!/usr/bin/env python3
"""Move a window to another workspace, by editing the live `session` file.

Usage: send-window.py <workspace> [client-id] [--follow]

Without a client id the focused window is moved. `--follow` also switches the
view to the destination workspace through the control channel, so the window
arrives in front of you.

Two ways to start it:

  # a keybinding: the focused window goes to workspace 7 and you follow it
  bind super+shift+7 = spawn python3 $HOME/.config/wet/scripts/send-window.py 7 --follow

  # a rule's `spawn`: the compositor appends the client id as the last argument
  rule = firefox "Developer Tools" spawn python3 $HOME/.config/wet/scripts/send-window.py 4

The files and socket it uses are wet's script interfaces: `state` is read,
`session` is edited and applied with `wet --tick`, and the control channel is
`$UMBRELLA_CONTROL` or `$XDG_RUNTIME_DIR/umbrella-wm.sock`. The channel and
`wet --tick` need a session started with `wet --control`; without it the files
are still applied by the one-second watcher.
"""

import os
import re
import shutil
import socket
import subprocess
import sys


def die(message):
    print("send-window: %s" % message, file=sys.stderr)
    sys.exit(1)


def runtime_dir():
    runtime = os.environ.get("XDG_RUNTIME_DIR")
    if not runtime:
        runtime = "/run/user/%d" % os.getuid()
    return runtime


def read(path):
    with open(path) as file:
        return file.read()


def write_atomic(path, text):
    """A temp file next to the target and a rename, so a half write is not read.
    The pid in its name keeps two scripts off the same temp file."""
    temporary = "%s.%d.script-new" % (path, os.getpid())
    with open(temporary, "w") as file:
        file.write(text)
    os.chmod(temporary, 0o600)
    os.replace(temporary, path)


def focused_client(state):
    for line in state.splitlines():
        fields = line.split()
        if len(fields) < 7 or fields[0] != "client":
            continue
        try:
            geometry = fields.index("geom")
        except ValueError:
            geometry = len(fields)
        if "focused" in fields[:geometry]:
            return int(fields[1])
    return None


def apply_now():
    wet = shutil.which("wet")
    if wet is None:
        return
    subprocess.run([wet, "--tick"], stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)


def channel_command(line):
    runtime = runtime_dir()
    path = os.environ.get("UMBRELLA_CONTROL") or os.path.join(
        runtime, "umbrella-wm.sock")
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
        sock.settimeout(10)
        try:
            sock.connect(path)
        except OSError as error:
            die("cannot reach %s: %s" % (path, error))
        sock.sendall(line.encode() + b"\n")
        buffer = b""
        while True:
            while b"\n" not in buffer:
                chunk = sock.recv(65536)
                if not chunk:
                    die("the channel closed during %r" % line)
                buffer += chunk
            reply, buffer = buffer.split(b"\n", 1)
            reply = reply.decode()
            if reply.startswith("ERR"):
                die("the channel refused %r: %s" % (line, reply))
            if reply.startswith("OK"):
                return


def main():
    if len(sys.argv) < 2:
        die("usage: send-window.py <workspace> [client-id] [--follow]")
    try:
        workspace = int(sys.argv[1])
    except ValueError:
        die("%r is not a workspace number" % sys.argv[1])
    if workspace < 1:
        die("%d is not a workspace number" % workspace)

    follow = False
    client_id = None
    for argument in sys.argv[2:]:
        if argument == "--follow":
            follow = True
        elif client_id is None:
            try:
                client_id = int(argument)
            except ValueError:
                die("%r is not a client id" % argument)
        else:
            die("unexpected argument %r" % argument)

    runtime = runtime_dir()
    state_path = os.path.join(runtime, "wet", "state")
    session_path = os.path.join(runtime, "wet", "session")
    try:
        state = read(state_path)
    except OSError as error:
        die("cannot read %s: %s" % (state_path, error))
    if client_id is None:
        client_id = focused_client(state)
        if client_id is None:
            die("no window is focused in %s" % state_path)

    try:
        session = read(session_path)
    except OSError as error:
        die("cannot read %s: %s" % (session_path, error))
    pattern = re.compile(r"^(client %d workspace )\d+( .*)$" % client_id)
    lines = session.splitlines()
    found = False
    for index, line in enumerate(lines):
        match = pattern.match(line)
        if match:
            lines[index] = "%s%d%s" % (match.group(1), workspace,
                                       match.group(2))
            found = True
            break
    if not found:
        die("no client %d in %s" % (client_id, session_path))
    write_atomic(session_path, "\n".join(lines) + "\n")
    apply_now()
    if follow:
        channel_command("workspace %d" % workspace)


if __name__ == "__main__":
    main()
