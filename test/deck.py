#!/usr/bin/env python3
"""`deck`: the master column, and the rest as a deck of cards.

The master area is `tile`'s, and every window after it is the whole area beside
it, stepped down-right and made smaller by the steps the cards behind it take.
The properties:

* with one master and three cards, every card shows its top-left corner and the
  one in front is the largest: 360 wide less two 32 px steps is 296, at 440, 472
  and 504;
* `incnmaster +1` moves the newest window of the deck into the master column as a
  second row, and the deck reflows around what is left — the master area's
  setting keeps working, as it does in `tile`;
* the cards stay inside the deck area, which is what the step being capped does
  on a small screen.

What it catches: a deck with no step (every card the same box, so the corners
are the same colour twice), a deck that divides its area into rows like `tile`
(the second card's corner is the first card's), and the master column reading
the wrong width (`mfact` ignored).
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

RED = (255, 0, 0)
BLUE = (0, 0, 255)
YELLOW = (255, 255, 0)
MAGENTA = (255, 0, 255)

CONFIG = """\
layout = deck
gaps = 0
border = 0
titlebar = none
"""

STEP = 32


def state(compositor):
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        lines = file.read().splitlines()
    windows = {}
    for line in lines:
        fields = line.split()
        if fields[0] != "client":
            continue
        at = fields.index("geom")
        x, y = (int(v) for v in fields[at + 1].split(","))
        width, height = (int(v) for v in fields[at + 2].split("x"))
        windows[" ".join(fields[fields.index("title") + 1:])] = (x, y, width,
                                                                height)
    return windows


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        for colour, title in (("ff0000", "one"), ("0000ff", "two"),
                              ("ffff00", "three"), ("ff00ff", "four")):
            compositor.spawn_client("%s --size 300x200 --color %s --title %s"
                                    % (CLIENT, colour, title))
        compositor.ok("wait_mapped 4")
        compositor.ok("settle")

        # One master (the newest window) and three cards. 360 - 2 * 32 = 296
        frame = compositor.dump("-")
        check_pixel(frame, 10, 300, "the master column", want=MAGENTA)
        check_pixel(frame, 450, 10, "the card in front", want=YELLOW)
        check_pixel(frame, 780, 580, "the last and smallest", want=RED)
        compositor.ok("settle")
        boxes = state(compositor)
        expect(boxes.get("four") == (0, 0, 440, 600),
               "the master is %r, not the whole column" % (boxes.get("four"),))
        expect(boxes.get("three") == (440, 0, 360 - 2 * STEP,
                                      600 - 2 * STEP),
               "the first card is %r" % (boxes.get("three"),))
        expect(boxes.get("two") == (440 + STEP, STEP,
                                    360 - 2 * STEP, 600 - 2 * STEP),
               "the second card is %r" % (boxes.get("two"),))
        expect(boxes.get("one") == (440 + 2 * STEP, 2 * STEP,
                                    360 - 2 * STEP, 600 - 2 * STEP),
               "the third card is %r" % (boxes.get("one"),))

        # A second master: the newest deck window moves into the column, the
        # deck reflows with what is left
        compositor.ok("key i")
        frame = compositor.dump("-")
        check_pixel(frame, 200, 150, "the first master row", want=MAGENTA)
        check_pixel(frame, 200, 450, "the second", want=YELLOW)
        check_pixel(frame, 450, 10, "the card in front now", want=BLUE)
        check_pixel(frame, 780, 580, "and the one behind it", want=RED)
        compositor.ok("settle")
        boxes = state(compositor)
        expect(boxes.get("four") == (0, 0, 440, 300)
               and boxes.get("three") == (0, 300, 440, 300),
               "the two masters are %r and %r"
               % (boxes.get("four"), boxes.get("three")))
        expect(boxes.get("two") == (440, 0, 360 - STEP, 600 - STEP),
               "the card in front with two masters is %r"
               % (boxes.get("two"),))

        # The column's width is `mfact`'s, as in `tile`: three steps back
        compositor.ok("key h")
        compositor.ok("key h")
        frame = compositor.dump("-")
        check_pixel(frame, 200, 150, "the masters after setmfact", want=MAGENTA)
        check_pixel(frame, 370, 150, "the deck beside them", want=BLUE)
        compositor.ok("settle")
        boxes = state(compositor)
        master = boxes.get("four")
        expect(master is not None and master[2] < 440,
               "setmfact did not move the column: %r" % (master,))

        if compositor.process.poll() is not None:
            raise fx.ScenarioError("the compositor exited: %s"
                                   % compositor.log_tail())

    print("deck: the master column, and the rest as cards that show their "
          "corner")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("deck", main))
