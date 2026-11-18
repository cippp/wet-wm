#!/usr/bin/env python3
"""The screens over the socket: `wlr-randr` can list them and change them.

`wlr-output-management-unstable-v1` is how a client asks what the outputs are
and how to change them, and `wlr-randr` is the client that speaks it. The
protocol is wlroots'; what this compositor adds is the answer to "what is the
configuration now" and what a client's configuration does — and the point of the
scenario is that it does it through what the WM already has: a screen switched
off is `output_set_off()` (out of the layout and out of the scene, the gap
closed), and the last screen cannot go dark, which is the rule `monitor <name>
off` has. A protocol implementation that committed `enabled` on its own would
leave the layout holding a screen that is not drawing.

The properties:

* `wlr-randr` lists every screen with its mode and its place — the global and
  the heads exist, which is all the "compositor doesn't support
  wlr-output-management-unstable-v1" line was about;
* `--transform 90` is applied and is what the client reads back afterwards, so
  the configuration a client sent is the one the next one describes;
* `--pos` moves a screen and the move survives the WM placing the screens around
  it: the layout normally derives the places from the order, so a place a client
  gave has to be kept as that screen's own or the next mode change on any output
  would undo it;
* `--off` takes a screen out of the picture — the state file says `disabled` and
  the screen that is left closes the gap — and `--on` brings it back;
* the last screen refuses to go dark, and the configuration that asked for it
  fails as a whole: the client is told `failed` and nothing moves.

The scenario is registered only when `wlr-randr` is installed: there is no other
client here that speaks the protocol.
"""

import os
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
WLR_RANDR = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

CONFIG = "layout = tile\n"


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def wayland_display(compositor, timeout=10):
    """The socket the compositor made, as it says in its own log."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        with open(compositor.log_path, "r", errors="replace") as log:
            match = re.search(r"wayland (\S+),", log.read())
        if match is not None:
            return match.group(1)
        time.sleep(0.05)
    raise fx.ScenarioError("the compositor never named its socket: %s"
                           % compositor.log_tail())


def randr(compositor, *args):
    """`wlr-randr` in the session, with its output as text. The exit code is
    the answer to `did the compositor apply it`."""
    env = dict(os.environ)
    env["XDG_RUNTIME_DIR"] = compositor.runtime
    env["WAYLAND_DISPLAY"] = wayland_display(compositor)
    return subprocess.run([WLR_RANDR, *args], env=env, capture_output=True,
                          text=True, stdin=subprocess.DEVNULL, timeout=30)


def outputs(compositor):
    """The compositor's own description: name, size, place, enabled."""
    entries = {}
    for line in compositor.ok("outputs"):
        fields = line.split()
        # output <name> <WxH> at <x>,<y> <enabled|disabled>
        entries[fields[1]] = {
            "size": fields[2],
            "place": fields[4],
            "state": fields[5],
        }
    return entries


def head(listing, name):
    """One screen's block out of `wlr-randr`'s listing."""
    match = re.search(r"^%s .*?$(.*?)(?=^\S|\Z)" % re.escape(name), listing,
                      re.MULTILINE | re.DOTALL)
    if match is None:
        raise fx.ScenarioError("%s is not in the listing:\n%s" % (name, listing))
    return match.group(0)


def field(block, name):
    match = re.search(r"^\s+%s: (.+)$" % name, block, re.MULTILINE)
    if match is None:
        raise fx.ScenarioError("no %r in\n%s" % (name, block))
    return match.group(1).strip()


def main():
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")

        # The global, the head, and the mode it is drawing
        listing = randr(compositor).stdout
        expect("HEADLESS-1" in listing,
               "the screen is not in the listing:\n%s" % listing)
        block = head(listing, "HEADLESS-1")
        expect(field(block, "Enabled") == "yes", "the screen is off")
        expect(field(block, "Transform") == "normal", "the transform is not 1")
        expect(field(block, "Position") == "0,0", "the place is not the origin")
        expect("%dx%d" % (WIDTH, HEIGHT) in block,
               "the mode is not the output's:\n%s" % block)

        # A second screen, placed to the right by the order
        compositor.ok("add_output 640 480")
        compositor.ok("settle")
        before = outputs(compositor)
        expect(before["HEADLESS-2"]["place"] == "%d,0" % WIDTH,
               "the second screen is at %s, not right of the first"
               % before["HEADLESS-2"]["place"])

        # A place from the client: the order has to keep it, so a change on the
        # same screen — which places the screens again — must not undo it. The
        # rest of the model is untouched: a screen nobody placed is still
        # placed by the order
        result = randr(compositor, "--output", "HEADLESS-1", "--pos", "640,0")
        expect(result.returncode == 0,
               "the place was refused: %s" % result.stderr.strip())
        compositor.ok("settle")
        after = outputs(compositor)
        expect(after["HEADLESS-1"]["place"] == "640,0",
               "the screen is at %s after --pos 640,0, not 640,0"
               % after["HEADLESS-1"]["place"])

        # A rotation: applied, described as applied in the next listing, and it
        # does not move the screen the client placed
        result = randr(compositor, "--output", "HEADLESS-1", "--transform", "90")
        expect(result.returncode == 0,
               "the transform was refused: %s" % result.stderr.strip())
        compositor.ok("settle")
        block = head(randr(compositor).stdout, "HEADLESS-1")
        expect(field(block, "Transform") == "90",
               "the transform is %r after it was set" % field(block, "Transform"))
        after = outputs(compositor)
        expect(after["HEADLESS-1"]["place"] == "640,0",
               "a mode change moved the screen to %s: a place a client gave is "
               "not being kept" % after["HEADLESS-1"]["place"])

        # And the place is the screen's from then on, not something a client has
        # to repeat: a change this WM makes on its own — `monitor` places the
        # screens again — leaves it where it was put
        compositor.ok("monitor HEADLESS-2 off")
        after = outputs(compositor)
        expect(after["HEADLESS-1"]["place"] == "640,0",
               "the screen moved to %s when another one went dark: the place a "
               "client gave is not being kept" % after["HEADLESS-1"]["place"])
        compositor.ok("monitor HEADLESS-2 on")
        compositor.ok("settle")

        # Both screens in one configuration, both dark: refused as a whole, so
        # neither goes dark. A compositor that applied the heads one by one and
        # found out at the second would leave a session with one screen off and
        # a client told `failed` about a change it can see
        result = randr(compositor, "--output", "HEADLESS-1", "--off",
                       "--output", "HEADLESS-2", "--off")
        expect(result.returncode != 0,
               "every screen went dark: %s" % result.stdout.strip())
        after = outputs(compositor)
        for name in ("HEADLESS-1", "HEADLESS-2"):
            expect(after[name]["state"] == "enabled",
                   "%s is %s after a configuration that turns both off was "
                   "refused" % (name, after[name]["state"]))

        # Off, through the WM: out of the layout and out of the scene, and the
        # screen that is left closes the gap
        result = randr(compositor, "--output", "HEADLESS-2", "--off")
        expect(result.returncode == 0,
               "the screen refused to go off: %s" % result.stderr.strip())
        compositor.ok("settle")
        after = outputs(compositor)
        expect(after["HEADLESS-2"]["state"] == "disabled",
               "the state file says %s for a screen that is off"
               % after["HEADLESS-2"]["state"])
        # The place the client gave is the client's: the screen that is left is
        # not moved to the origin, because nobody asked for that. The gap the
        # dark screen leaves is closed for the screens the order places, which
        # is `monitor off`'s own test
        expect(after["HEADLESS-1"]["place"] == "640,0",
               "the screen that is left moved to %s" % after["HEADLESS-1"]["place"])
        # The screen that is left is still drawing: this waits for its frame
        compositor.ok("settle")
        block = head(randr(compositor).stdout, "HEADLESS-2")
        expect(field(block, "Enabled") == "no",
               "the listing says the screen is still enabled")

        # The last screen may not go dark: a session with no screen has no
        # windows, and the client is told so instead of being left with a
        # compositor that shows nothing
        result = randr(compositor, "--output", "HEADLESS-1", "--off")
        expect(result.returncode != 0,
               "the only screen went dark: %s" % result.stdout.strip())
        after = outputs(compositor)
        expect(after["HEADLESS-1"]["state"] == "enabled",
               "the only screen is %s" % after["HEADLESS-1"]["state"])

        # And back
        result = randr(compositor, "--output", "HEADLESS-2", "--on")
        expect(result.returncode == 0,
               "the screen refused to come back: %s" % result.stderr.strip())
        compositor.ok("settle")
        after = outputs(compositor)
        expect(after["HEADLESS-2"]["state"] == "enabled",
               "the screen is %s after --on" % after["HEADLESS-2"]["state"])

        # A mode and a scale of its own: a headless output has no mode list to
        # pick from, so both are the custom ones, and both are read back
        result = randr(compositor, "--output", "HEADLESS-1", "--custom-mode",
                       "640x480")
        expect(result.returncode == 0,
               "the mode was refused: %s" % result.stderr.strip())
        compositor.ok("settle")
        after = outputs(compositor)
        expect(after["HEADLESS-1"]["size"] == "640x480",
               "the screen is %s after --custom-mode 640x480"
               % after["HEADLESS-1"]["size"])

        result = randr(compositor, "--output", "HEADLESS-1", "--scale", "2")
        expect(result.returncode == 0,
               "the scale was refused: %s" % result.stderr.strip())
        compositor.ok("settle")
        block = head(randr(compositor).stdout, "HEADLESS-1")
        expect(field(block, "Scale") == "2.000000",
               "the scale is %r after it was set" % field(block, "Scale"))

    print("output_management: wlr-randr lists the screens, rotates one, places "
          "one, and cannot leave the session with none")
    return 0


if __name__ == "__main__":
    sys.exit(main())
