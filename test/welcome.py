#!/usr/bin/env python3
"""A session with no config file says so, once, and then gets out of the way.

The defaults are a working compositor, and a person who never read the file would
never guess that a key opens a launcher or where the file goes. The plate is the
WM's own — the toast's path, a few lines of text — and it is a signpost: the
first key or press takes it down and it does not come back in the session.

What the scenario asserts, one property each:

* a session whose `$WET_CONFIG` names a file that is not there shows the plate,
  centred, with the backdrop around it;
* the log carries the same lines, with the path the file would have, because a
  session manager's log is where a person looks when the screen is not theirs;
* the first key takes the plate down and nothing else: the key is still the key;
* a session with a config file — even an empty one — has no plate at all;
* a file that is there and does not parse gets the toast and not the signpost:
  the message is about a line, and a person with a file needs the line.

Mutations caught: the plate shown whatever the session read (the empty-file
session has one); the plate left up after the first key (the key that opens a
menu would open it over the signpost); the missing file treated as a broken one
(the log has "keeping the defaults" and no signpost).
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600

# The defaults: a green backdrop and the toast's plate colour
BACKDROP = (0, 255, 0)
PLATE = (0x1d, 0x20, 0x21)


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def read_log(compositor):
    with open(compositor.log_path, "r", errors="replace") as file:
        return file.read()


def plate_pixels(image):
    """The lines of the middle of the screen that are the plate: enough to know
    it is there and where it ends."""
    ys = [y for y in range(HEIGHT) if pixel(image, WIDTH // 2, y) == PLATE]
    return (min(ys), max(ys)) if ys else None


def run(exe, config_text, config_exists):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    if config_exists:
        with open(path, "w") as file:
            file.write(config_text)
    os.environ["WET_CONFIG"] = path
    return directory, path


def main():
    # A file that is not there: the session has nothing, and says so
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        image = frame(compositor)
        span = plate_pixels(image)
        if span is None:
            raise fx.ScenarioError("a session with no config file shows no "
                                   "plate")
        if span[0] <= 0 or span[1] >= HEIGHT - 1:
            raise fx.ScenarioError("the plate is not a plate: it covers the "
                                   "screen")
        # ...and it is a plate and not the backdrop: the two corners are green
        check_pixel(image, 4, 4, "the backdrop beside the plate", want=BACKDROP)
        check_pixel(image, WIDTH - 5, HEIGHT - 5, "the other corner",
                    want=BACKDROP)

        log = read_log(compositor)
        for line in ("no config file yet", "the menu: type a name",
                     "The file: %s" % path):
            if line not in log:
                raise fx.ScenarioError("the signpost's log has no %r: %s"
                                       % (line, log[-600:]))

        # The first key takes it down, and is still the key it was
        compositor.ok("key tab")
        image = frame(compositor)
        if plate_pixels(image) is not None:
            raise fx.ScenarioError("the plate is still up after a key")
        check_pixel(image, WIDTH // 2, HEIGHT // 2, "the screen after a key",
                    want=BACKDROP)
        frame(compositor)
        if plate_pixels(image) is not None:
            raise fx.ScenarioError("the plate came back")

    # A file that is there and says nothing: no plate
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("# an empty file is a file\\n")
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        image = frame(compositor)
        if plate_pixels(image) is not None:
            raise fx.ScenarioError("a session with a config file shows the "
                                   "signpost")
        check_pixel(image, WIDTH // 2, HEIGHT // 2, "the screen with a file",
                    want=BACKDROP)
        if "no config file yet" in read_log(compositor):
            raise fx.ScenarioError("the log says there is no file, and there "
                                   "is one")

    # A file that is there and has a line that does not read: the toast, at the
    # top and naming the line — not the signpost, which is for a session with no
    # file at all. The rest of the file is still the file
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("this is not a line the parser knows\\n")
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        image = frame(compositor)
        log = read_log(compositor)
        if "wet: config: line 1" not in log:
            raise fx.ScenarioError("a broken line is not reported: %s"
                                   % log[-600:])
        if "no config file yet" in log:
            raise fx.ScenarioError("a broken file is treated as a missing one")
        span = plate_pixels(image)
        if span is None:
            raise fx.ScenarioError("a broken line shows no toast")
        if span[1] >= HEIGHT // 2:
            raise fx.ScenarioError("a broken line shows the signpost, not the "
                                   "toast: rows %r..%r" % span)

    print("welcome: a session with no config file says what to type, once")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("welcome", main))
