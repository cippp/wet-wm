#!/usr/bin/env python3
"""A panel switched off: `monitor <name> off`, and the session that keeps working.

The case is a laptop on a desk with the panel out of reach, or a second screen
nobody is looking at: the output is not *removed* (it is still the same cable, the
mode is still what it was), it is switched off. Off means the DPMS commit — the
panel goes dark — and, on this side of the compositor, out of the layout and out
of the scene, so the pointer cannot walk into a part of the desktop that is not
there and the windows it had are arranged on the screens that are left. `on`
brings it back where it stood, and nothing of it had to be replugged.

Three things have to hold besides the switch itself, and each is a section here:

* the last screen cannot go dark: a compositor with no output drawing has windows
  nothing can show, so `off` refuses it — and if the screen that goes away is the
  hardware going away (`remove_output`, a cable out), a panel that was switched
  off comes back instead of the session being left blind;
* a name that was switched off outlives the output: the config's
  `monitor = <name> off` and a `monitor off` from earlier are the same list, so an
  output that starts off stays off until `monitor on` — a second screen added
  while the first one is the only one drawing does not light up, and the first
  one goes dark as soon as the second one is there to take its windows;
* nothing waits on an output that draws no frames: a capture of a switched-off
  output is refused with a reason instead of blocking until a frame that will
  never come, and the commands that reach for \"an output\" reach for one that is
  drawing.

What it catches: a switch that only disables the output (it stays in the layout:
the pointer walks into the dark area and the windows stay there, off screen), one
that only takes it out of the layout (the panel never goes dark, and `on` finds
the scene nodes still cut to a stale box), a `monitor off` accepted on the last
screen, a hot-unplug that leaves nothing drawing, a config line that does nothing
because the output was not there when the file was read, and a capture that waits
forever on an output that is not rendering.

The fixture cannot reuse an output name — the headless backend numbers them — so
\"a panel that comes back on a cable starts off\" and \"a config line read before
the panel appears\" are the same code path, and the second section is that path.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
SECOND = (640, 480)

BACKGROUND = (0, 255, 0)
MAGENTA = (255, 0, 255)
BLUE = (0, 0, 255)

# One window per screen, no border and no gaps: every pixel an assertion reads is
# either the wallpaper or the whole of a window, so the numbers are the layout's
# Master column of the tiling layout, 0.55 of the width by default
FIRST_MASTER = 440
SECOND_MASTER = 352


def near(got, want, tolerance=0):
    return all(abs(a - b) <= tolerance for a, b in zip(got, want))


def check(frame, x, y, want, what):
    got = pixel(frame, x, y)
    if not near(got, want):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def pump(compositor, output, x, y, want, what, timeout=10):
    """Renders `output` until the pixel is right, or says what it stayed at."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        frame = compositor.dump(output)
        if near(pixel(frame, x, y), want):
            return frame
    raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                           % (what, x, y, pixel(compositor.dump(output), x, y),
                              want))


def refused(compositor, line, reason, contains):
    """Runs a command that has to be refused, and returns what it said."""
    try:
        compositor.ok(line)
    except fx.ScenarioError as error:
        if contains not in str(error):
            raise fx.ScenarioError("%r was refused, but not because %s: %s"
                                   % (line, reason, error))
        return str(error)
    raise fx.ScenarioError("%r was accepted; it should be refused because %s"
                           % (line, reason))


def output_line(compositor, name):
    for line in compositor.ok("outputs"):
        if line.startswith("output %s " % name):
            return line
    raise fx.ScenarioError("the compositor does not know an output %s: %r"
                           % (name, compositor.ok("outputs")))


def monitor_reply(compositor, line):
    """The `output ...` line a `monitor` answer carries before its OK."""
    for reply in compositor.ok(line):
        if reply.startswith("output "):
            return reply
    raise fx.ScenarioError("%r answered no output line" % line)


def write_config(directory, extra=""):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write("layout = tile\nborder = 0\ngaps = 0\nout_gaps = 0\n"
                   + extra)
    return path


def one_window(compositor, line):
    compositor.ok(line)


def main():
    directory = tempfile.mkdtemp()
    os.environ["WET_CONFIG"] = write_config(directory)
    first = "HEADLESS-1"

    # One window on each screen, both drawing, then the panel on the right goes
    # dark with the window it had on it
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff00ff" % CLIENT)
        compositor.ok("wait_mapped 1")
        reply = compositor.ok("add_output %d %d" % SECOND)
        second = [line for line in reply if line.startswith("output ")][0].split()[1]
        compositor.ok("pointer %d %d" % (WIDTH + 100, 100))
        compositor.spawn_client("%s --size 200x150 --color 0000ff" % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("place 2")
        pump(compositor, first, WIDTH // 2, HEIGHT // 2, MAGENTA,
             "the first window on the first screen")
        pump(compositor, second, SECOND[0] // 2, SECOND[1] // 2, BLUE,
             "the second window on the second screen")

        # The switch: dark, out of the layout, its window arranged on what is left
        line = monitor_reply(compositor, "monitor %s off" % second)
        if line != "output %s %dx%d at 0,0 disabled" % (second, SECOND[0],
                                                        SECOND[1]):
            raise fx.ScenarioError("switching %s off answers %r: a panel that is "
                                   "not drawing is in no place in the layout"
                                   % (second, line))
        if "disabled" not in output_line(compositor, second):
            raise fx.ScenarioError("%s still says it is drawing: %r"
                                   % (second, output_line(compositor, second)))
        if "enabled" not in output_line(compositor, first):
            raise fx.ScenarioError("%s was switched off as well: %r"
                                   % (first, output_line(compositor, first)))

        # Its window is back on the screen that is left, tiled: the newest is the
        # master column and the one before it the stack
        back = pump(compositor, first, FIRST_MASTER + 100, HEIGHT // 2, MAGENTA,
                    "the window from the switched-off screen, back")
        check(back, 100, HEIGHT // 2, BLUE,
              "the master column of the screen that is left")

        # The dark area is not part of the desktop: the pointer cannot be put on
        # it, so nothing on that screen can take the focus — and it stays that
        # way after the switch, which is the difference between "switched off"
        # and "still in the layout, drawing nothing"
        reply = compositor.channel.line("pointer %d %d" % (WIDTH + 100, 100))
        if reply.strip() != "OK pointer 0 surface 0 layer 0":
            raise fx.ScenarioError("the pointer finds something in the area of "
                                   "a switched-off output: %r" % reply)

        # A capture of it is refused, not waited for: it commits no frames
        refused(compositor, "dump %s %s"
                % (second, os.path.join(directory, "off.ppm")),
                "it draws no frames", "switched off")

        # ...and the last screen cannot go dark
        refused(compositor, "monitor %s off" % first, "it is the last screen",
                "last screen")

        # Back on: where it stood, with a backdrop of its own, and the windows
        # stay where they are — nothing moves to a screen because it came back
        line = monitor_reply(compositor, "monitor %s on" % second)
        if line != "output %s %dx%d at %d,0 enabled" % (second, SECOND[0],
                                                        SECOND[1], WIDTH):
            raise fx.ScenarioError("bringing %s back answers %r, not the place it "
                                   "had (%d,0)" % (second, line, WIDTH))
        pump(compositor, second, SECOND[0] - 2, SECOND[1] - 2, BACKGROUND,
             "the wallpaper on the screen that came back")
        check(compositor.dump(first), FIRST_MASTER + 100, HEIGHT // 2, MAGENTA,
              "the windows, still on the screen that was drawing")

        # Now the other one can go: with one screen left its windows are there
        monitor_reply(compositor, "monitor %s off" % first)
        moved = pump(compositor, second, 100, SECOND[1] // 2, BLUE,
                     "the windows on the screen that is still on")
        check(moved, SECOND_MASTER + 100, SECOND[1] // 2, MAGENTA,
              "the stack beside the master column")

        # The screen that goes away for real is the hardware: the panel that was
        # switched off comes back rather than leaving the session with nothing.
        # It comes after a grace, not on the frame the output leaves — a cable
        # that blips is not a screen that is gone (test/revive_grace.py)
        compositor.ok("remove_output %s" % second)
        deadline = time.monotonic() + 5
        lines = compositor.ok("outputs")
        while time.monotonic() < deadline and (len(lines) != 1
                                               or "enabled" not in lines[0]):
            time.sleep(0.05)
            lines = compositor.ok("outputs")
        if len(lines) != 1 or "enabled" not in lines[0]:
            raise fx.ScenarioError("with the last drawing screen removed nothing "
                                   "came back: %r" % lines)
        revived = pump(compositor, first, FIRST_MASTER + 100, HEIGHT // 2,
                       MAGENTA, "the panel that came back, with the windows")
        check(revived, 100, HEIGHT // 2, BLUE, "its master column")

    # A config line naming the only screen there is: it stays. A session with no
    # screen has no windows either, and the line is about the panel that is in
    # the dock, not about blinding the compositor — the panel goes dark the
    # moment another one is added, which is what the line said all along
    lonely = tempfile.mkdtemp()
    os.environ["WET_CONFIG"] = write_config(lonely,
                                               "monitor = HEADLESS-1 off\n")
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff00ff" % CLIENT)
        compositor.ok("wait_mapped 1")
        pump(compositor, first, WIDTH // 2, HEIGHT // 2, MAGENTA,
             "the window on the only screen, which the config names off")
        if "enabled" not in output_line(compositor, first):
            raise fx.ScenarioError("the config names the only screen off, and it "
                                   "went dark: %r"
                                   % output_line(compositor, first))
        dpms = compositor.ok("output_dpms %s" % first)
        if dpms != ["output %s on" % first]:
            raise fx.ScenarioError("the only screen is still drawn on, and its "
                                   "connector is %r: the panel would be dark "
                                   "under a session that has no other screen"
                                   % dpms)

        # The screen the line is about arrives, and now it can go
        reply = compositor.ok("add_output %d %d" % SECOND)
        second = [line for line in reply if line.startswith("output ")][0].split()[1]
        if "disabled" not in output_line(compositor, first):
            raise fx.ScenarioError("the config names %s off and it stayed on "
                                   "beside %s: %r"
                                   % (first, second,
                                      output_line(compositor, first)))
        dpms = compositor.ok("output_dpms %s" % first)
        if dpms != ["output %s off" % first]:
            raise fx.ScenarioError("the panel the config names is out of the "
                                   "layout and its connector is %r: it would "
                                   "still show what was on it" % dpms)
        pump(compositor, second, SECOND[0] // 2, SECOND[1] // 2, MAGENTA,
             "the window, on the screen that is left")

    # A config line read before the panel exists: the second screen is added
    # while the first one is the only one drawing, and it stays dark until it is
    # asked for — the same path a panel that comes back on a cable takes
    directory = tempfile.mkdtemp()
    os.environ["WET_CONFIG"] = write_config(directory,
                                               "monitor = HEADLESS-2 off\n")
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.spawn_client("%s --size 300x200 --color ff00ff" % CLIENT)
        compositor.ok("wait_mapped 1")
        pump(compositor, first, WIDTH // 2, HEIGHT // 2, MAGENTA,
             "the window on the screen that is on")

        reply = compositor.ok("add_output %d %d" % SECOND)
        second = [line for line in reply if line.startswith("output ")][0].split()[1]
        if "disabled" not in output_line(compositor, second):
            raise fx.ScenarioError("the config says %s stays off, and it is %r"
                                   % (second, output_line(compositor, second)))
        # ...and dark on the connector itself, not only out of the layout: a
        # screen that is "not drawn" is still scanning out whatever the console
        # left there, which on a laptop panel is the tty it booted on
        dpms = compositor.ok("output_dpms %s" % second)
        if dpms != ["output %s off" % second]:
            raise fx.ScenarioError("the config says %s stays off, and its "
                                   "connector is %r: the panel would still show "
                                   "the console" % (second, dpms))
        # Nothing of it is drawn, so there is nothing to capture
        refused(compositor, "dump %s %s"
                % (second, os.path.join(directory, "off.ppm")),
                "it draws no frames", "switched off")
        # The screen that is on kept its window and its whole width
        check(compositor.dump(first), WIDTH - 4, HEIGHT // 2, MAGENTA,
              "the screen that is on, while the one the config keeps dark is here")

        line = monitor_reply(compositor, "monitor %s on" % second)
        if line != "output %s %dx%d at %d,0 enabled" % (second, SECOND[0],
                                                        SECOND[1], WIDTH):
            raise fx.ScenarioError("bringing the config's dark screen on answers "
                                   "%r" % line)
        pump(compositor, second, SECOND[0] - 2, SECOND[1] - 2, BACKGROUND,
             "the wallpaper on the screen the config kept dark")
        check(compositor.dump(first), WIDTH // 2, HEIGHT // 2, MAGENTA,
              "the window on the first screen, after the switch on")

    print("monitor_off: a switched-off panel is dark, out of the layout and off "
          "the frame path; the last screen is never left dark, and a name that "
          "was switched off outlives the output")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("monitor_off", main))
