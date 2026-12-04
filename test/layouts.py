#!/usr/bin/env python3
"""dwl's three layouts: tile, float, monocle, and what each one does to a pixel.

Three windows in three colours, so every assertion names the window it expects:

* `layout tile`: blue in the master column, green above red on the right;
* `layout monocle`: every window takes the whole area, so what is on screen is one
  colour — the focused window's, because focus is what raises it — and focusing
  another window changes the whole frame to that window's colour;
* `layout float`: the same picture, pixel for pixel — dwl's floating layout keeps
  the boxes the windows have, and the picture is the monocle one here, so a
  layout that placed anything at all would show the column instead;
* `layout tile` again: the column is back.

Then a compositor started from a file that says `layout = monocle`: one window
fills the screen. Switching it to `tile` and pressing `reload` leaves it tiled —
the file's layout is the one the compositor starts in, and a reload is not a
reason to take the windows back to it.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_equal, check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 300, 200

RED = (255, 0, 0)
GREEN = (0, 255, 0)
BLUE = (0, 0, 255)


def write_config(directory, lines):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("".join(line + "\n" for line in lines))
    return path


def tiled(compositor):
    compositor.ok("layout tile")
    compositor.ok("settle")
    return compositor.dump("-")


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def whole(frame, colour, what):
    """The one colour a monocle screen shows, at both ends of it."""
    check_pixel(frame, 100, 100, what, want=colour)
    check_pixel(frame, WIDTH - 20, HEIGHT - 20, what, want=colour)


def main():
    directory = tempfile.mkdtemp()
    os.environ["WET_CONFIG"] = write_config(directory, ["# the defaults"])

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for colour in ("ff0000", "00ff00", "0000ff"):
            compositor.spawn_client("%s --size %dx%d --color %s"
                                    % (CLIENT, WIN_W, WIN_H, colour))

        tiled_frame = tiled(compositor)
        check_pixel(tiled_frame, 100, 100, "the master in the tiled layout",
                    want=BLUE)
        check_pixel(tiled_frame, 500, 100, "the stack's first row", want=GREEN)
        check_pixel(tiled_frame, 500, 400, "the stack's last row", want=RED)

        # Monocle: one window fills the screen, and it is the focused one
        compositor.ok("layout monocle")
        whole(frame(compositor), BLUE, "monocle, with blue focused")
        compositor.ok("focus 1")
        whole(frame(compositor), RED, "monocle, with red focused")
        compositor.ok("focus 2")
        monocle_frame = frame(compositor)
        whole(monocle_frame, GREEN, "monocle, with green focused")

        # Float: nothing is placed, so the picture is the one above — a
        # re-arrangement here would take the full-screen windows back to the
        # column, which is the difference this comparison can see
        compositor.ok("layout float")
        check_equal(monocle_frame, frame(compositor),
                    "the floating layout keeps the boxes it found")

        tiled_again = tiled(compositor)
        check_pixel(tiled_again, 100, 100, "the column after monocle",
                    want=BLUE)
        check_pixel(tiled_again, 500, 400, "the stack after monocle", want=RED)

        # A name that is not a layout is refused, and nothing moves
        try:
            compositor.ok("layout nosuch")
        except fx.ScenarioError as error:
            if "unknown layout" not in str(error):
                raise
        else:
            raise fx.ScenarioError("`layout nosuch` was accepted")

    # The file's layout is the one the compositor starts in
    os.environ["WET_CONFIG"] = write_config(directory,
                                               ["layout = monocle"])
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size %dx%d --color ff0000"
                                % (CLIENT, WIN_W, WIN_H))
        compositor.wait_mapped(1)
        whole(frame(compositor), RED, "a compositor started in monocle")

        # ...and a reload does not take the windows back to it
        compositor.spawn_client("%s --size %dx%d --color 00ff00"
                                % (CLIENT, WIN_W, WIN_H))
        compositor.wait_mapped(2)
        tiled_frame = tiled(compositor)
        check_pixel(tiled_frame, 100, 100, "switched to tile", want=GREEN)
        compositor.ok("reload")
        after = frame(compositor)
        check_equal(tiled_frame, after, "reload leaves the layout where it is")

    print("layouts: tile, float and monocle, and the file's layout is the "
          "starting one")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("layouts", main))
