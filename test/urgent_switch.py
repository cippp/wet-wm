#!/usr/bin/env python3
"""`switchurgent`: an activation request from another workspace brings the screen.

The everyday case: the person is on workspace 1, clicks a link in a terminal, and
the browser is already open on workspace 3. The browser sends an xdg-activation
request for its window. By default the window is only marked urgent (the
infobar's cell offers the move); with `rule = firefox * switchurgent` the WM goes
to the window's workspace and focuses it.

What it catches: the flag parsed and dumped but never read in
`handle_request_activate()`, a switch that leaves the focus where it was, and a
rule that changes the default behaviour of a window it does not match.
"""

import os
import tempfile
import time

import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600


def focused(compositor):
    reply = compositor.ok("focused")
    if len(reply) != 1 or not reply[0].startswith("focused "):
        raise fx.ScenarioError("focused answered %r" % (reply,))
    return int(reply[0].split()[1])


def workspace(compositor):
    reply = compositor.ok("workspace")
    if len(reply) != 1 or not reply[0].startswith("workspace "):
        raise fx.ScenarioError("workspace answered %r" % (reply,))
    return int(reply[0].split()[1])


def wait_for(compositor, what, want, got):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        compositor.ok("settle")
        if got(compositor) == want:
            return
    raise fx.ScenarioError("%s: got %r, expected %r" % (what, got(compositor),
                                                        want))


def main():
    # 1. A matching rule: the activation from workspace 2 takes the screen there
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("layout = tile\nrule = firefox * switchurgent\n")
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff0000 "
                                "--app-id other" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.spawn_client("%s --size 300x200 --color 0000ff "
                                "--app-id firefox" % CLIENT, control=True)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")

        # The blue window goes to workspace 2; the screen stays on 1
        compositor.ok("key super+shift+2")
        wait_for(compositor, "the blue window sent away", 1,
                 lambda c: workspace(c))
        compositor.ok("settle")

        # Its activation request brings workspace 2 and gives it the focus
        compositor.client_command("activate")
        wait_for(compositor, "the activation from workspace 2", 2,
                 lambda c: workspace(c))
        wait_for(compositor, "the focus after the switch", 2,
                 lambda c: focused(c))

    # 2. No rule: the same request leaves the screen alone
    path = os.path.join(directory, "config-plain")
    with open(path, "w") as file:
        file.write("layout = tile\n")
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff0000 "
                                "--app-id other" % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.spawn_client("%s --size 300x200 --color 0000ff "
                                "--app-id firefox" % CLIENT, control=True)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")

        compositor.ok("key super+shift+2")
        wait_for(compositor, "the blue window sent away", 1,
                 lambda c: workspace(c))
        compositor.client_command("activate")
        compositor.ok("settle")
        compositor.ok("settle")
        if workspace(compositor) != 1:
            raise fx.ScenarioError("without a rule, the activation switched "
                                   "to workspace %d" % workspace(compositor))

    print("urgent_switch: switchurgent takes the screen to the window that "
          "asks, and leaves it alone without the rule")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("urgent_switch", main))
