#!/usr/bin/env python3
"""The control channel under rubbish: it survives, it is not stuck, and it is sane.

The channel is the handle 140 scenarios use, so it is worth a test that reads no
pixels at all and asks only what a handle has to answer: after every batch of
broken lines the compositor still answers, its state is coherent, and a good
command still does what it says. The batches are what a person's typo, a script's
bug and a client's open socket look like:

* a line cut short (`move 1`, `move x=`), an empty line, spaces;
* absurd numbers (`blur=-999`, `radius=99999999`, `workspace 99999`);
* a line with bytes that are not UTF-8, and a line with a NUL in the middle;
* a line so long it fills the channel's buffer (`move ` and four thousand cells);
* a socket closed with half a line in it — the worst one, because a half-executed
  command is a window moved by a bug that never showed a line.

What the scenario asserts, after every batch:

* the compositor still answers, and `outputs` still names at least one screen;
* every line of the state file has the shape it is documented to have, the
  current workspace exists, and every window's workspace does;
* a good command still has its effect: `layout float`, `move 1 200 150` and the
  state file's geometry is 200,150 — so the channel is not merely alive, it is
  still doing what it is told, and the window is not somewhere a broken line put
  it.

Mutations caught: a half line executed on the next connection (the window is
where the broken line put it); a reply that is never ended (the good command
times out); a workspace index taken from a broken line (the state names a
workspace that does not exist).
"""

import os
import random
import re
import socket
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

CONFIG = """\
layout = float
border = 0
gaps = 0
background = #202020
"""

# What a batch is made of: a line with nothing in it, a line with a bit of one, a
# number that is not one, and a word the channel does not know
GARBAGE = [
    b"", b"   ", b"\t", b"\r",
    b"move", b"move 1", b"move x=", b"move 1 10",
    b"move nan nan", b"move 1e999 1e999", b"move 1 -99999999 99999999",
    b"focus", b"focused", b"key", b"key super+", b"type",
    b"set_effects", b"set_effects blur=", b"set_effects blur=-999 radius=99999999",
    b"set_effects shadow_sigma=nan",
    b"workspace", b"workspace 0", b"workspace 99999", b"workspace -1",
    b"gaps -2147483648", b"out_gaps 2147483647", b"animations -5",
    b"output_scale 0 -1", b"corner_radii 1 2 3", b"border -1",
    b"pointer_press 99999999 99999999 left", b"pointer_motion nan nan",
    b"pointer_release", b"scroll 1e9 1e9",
    b"card_clip 1 2", b"card 1 2 3 4 5 6 7",
    b"wait_mapped", b"wait_mapped notanumber", b"wait_popups -1",
    b"dump", b"dump - /nonexistent/dir/x.ppm", b"dump_partial nosuchoutput /tmp/x",
    b"shoot window /nonexistent/x.png", b"shoot", b"peek /nonexistent/x.ppm",
    b"animation_clock later", b"blur_cache 2", b"blur_rect 1 2 3",
    b"remove_output nosuchoutput", b"output_mode nosuchoutput 1x1",
    b"add_output 0 0", b"add_output -1 -1",
    b"monitor = ", b"reload now",
    b"nonsense", b"toString", b"../..", b"--help",
    b"\xff\xfe\xfd", b"move \xff 1 1", b"type \xc3", b"key \x80",
    b"move 1\x00200\x00100", b"key super+\x00d",
    b"move " + b"1 " * 4000,
    b"key " + b"a" * 8000,
    b"type " + b"\xc3\xa9" * 4000,
]

# The state file, as `state_write()` documents it: the header, the current
# workspace, an output per screen, a workspace per number, a client per window
STATE = re.compile(
    r"^(wet state 2"
    r"|wet session pid \d+ seq \d+"
    r"|current workspace -?\d+"
    r"|output \S+ \d+x\d+ at -?\d+,-?\d+ (enabled|disabled)"
    r"|workspace -?\d+ \S+ \S+ mfact -?\d+ nmaster -?\d+ windows -?\d+"
    r"|client -?\d+ workspace -?\d+ output \S+ (float|tile) (focused|unfocused)"
    r" \S+ geom -?\d+,-?\d+ \d+x\d+ wanted \d+x\d+ app_id \S+"
    r"( sticky)?( spawned)? title .*)$")


def raw(compositor, payload):
    """One connection, the bytes, and gone: what a script that dies half way
    through a command leaves behind."""
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    sock.settimeout(5)
    sock.connect(compositor.control_path)
    try:
        sock.sendall(payload)
        # The replies to broken lines are ERR lines, and there is no count to
        # wait for: read what comes until the compositor has nothing more to say
        sock.settimeout(0.05)
        while True:
            try:
                if not sock.recv(65536):
                    break
            except socket.timeout:
                break
    except (BrokenPipeError, ConnectionResetError):
        # The compositor hung up on a line: a thing it is allowed to do, and the
        # checks after the batch are what says whether it is still there
        pass
    finally:
        sock.close()


def connect(compositor):
    """The channel for the good commands. The compositor serves one connection at
    a time and refuses a second, so the rubbish gets the socket when the checks
    are not holding it."""
    return fx.Channel(compositor.control_path)


def state(compositor):
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path, "r") as file:
        return file.read().splitlines()


def check_state(compositor, batch):
    """What the state has to be whatever the channel was told."""
    lines = state(compositor)
    if not lines or lines[0] != "wet state 2":
        raise fx.ScenarioError("batch %d: the state file is not a state: %r"
                               % (batch, lines[:2]))
    current = None
    workspaces = set()
    for line in lines:
        if not STATE.match(line):
            raise fx.ScenarioError("batch %d: a line of the state is not the "
                                   "shape it is documented to be: %r"
                                   % (batch, line))
        if line.startswith("current workspace "):
            current = int(line.split()[2])
        elif line.startswith("workspace "):
            workspaces.add(int(line.split()[1]))
        elif line.startswith("client "):
            number = int(line.split()[1])
            workspace = int(line.split()[3])
            if workspace not in workspaces:
                raise fx.ScenarioError("batch %d: client %d is on workspace %d, "
                                       "which does not exist (the file says "
                                       "%r)" % (batch, number, workspace,
                                                sorted(workspaces)))
    if current not in workspaces:
        raise fx.ScenarioError("batch %d: the current workspace %r is not one of "
                               "%r" % (batch, current, sorted(workspaces)))


def good_command(compositor, channel, batch):
    """The channel is not only alive: it still does what it is told."""
    channel.ok("layout float")
    channel.ok("move 1 200 150")
    for line in state(compositor):
        if not line.startswith("client 1 "):
            continue
        if " geom 200,150 " not in line:
            raise fx.ScenarioError("batch %d: the good `move 1 200 150` left the "
                                   "window at %r" % (batch, line))
        break
    else:
        raise fx.ScenarioError("batch %d: the window left the state" % batch)
    if channel.ok("focused")[-1].strip() != "focused 1":
        raise fx.ScenarioError("batch %d: the focus is not where it was" % batch)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    # A fixed seed: a failure is a batch and a line, not a race to reproduce
    generator = random.Random(20261203)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # The rubbish gets the socket. The channel serves one connection at a
        # time and refuses a second before it says a word — which is what a fuzz
        # that kept the harness connected would be reading: nothing
        channel = compositor.channel
        channel.ok("spawn_client %s --size 200x150 --color ff0000" % CLIENT)
        channel.ok("wait_mapped 1")
        channel.ok("layout float")
        channel.ok("move 1 200 150")

        # Ten thousand broken lines, in twenty-five batches: the number the idea
        # in `TODO.md` asks for, small enough that the scenario is a scenario
        batches = 25
        for batch in range(batches):
            channel.sock.close()
            lines = [generator.choice(GARBAGE) for _ in range(400)]
            raw(compositor, b"\n".join(lines) + b"\n")
            # The worst one on its own: a socket closed with half a command in it
            raw(compositor, b"move 1 1")
            raw(compositor, b"workspace ")

            channel = connect(compositor)
            # `close()` quits over the channel: it is this one, not the closed one
            compositor.channel = channel
            if not channel.ok("outputs"):
                raise fx.ScenarioError("batch %d: no output is named any more"
                                       % batch)
            check_state(compositor, batch)
            good_command(compositor, channel, batch)

        print("control_fuzz: %d batches of broken lines, and the channel still "
              "answers, still does what it is told, and its state is coherent"
              % batches)
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("control_fuzz", main))
