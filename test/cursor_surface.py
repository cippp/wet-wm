#!/usr/bin/env python3
"""The pointer image a client draws for itself: `wl_pointer.set_cursor`.

A game does not ask for a theme shape — SDL makes its own crosshair bitmap and
sets it, and hides the pointer when it wants none. The request arrives on the
seat (`request_set_cursor`), and the compositor's answer has three parts, the
same three dwl's `setcursor()` has: the surface replaces the image, no surface
hides the pointer, and only the client the pointer is over may change it — a
window that is not under the pointer has nothing to say about what the pointer
looks like.

What it catches: a compositor with no listener at all, which leaves the theme
image of the last shape on screen over a game that asked for a crosshair (the
symptom this was written from: 0ad with a text cursor in the middle of the
battlefield), and one that lets a client that lost the pointer focus set the
image anyway.

The fixture has no cursor to draw on, so what is read is the compositor's own
answer: the lines it logs when the request arrives, which are the decision the
session acts on. `--test -d` is the fixture with the debug log on.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

# Two tiled windows side by side: the second one is the master column, so the
# first is in the stack on the right. 100 and 600 are inside the two, well away
# from the border
RIGHT = (600, 300)
LEFT = (100, 300)

CONFIG = """\
layout = tile
gaps = 0
smart_border = 0
"""

ACCEPTED = "wet: cursor image from the focused client"
# The theme's arrow, put back when the pointer leaves a client's image
THEME = "wet: cursor image: the theme's again"
# The Xwayland seat client asks to hide the pointer at startup (": hidden"),
# which is refused as well; what this scenario sends is a surface
REFUSED = "wet: cursor image from a client with no pointer focus: a surface"


def expect(condition, message):
    if not condition:
        raise SystemExit("cursor_surface: " + message)


def log_lines(compositor):
    with open(compositor.log_path, "r", errors="replace") as file:
        return file.read().splitlines()


def count(compositor, text):
    return sum(1 for line in log_lines(compositor) if text in line)


def wait_more(compositor, text, before, what, timeout=5):
    """The compositor's answer to one request is a line in its log."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if count(compositor, text) > before:
            return
        time.sleep(0.02)
    raise SystemExit("cursor_surface: %s: no new %r: %s"
                     % (what, text, "\n".join(
                         line for line in log_lines(compositor)
                         if "cursor image" in line)[-600:]))


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test", "-d"]) as compositor:
        # The window the pointer will be over draws its own image from the start;
        # the other one has none, and is what the pointer goes to when the first
        # one has to lose the focus
        compositor.spawn_client("%s --size 300x200 --color ff0000 --cursor 00ff00"
                                % CLIENT, control=True)
        compositor.spawn_client("%s --size 300x200 --color 0000ff" % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")

        # Over the window with the image it drew: the enter is its serial, and
        # the compositor takes the surface
        compositor.ok("pointer_motion %d %d" % RIGHT)
        compositor.ok("settle")
        wait_more(compositor, ACCEPTED, 0, "enter")
        expect("a surface" in "\n".join(line for line in log_lines(compositor)
                                       if ACCEPTED in line),
               "the image the client set is not the surface: %s"
               % "\n".join(log_lines(compositor)[-5:]))

        # A request from the focused client, after the first one: the game swaps
        # its image while the pointer stays where it is
        before = count(compositor, ACCEPTED)
        compositor.client_command("cursor ff0000")
        wait_more(compositor, ACCEPTED, before, "swap")
        expect(count(compositor, ACCEPTED) == before + 1,
               "the second image was not taken: %d, then %d"
               % (before, count(compositor, ACCEPTED)))

        # The pointer goes to the other window: the first one is no longer the
        # client the pointer is over, and its request is refused — a window that
        # does not have the pointer cannot paint it
        compositor.ok("pointer_motion %d %d" % LEFT)
        compositor.ok("settle")
        before_refused = count(compositor, REFUSED)
        before_accepted = count(compositor, ACCEPTED)
        compositor.client_command("cursor 0000ff")
        wait_more(compositor, REFUSED, before_refused, "refused")
        expect(count(compositor, REFUSED) == before_refused + 1,
               "the refused request was not reported once: %d, then %d"
               % (before_refused, count(compositor, REFUSED)))
        expect(count(compositor, ACCEPTED) == before_accepted,
               "a client without the pointer focus changed the image")

        # Back over it: the enter is a new serial, and the image it drew is the
        # one the compositor takes again
        before = count(compositor, ACCEPTED)
        compositor.ok("pointer_motion %d %d" % RIGHT)
        compositor.ok("settle")
        wait_more(compositor, ACCEPTED, before, "back")
        expect(count(compositor, ACCEPTED) > before,
               "the window did not take its own image back on the enter")

        # The other half of the protocol: no surface is a hidden pointer, and it
        # stays hidden while the pointer is over the client that asked
        before = count(compositor, "hidden")
        compositor.client_command("cursor off")
        wait_more(compositor, "hidden", before, "hidden")
        expect(count(compositor, THEME) == 0,
               "the theme's image came back over the client that hid it")

        # ...and it is not the desktop's to hide. An empty workspace is a place
        # no client answers for: the pointer leaves the surface that asked, and
        # the theme's arrow is what has to be on it — without this the pointer is
        # not drawn there at all, and nothing on an empty desktop asks for it
        # back (the symptom: no pointer after switching to a workspace with no
        # windows, behind a client that hid it)
        compositor.ok("workspace 2")
        compositor.ok("settle")
        wait_more(compositor, THEME, 0, "theme")
        expect(count(compositor, THEME) == 1,
               "the theme's image is not back on an empty workspace: %s"
               % "\n".join(log_lines(compositor)[-5:]))

        # Once: a moved pointer over the empty desktop is the same answer, not a
        # new one, so the image is not rebuilt on every motion
        compositor.ok("pointer_motion 300 200")
        compositor.ok("pointer_motion 320 220")
        compositor.ok("settle")
        expect(count(compositor, THEME) == 1,
               "the theme's image was set again with no client to take it "
               "from: %d times" % count(compositor, THEME))

    print("cursor_surface: the image a client draws is the pointer, and only "
          "while it has it")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("cursor_surface", main))
