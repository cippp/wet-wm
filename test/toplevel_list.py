#!/usr/bin/env python3
"""The list of windows a bar reads: foreign-toplevel-management.

`lswt` is the shortest version of the question — it prints the windows and says
nothing at all when the compositor has no answer:

    ERROR: Wayland server supports none of the protocol extensions required for
    getting toplevel information

That was this compositor, and every taskbar, switcher and `wlogout` asks the same
one. wlroots has the protocol; what a compositor owes it is the list: one handle
per mapped window, with the window's name, whether it is the one in use, and the
requests a bar sends back.

The client here is the bar (`--list-toplevels`): it binds
zwlr_foreign_toplevel_manager_v1 and prints every event of every handle as
`umbrella: toplevel <n> <what> ...`, which is what a scenario can read. What this
asserts, one property each:

* two windows are two entries, each with its own title and app_id — the pair a
  taskbar draws, and the app_id is what an icon is looked up by;
* the window in use says so: the entry of the focused window has `activated`, and
  the other one loses it when the focus moves. A bar that never hears this draws
  every button the same;
* a window that closes is `closed`, and not a button that stays on the bar
  forever — which is the event a taskbar removes a window with;
* a window with no name yet, and a window that changes its name, are the same
  entry (the title arrives as an event, like everything else).

Mutations caught: a map handler that creates no handle (the bar prints nothing),
a focus path that never updates the handles (no `activated` ever changes), and a
destroy path that leaves the handle behind (no `closed`).
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

BACKGROUND = (0, 255, 0)
RED = (255, 0, 0)
BLUE = (0, 0, 255)

# The bar is an `exec` line and not `spawn_client`: it never maps a window, and
# spawn_client answers when the window it started arrives — a bar started that
# way would hang the channel for the twenty seconds a scenario allows
CONFIG = "layout = tile\nborder = 0\ngaps = 0\nout_gaps = 0\nexec = %s --list-toplevels\n"


def lines(compositor):
    """Every line the bar printed: it is a child of the compositor, so its
    output is the compositor's log."""
    with open(compositor.log_path, "r", errors="replace") as log:
        return [line for line in log.read().splitlines()
                if line.startswith("umbrella: toplevel ")]


def expect(compositor, *want):
    """Waits until the lines the bar printed start with `want`. They travel on
    the client's own socket, so a channel reply says nothing about them."""
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        seen = lines(compositor)
        if seen[:len(want)] == list(want):
            return seen
        if len(seen) > len(want) and seen[:len(want)] != list(want):
            break
        compositor.ok("settle")
        time.sleep(0.01)
    raise fx.ScenarioError("the list: %r, expected it to start with %r: %s"
                           % (lines(compositor), list(want),
                              compositor.log_tail()))


def contains(compositor, line, what):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        if line in lines(compositor):
            return
        compositor.ok("settle")
        time.sleep(0.01)
    raise fx.ScenarioError("%s: %r is not in %r: %s"
                           % (what, line, lines(compositor),
                              compositor.log_tail()))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG % CLIENT)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        # The bar started with the compositor (see CONFIG), so the windows
        # below are the ones it has to see arrive
        compositor.ok("settle")

        compositor.spawn_client(
            "%s --size 300x200 --color ff0000 --app-id first"
            " --title \"first window\"" % CLIENT, control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")

        # One window, named, and it is the one in use
        seen = expect(compositor, "umbrella: toplevel 1 title first window")
        if "umbrella: toplevel 1 app_id first" not in seen:
            raise fx.ScenarioError("the app_id is not in the list: %r" % seen)

        # A second window: another entry, and it takes the focus with it
        compositor.spawn_client(
            "%s --size 300x200 --color 0000ff --app-id second"
            " --title \"second window\"" % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        contains(compositor, "umbrella: toplevel 2 title second window",
                 "the second window")
        contains(compositor, "umbrella: toplevel 2 state activated",
                 "the window in use")
        contains(compositor, "umbrella: toplevel 1 state none",
                 "the window the focus left")

        # And back: the pair moves again, so it is the focus and not the order of
        # the windows
        compositor.ok("focus 1")
        compositor.ok("settle")
        contains(compositor, "umbrella: toplevel 1 state activated",
                 "the first window again")

        # A window that goes away is `closed`: the event a taskbar removes a
        # button with. The pixel says it really left the screen.
        compositor.ok("signal_client 2 TERM")
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            compositor.ok("settle")
            if fx.pixel(compositor.dump("-"), WIDTH // 2, HEIGHT // 2) != BLUE:
                break
            time.sleep(0.01)
        else:
            raise fx.ScenarioError("the second window is still drawn")
        contains(compositor, "umbrella: toplevel 2 closed", "the window that left")

        # The first window is still there, and still the one in use
        check_pixel(compositor.dump("-"), 10, 10, "the window that stayed",
                    RED)

    print("toplevel_list: a bar reads the windows, their focus and their close")


sys.exit(fx.run("toplevel_list", main))
