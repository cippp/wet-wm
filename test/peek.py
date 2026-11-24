#!/usr/bin/env python3
"""`peek`: the pixels the panel has, read without a frame.

`dump` damages the whole output before the capture that answers it, so the frame
in the file is one the compositor just drew: whatever the screen held before is
gone. `dump_partial` asks for a frame too. `peek` reads the buffer the output
last committed and touches nothing, which is the only way to look at a trail
that lives in that buffer without erasing it.

What the assertions pin: the picture is the last committed frame, pixel for
pixel and at full size (a crop, an offset or a wrong buffer fails), reading it
twice gives the same file (nothing was drawn in between), a named output works
like `-`, and an output that does not exist is refused instead of writing a file
full of nothing.

What it does not pin, because nothing visible would be left to compare: that no
frame was committed. The state a peek is for is the one where the committed
buffer is already wrong; with no trail in the scene, a peek and a dump of the
same state are equal by construction.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_region_equals, read_ppm

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("border = 2\nshadow = 8\n")
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        wall = compositor.dump("-")

        # What a capture of the same state writes has to be what the output
        # committed: a peek is not a render, and the frame it answers with is the
        # one the dump just made
        first = os.path.join(directory, "peek-1.ppm")
        compositor.ok("peek - %s" % first)
        check_region_equals(wall, read_ppm(first), (0, 0, WIDTH, HEIGHT),
                            "the committed frame, read without a frame",
                            max_delta=0)

        # Reading it again draws nothing, so the file is the same file
        second = os.path.join(directory, "peek-2.ppm")
        compositor.ok("peek - %s" % second)
        with open(first, "rb") as one, open(second, "rb") as other:
            if one.read() != other.read():
                raise fx.ScenarioError("two peeks of the same state differ")

        # A named output is the same thing as `-`
        name = compositor.outputs()[0]
        named = os.path.join(directory, "peek-named.ppm")
        compositor.ok("peek %s %s" % (name, named))
        check_region_equals(wall, read_ppm(named), (0, 0, WIDTH, HEIGHT),
                            "the output named instead of -", max_delta=0)

        # With a window on it, and after a frame that only the compositor's own
        # damage drew: the peek is that frame, not a render of the state
        compositor.ok("spawn_client %s --size 400x300 --color 10101080"
                      % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        partial = compositor.dump_partial("-")
        peeked = os.path.join(directory, "peek-partial.ppm")
        compositor.ok("peek - %s" % peeked)
        check_region_equals(partial, read_ppm(peeked),
                            (0, 0, WIDTH, HEIGHT),
                            "the partially drawn frame, as it is", max_delta=0)

        # An output that is not there is an error, not an empty picture
        missing = os.path.join(directory, "peek-missing.ppm")
        before = os.path.exists(missing)
        try:
            compositor.ok("peek no-such-output %s" % missing)
        except fx.ScenarioError as error:
            if "no output" not in str(error):
                raise
        else:
            raise fx.ScenarioError("peek accepted an output that is not there")
        if os.path.exists(missing) != before:
            raise fx.ScenarioError("peek wrote a file for an unknown output")

    return 0


if __name__ == "__main__":
    sys.exit(main())
