#!/usr/bin/env python3
"""A session with no config file shows the signpost and opens the menu by itself.

The defaults are a working compositor, and a person who never read the file would
never guess that a key opens a launcher or where the file goes. The plate is the
WM's own — the error plate's mechanism, one copy per enabled output, sticky —
and the launcher opens once, by itself, with no key to press: a new session has
no terminal and no window, and the menu is the only way to a program.

What the scenario asserts, one property each:

* a session whose `$WET_CONFIG` names a file that is not there opens the menu
  (the `type` command only answers while a menu is open) and shows the plate;
* the plate is on every enabled output, the first and one that arrives with
  `add_output`, centred, with the backdrop around it;
* the log carries the same lines, with the path the file would have, because a
  session manager's log is where a person looks when the screen is not theirs;
* Escape closes only the menu: the plate stays on both outputs, and a bound
  key does not take it down either;
* a click on the plate takes it off every output;
* a `reload` with a valid file takes the plate off and does not reopen the menu;
* a session with a config file — even an empty one — has no plate and no menu;
* a file that is there and does not parse gets the toast and not the signpost:
  the message is about a line, and a person with a file needs the line.

Mutations caught: the plate shown whatever the session read (the empty-file
session has one); the menu not opened on `config_none` (the first `type` is
refused); the plate only on the first output (the added output has none); the
plate taken down by a bound key (`welcome_close()` in `handle_keybinding()`: it
is gone after `key super+q`); the reload leaving the plate or reopening the
menu; the missing file treated as a broken one (the log has "keeping the
defaults" and no signpost).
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
SECOND = (640, 480)

# The defaults: a green backdrop and the toast's plate colour
BACKDROP = (0, 255, 0)
PLATE = (0x1d, 0x20, 0x21)


def frame(compositor, name="-"):
    compositor.ok("settle")
    return compositor.dump(name)


def read_log(compositor):
    with open(compositor.log_path, "r", errors="replace") as file:
        return file.read()


def plate_pixels(image, width, height):
    """The lines of the middle of the screen that are the plate: enough to know
    it is there and where it ends."""
    ys = [y for y in range(height)
          if pixel(image, width // 2, y) == PLATE]
    return (min(ys), max(ys)) if ys else None


def plate_count(image):
    return sum(1 for y in range(0, image["height"], 3)
               for x in range(0, image["width"], 3)
               if pixel(image, x, y) == PLATE)


def menu_closed(compositor, what):
    """`type` only answers while a menu is open: its refusal is the reading."""
    try:
        compositor.command("type a")
    except fx.ScenarioError:
        return
    raise fx.ScenarioError("%s: the menu is still open" % what)


def write_entries(directory):
    applications = os.path.join(directory, "applications")
    os.makedirs(applications, exist_ok=True)
    for key, name in {"kitty": "Kitty", "firefox": "Firefox"}.items():
        with open(os.path.join(applications, "%s.desktop" % key), "w") as file:
            file.write("[Desktop Entry]\n"
                       "Type=Application\n"
                       "Name=%s\n"
                       "Exec=%s\n" % (name, EXE))
    os.environ["XDG_DATA_HOME"] = directory
    os.environ["XDG_DATA_DIRS"] = "/nonexistent"


def output_name(reply):
    for line in reply:
        if line.startswith("output "):
            return line.split()[1]
    raise fx.ScenarioError("add_output did not name the output: %r" % reply)


def main():
    directory = tempfile.mkdtemp()
    write_entries(directory)

    # A file that is not there: the session has nothing, says so, and opens
    # the menu for the session
    path = os.path.join(directory, "config")
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        first = compositor.outputs()[0]
        # The menu is open, by itself: `type` answers only then
        compositor.ok("type a")

        # The plate is on the first output, under the menu (the menu is
        # narrower than the plate's widest line, so the plate shows around it)
        image = frame(compositor, first)
        if plate_count(image) == 0:
            raise fx.ScenarioError("the first output shows no signpost under "
                                   "the menu")

        # ...and on an output that arrives later
        second = output_name(compositor.ok("add_output %d %d" % SECOND))
        image2 = frame(compositor, second)
        span2 = plate_pixels(image2, SECOND[0], SECOND[1])
        if span2 is None:
            raise fx.ScenarioError("the added output shows no signpost")
        if span2[0] <= 0 or span2[1] >= SECOND[1] - 1:
            raise fx.ScenarioError("the plate is not a plate: it covers the "
                                   "output")
        check_pixel(image2, 4, 4, "the backdrop beside the plate",
                    want=BACKDROP)
        check_pixel(image2, SECOND[0] - 5, SECOND[1] - 5, "the other corner",
                    want=BACKDROP)

        log = read_log(compositor)
        for line in ("no config file yet", "the menu: type a name",
                     "The file: %s" % path):
            if line not in log:
                raise fx.ScenarioError("the signpost's log has no %r: %s"
                                       % (line, log[-600:]))

        # Escape closes the menu, and only the menu: the plate is still there,
        # on both screens
        compositor.ok("key escape")
        menu_closed(compositor, "after Escape")
        image = frame(compositor, first)
        span = plate_pixels(image, WIDTH, HEIGHT)
        if span is None:
            raise fx.ScenarioError("the plate went down with the menu")
        if span[0] <= 0 or span[1] >= HEIGHT - 1:
            raise fx.ScenarioError("the plate is not a plate: it covers the "
                                   "screen")
        image2 = frame(compositor, second)
        if plate_pixels(image2, SECOND[0], SECOND[1]) is None:
            raise fx.ScenarioError("the plate on the added output went down "
                                   "with the menu")

        # A bound key goes to the binding, not to the signpost: the plate is
        # still there after one
        compositor.ok("key super+q")
        image = frame(compositor, first)
        if plate_pixels(image, WIDTH, HEIGHT) is None:
            raise fx.ScenarioError("a bound key took the signpost down")

        # A reload with a valid file takes the plate off and does not reopen
        # the menu
        with open(path, "w") as file:
            file.write("# a config file is a config\n")
        compositor.ok("reload")
        image = frame(compositor, first)
        if plate_pixels(image, WIDTH, HEIGHT) is not None:
            raise fx.ScenarioError("the plate is still up after a good reload")
        check_pixel(image, WIDTH // 2, HEIGHT // 2, "the screen after reload",
                    want=BACKDROP)
        image2 = frame(compositor, second)
        if plate_pixels(image2, SECOND[0], SECOND[1]) is not None:
            raise fx.ScenarioError("the added output still shows the plate")
        menu_closed(compositor, "after a good reload")

    # A click on the plate takes it off every screen
    path = os.path.join(directory, "missing-config")
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        first = compositor.outputs()[0]
        compositor.ok("type a")
        compositor.ok("key escape")
        compositor.ok("settle")
        second = output_name(compositor.ok("add_output %d %d" % SECOND))
        compositor.ok("pointer_press %d %d left" % (WIDTH // 2, HEIGHT // 2))
        image = frame(compositor, first)
        if plate_pixels(image, WIDTH, HEIGHT) is not None:
            raise fx.ScenarioError("the plate is still up after a click on it")
        image2 = frame(compositor, second)
        if plate_pixels(image2, SECOND[0], SECOND[1]) is not None:
            raise fx.ScenarioError("the plate on the added output stayed after "
                                   "a click on the copy on the first one")

    # A file that is there and says nothing: no plate, no menu
    path = os.path.join(directory, "empty-config")
    with open(path, "w") as file:
        file.write("# an empty file is a file\n")
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        image = frame(compositor, compositor.outputs()[0])
        if plate_pixels(image, WIDTH, HEIGHT) is not None:
            raise fx.ScenarioError("a session with a config file shows the "
                                   "signpost")
        check_pixel(image, WIDTH // 2, HEIGHT // 2, "the screen with a file",
                    want=BACKDROP)
        menu_closed(compositor, "a session with a config file")
        if "no config file yet" in read_log(compositor):
            raise fx.ScenarioError("the log says there is no file, and there "
                                   "is one")

    # A file that is there and has a line that does not read: the toast, at the
    # top and naming the line — not the signpost, which is for a session with no
    # file at all, and no menu. The rest of the file is still the file
    path = os.path.join(directory, "broken-config")
    with open(path, "w") as file:
        file.write("this is not a line the parser knows\n")
    os.environ["WET_CONFIG"] = path
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        image = frame(compositor, compositor.outputs()[0])
        log = read_log(compositor)
        if "wet: config: line 1" not in log:
            raise fx.ScenarioError("a broken line is not reported: %s"
                                   % log[-600:])
        if "no config file yet" in log:
            raise fx.ScenarioError("a broken file is treated as a missing one")
        rows = [y for y in range(HEIGHT)
                if pixel(image, WIDTH // 2, y) != BACKDROP]
        if not rows:
            raise fx.ScenarioError("a broken line shows no toast")
        if max(rows) >= HEIGHT // 2:
            raise fx.ScenarioError("a broken line shows the signpost, not the "
                                   "toast: rows %r..%r" % (min(rows), max(rows)))
        menu_closed(compositor, "a broken config file")

    print("welcome: a session with no config file shows the signpost and opens "
          "the menu once")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("welcome", main))
