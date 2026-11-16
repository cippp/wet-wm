#!/usr/bin/env python3
"""`sendfollow <n>`: the window goes to workspace n, and the screen follows it.

`send` leaves you where you are — it is what you want for putting a window out of
the way. Following is the other half: the window is one you are working on, and
the workspace it goes to is the one you want to see.

What it catches: an action that moves the window and stays (that is `send`), one
that switches and leaves the window behind, and a key the parser accepts without
knowing what it means.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

CONFIG = """layout = tile
mod = alt
bind alt+shift+j = sendfollow 2
"""

MAGENTA = (255, 0, 255)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["NEW_WM_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff00ff" % CLIENT,
                                control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")

        compositor.ok("key alt+shift+j")

        reply = compositor.ok("workspace")
        if reply != ["workspace 2"]:
            raise fx.ScenarioError("the screen is on %r, not workspace 2"
                                   % (reply,))

        # The window went with it: workspace 2 is the one on screen, and the
        # window is drawn on it
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            compositor.ok("settle")
            if pixel(compositor.dump("-"), WIDTH // 2, HEIGHT // 2) == MAGENTA:
                break
        else:
            raise fx.ScenarioError("the window is not on the workspace the "
                                   "screen went to")

        # ...and workspace 1 has nothing on it any more
        compositor.ok("workspace 1")
        compositor.ok("settle")
        got = pixel(compositor.dump("-"), WIDTH // 2, HEIGHT // 2)
        if got == MAGENTA:
            raise fx.ScenarioError("the window stayed on workspace 1")

    print("send_follow: the window moves to the workspace and the screen "
          "follows it")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("send_follow", main))
