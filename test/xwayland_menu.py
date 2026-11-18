#!/usr/bin/env python3
"""An X11 menu is a picture the pointer can click.

An override-redirect X11 window — the menu an X11 program opens, a tooltip, a
drag icon — is not a window in this WM's sense: no layout, no rules, no focus.
It is drawn above the window it belongs to, and the question here is the one
thing that makes it a menu rather than a picture: the pointer lands on it, and a
click through the seat reaches the program that opened it.

The menu is xterm's own: Ctrl+Button1 pops up the terminal's options menu, an
override-redirect window at the pointer. That click is made at the X level
(`xdotool`), because the binding is the program's and not something the seat has
to know about. What the scenario measures is everything after it:

* the pointer is on the menu: `pointer 420 340` answers with a surface under the
  pointer and *no client* — the menu is not a window, and that point is one the
  terminal underneath never hears about;
* the menu is drawn: the capture is no longer the terminal's own background over
  the area the menu covers (a mean absolute difference of a few units, measured
  against the frame taken before the menu was opened);
* the click through the seat closes it: xterm pops its menu down on the click it
  receives, and the point is the terminal again — the click went into X at the
  menu, which is only possible if the seat sent it to the menu's surface.

The first property the scenario checks belongs to the terminal itself:
`pointer 400 300` over a tiled xterm answers with client 1. That is not
decoration. The input shape of an X11 window is read when Xwayland's window is
still 1x1 and grown afterwards, and a client that sets no shape never sends the
ShapeNotify that would correct it: without the re-read on resize (in the fork's
xwm) a window accepts the pointer on 1x1 at its origin and nowhere else, which
is what this line catches.

Mutations caught: a pointer that only knows about clients and layer surfaces
(`pointer 420 340` answers with no surface at all, and the menu is still up
after the click); an xwm that reads the input shape once, at creation (the
terminal's own point answers with no client); an unmanaged tree that is not
above the windows it belongs to (the menu is drawn under the terminal and the
capture does not change).

Skipped when the machine has no Xwayland, no xterm or no xdotool: like the other
X11 scenario, this one needs programs outside the tree.
"""

import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import region_mean_difference

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600

CONFIG = "layout = tile\nborder = 0\ngaps = 0\nout_gaps = 0\n"

# Where the menu is asked to open: inside the terminal, with room to the right
# and below it for the menu itself, and a point well inside the menu
OPEN_X, OPEN_Y = 400, 300
MENU_X, MENU_Y = 420, 340

# The area the menu covers, from where it opens: a menu is a column of items
MENU_BOX = (OPEN_X, OPEN_Y, 200, 200)

# A menu drawn over a plain terminal is a few units of difference on average:
# dark items on the terminal's own red. Zero means nothing was drawn
MENU_DRAWN = 1.0

# A terminal that does nothing and waits: the window only has to be there
KEEP = "#!/bin/sh\ncat > /dev/null\n"


def state(compositor):
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        return file.read().splitlines()


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def pointer_at(compositor, x, y, button=None):
    """What the compositor has under a point: `pointer <client> surface <0|1>`.

    Asked for on the channel rather than read from `state`: the question is the
    seat's pointer, and a point can be over a surface that is not a window at
    all — the answer a capture cannot give.
    """
    command = "pointer %d %d" % (x, y)
    if button is not None:
        command += " %d" % button
    fields = compositor.channel.line(command).split()
    return {
        "client": int(fields[2]),
        "surface": int(fields[4]) == 1,
    }


def wait_pointer(compositor, x, y, client, what, timeout=10):
    """Waits for the pointer over a point to be what the test expects.

    The menu is opened by a program, so it appears when that program gets to it;
    polling the compositor's own answer is what keeps the scenario from sleeping
    for a fixed time and hoping.
    """
    deadline = time.monotonic() + timeout
    while True:
        answer = pointer_at(compositor, x, y)
        if answer["client"] == client and answer["surface"]:
            return answer
        if time.monotonic() > deadline:
            raise fx.ScenarioError(
                "the pointer at (%d, %d) never landed on %s: %s"
                % (x, y, what, answer))
        time.sleep(0.02)


def x_tool(compositor, program, *args, wait=True):
    display = compositor.ok("xwayland")[0].split()[1]
    env = dict(os.environ, DISPLAY=display,
               XDG_RUNTIME_DIR=compositor.runtime)
    process = subprocess.run([program] + list(args), capture_output=True,
                             text=True, env=env, timeout=20)
    if wait and process.returncode != 0:
        raise fx.ScenarioError("%s failed: %s"
                               % (program, process.stderr.strip()))
    return process


def open_menu(compositor):
    """Ctrl+Button1, held down, at the X level: xterm's own menu binding.

    Held, because an X11 menu pops up on the press and chooses on the release:
    the release is the click this scenario sends through the seat.
    """
    for args in (("mousemove", str(OPEN_X), str(OPEN_Y)),
                 ("keydown", "ctrl"),
                 ("mousedown", "1")):
        x_tool(compositor, "xdotool", *args)


def close_menu(compositor):
    """The button and the key that opened it, let go.

    The menu is already down by then — this only leaves X in the state a person
    would. xdotool is not asked to succeed: a menu that closed under it is a
    release with nothing left to release.
    """
    for args in (("mouseup", "1"), ("keyup", "ctrl")):
        x_tool(compositor, "xdotool", *args, wait=False)


def main():
    for program in ("Xwayland", "xterm", "xdotool"):
        if shutil.which(program) is None:
            print("skipped: %s is not installed" % program)
            return 77

    directory = tempfile.mkdtemp(prefix="wet-xwayland-menu-")
    keep = os.path.join(directory, "keep.sh")
    with open(keep, "w") as file:
        file.write(KEEP)
    os.chmod(keep, 0o755)
    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write(CONFIG)

    os.environ["WET_CONFIG"] = config
    compositor = fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"])
    try:
        compositor.channel.command(
            "spawn_client xterm -T wetx11 -bg red -fg white -fa monospace"
            " -fs 12 -e %s" % keep, timeout=20)
        compositor.ok("wait_mapped 1")
        base = frame(compositor)

        # The terminal takes the pointer where it is drawn: a window whose input
        # shape was read at 1x1 and never again answers with no client here
        wait_pointer(compositor, OPEN_X, OPEN_Y, 1, "the terminal")

        open_menu(compositor)
        # A menu is a surface and not a window: the answer at a point over it
        # names no client, which is what tells it apart from the terminal
        wait_pointer(compositor, MENU_X, MENU_Y, 0, "the menu")

        drawn = frame(compositor)
        difference = region_mean_difference(base, drawn, MENU_BOX)
        if difference <= MENU_DRAWN:
            raise fx.ScenarioError(
                "the menu was not drawn: mean difference %.2f in %s, expected"
                " more than %.1f" % (difference, MENU_BOX, MENU_DRAWN))

        # The click through the seat: it goes to the surface under the pointer,
        # and xterm pops the menu down on the click it receives
        pointer_at(compositor, MENU_X, MENU_Y, button=1)
        wait_pointer(compositor, MENU_X, MENU_Y, 1, "the terminal again")
        after = frame(compositor)
        difference = region_mean_difference(base, after, MENU_BOX)
        if difference > MENU_DRAWN:
            raise fx.ScenarioError(
                "the menu is still drawn after the click: mean difference"
                " %.2f in %s, expected at most %.1f"
                % (difference, MENU_BOX, MENU_DRAWN))

        close_menu(compositor)
        # The menu came down on this WM's click and not on xdotool's release:
        # the terminal is the surface at that point before the release is sent
        wait_pointer(compositor, MENU_X, MENU_Y, 1, "the terminal")

        lines = state(compositor)
        if not any(line.startswith("client 1 ") for line in lines):
            raise fx.ScenarioError("the terminal left: %s" % lines)
    finally:
        compositor.close()


if __name__ == "__main__":
    try:
        main()
    except fx.ScenarioError as error:
        print("FAIL: %s" % error)
        sys.exit(1)
