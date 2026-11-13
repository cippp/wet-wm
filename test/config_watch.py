#!/usr/bin/env python3
"""The config file, read again when it is edited — without `reload`.

A person edits `~/.config/new-wm/config` in one window and watches the
compositor in another; asking them to remember a key as well is the kind of thing
a config file exists to avoid. Nothing here sends `reload`: every change below is
a write to the file, and the screen has to follow.

* `wallpaper_color` goes red to green, then to a colour of its own (`#123456`,
  which no default produces). The wallpaper is the cheapest thing to assert in
  pixels and needs no client, so an edit that is noticed is visible.
* A file that does not parse keeps what is on screen: the compositor does not
  fall back to the defaults, and it does not fall back to black. The half-written
  file an editor leaves behind is the case that matters — and the colour kept
  here is the odd one, so a fallback to the defaults would fail the check.
* After that, a good edit is applied again — the bad one does not stop the watch.

The waits are the watcher's own second plus the settle; a scenario that waited
for nothing would pass on a compositor that never reads the file, which is what
the first assertion is there to fail.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600

RED = (255, 0, 0)
GREEN = (0, 255, 0)
ODD = (0x12, 0x34, 0x56)
BLUE = (0, 0, 255)


def write(path, text):
    with open(path, "w") as file:
        file.write(text)


def pump(compositor, what, want, timeout=15.0):
    """The frame in which the middle of the screen is `want`, or a failure."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        compositor.ok("settle")
        frame = compositor.dump("-")
        if pixel(frame, WIDTH // 2, HEIGHT // 2) == tuple(want):
            return frame
    raise fx.ScenarioError("%s: the middle of the screen never became %r "
                           "(it is %r)" % (what, want,
                                           pixel(frame, WIDTH // 2, HEIGHT // 2)))


def hold(compositor, seconds):
    """Let the compositor's loop run for `seconds`: a tick that is not run
    cannot read anything, and this is the wait a change needs to be noticed."""
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        compositor.ok("settle")
        time.sleep(0.05)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")

    write(path, "wallpaper_color = ff0000\n")
    os.environ["NEW_WM_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        frame = pump(compositor, "the colour the compositor started with", RED)
        check_pixel(frame, 20, 20, "the screen's corner", want=RED)

        # An edit, and no `reload`
        write(path, "wallpaper_color = 00ff00\n")
        frame = pump(compositor, "the colour after an edit", GREEN)
        check_pixel(frame, 20, 20, "the corner after an edit", want=GREEN)

        # A colour the defaults do not have, so that a config that failed and
        # fell back to them cannot pass for a config that was kept
        write(path, "wallpaper_color = #123456\n")
        frame = pump(compositor, "the colour of a second edit", ODD)

        # A file that does not parse: the screen keeps what it had, and the
        # compositor keeps running
        write(path, "wallpaper_color = not-a-colour\n")
        hold(compositor, 2.5)
        frame = compositor.dump("-")
        check_pixel(frame, WIDTH // 2, HEIGHT // 2,
                    "the middle after a broken edit", want=ODD)
        check_pixel(frame, 20, 20, "the corner after a broken edit", want=ODD)

        # And a good edit after a bad one is still read
        write(path, "wallpaper_color = 0000ff\n")
        frame = pump(compositor, "the colour after a fixed edit", BLUE)
        check_pixel(frame, 20, 20, "the corner after a fixed edit", want=BLUE)


if __name__ == "__main__":
    main()
