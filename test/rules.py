#!/usr/bin/env python3
"""Rules: what a window says about itself decides where and how it opens.

A window is asked two things — its app_id and its title — and the config file
matches both, because Firefox answers `firefox` to the first question for its
Private Browsing windows, its developer tools and every normal window alike. The
title is the only one that can tell them apart, so a rule is `app_id "title"` and
a title is a substring: `firefox "Private Browsing"` catches "Private Browsing —
Mozilla Firefox", which is what the window actually calls itself.

What this scenario asserts, one property each:

* a rule that names a workspace puts the window there: it is not on the workspace
  it was started on, the pointer cannot reach it, and it does not take the focus
  — a window on another workspace that has the keyboard is typing into a surface
  nobody can see;
* a rule that floats keeps the size the client gave itself, where a tiled window
  would have been given the master column — the assertion is a pixel the tiled
  window covers and the floating one does not;
* `*` is "anything" for either half, so `* "Splash"` is a rule with no app_id
  and it still matches, and a window no rule matches is left exactly as it was;
* rules apply in order and the last one that speaks wins: `browser * float` then
  `browser "Editor" tile` tiles an editor window and floats the other ones, and
  a first-line-wins implementation would fail on both halves;
* a title that arrives after the window is on screen is a second chance: the
  window opens untitled, on the workspace it was started on, and the title that
  follows is what puts it where its rule says — a float included, which is
  carried out on the window that is already drawn and not at the next switch of
  workspace;
* a rule may name the title bar: `titlebar none` on a window in a session whose
  file says `titlebar = all` opens it without one, and its content starts where
  the bar would have been;
* `tiled_first` is about the windows of an app and not about one of them: the
  first window to match takes the layout and the next one floats, and the place
  comes free when the tiled one dies;
* the same chance is spent once: a window renamed afterwards — a browser renames
  itself on every page — is not dragged back to the workspace or the float its
  new title would have asked for;
* a `rule` line that does not say what to do or what to match is refused, and the
  refusal names the shape the line should have, because a rule that is silently
  ignored is a window in the wrong place.

The floating windows keep the box the client asked for, which in this compositor
is the top-left corner: `--test` has no pointer and no cascade, and a scenario
that wants a box can say `place` — this one reads the corner instead.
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

BACKGROUND = (0, 255, 0)
MAGENTA = (255, 0, 255)
BLUE = (0, 0, 255)
YELLOW = (255, 255, 0)
ORANGE = (255, 136, 0)

MASTER = 440
FLOAT_BOX = (300, 200)

# A line for each half of the decision: a workspace, a float, an app_id that is
# `*`, and a pair where the later rule has to beat the earlier one
CONFIG = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
rule = firefox "Private Browsing" workspace 4
rule = editor "Developer Tools" float
rule = * "Splash" workspace 2
rule = browser * float
rule = browser "Editor" tile
"""

# No title, and no action: the line is refused with the shape it should have had
BROKEN = "rule = firefox\n"


def near(got, want, tolerance=0):
    return all(abs(a - b) <= tolerance for a, b in zip(got, want))


def check(frame, x, y, want, what):
    got = pixel(frame, x, y)
    if not near(got, want):
        raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                               % (what, x, y, got, want))


def pump(compositor, x, y, want, what, timeout=10):
    """Renders until the pixel is right, or says what it stayed at."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        frame = compositor.dump()
        if near(pixel(frame, x, y), want):
            return frame
    raise fx.ScenarioError("%s: (%d, %d) is %r, not %r"
                           % (what, x, y, pixel(compositor.dump(), x, y), want))


def write_config(directory, text):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(text)
    return path


def log_text(compositor):
    with open(compositor.log_path, "r", errors="replace") as log:
        return log.read()


def main():
    directory = tempfile.mkdtemp()
    os.environ["WET_CONFIG"] = write_config(directory, CONFIG)

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")

        # A window with a rule that names a workspace, next to one that matches
        # nothing: the rule's window is not where it was started, it leaves the
        # other one the whole workspace, and it does not take the focus from it —
        # a window on another workspace holding the keyboard is typing into a
        # surface nobody can see
        compositor.spawn_client("%s --size %dx%d --color ff8800 --app-id other"
                                " --title 'Plain'"
                                % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]))
        compositor.ok("wait_mapped 1")
        pump(compositor, WIDTH - 100, HEIGHT - 100, ORANGE,
             "the window no rule speaks about, tiled over the workspace")

        compositor.spawn_client(
            "%s --size %dx%d --color ff00ff --app-id firefox"
            " --title 'Private Browsing — Mozilla Firefox'"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]))
        compositor.ok("wait_mapped 2")
        frame = pump(compositor, WIDTH - 100, HEIGHT - 100, ORANGE,
                     "the window on 1, with the rule's window put on 4")
        check(frame, FLOAT_BOX[0] - 50, FLOAT_BOX[1] // 2, ORANGE,
              "the window on 1, still alone in the workspace")
        reply = compositor.ok("focused")
        if reply != ["focused 1"]:
            raise fx.ScenarioError("the focus did not stay with the window on "
                                   "this workspace: %r" % reply)

        compositor.ok("workspace 4")
        frame = pump(compositor, 100, HEIGHT // 2, MAGENTA,
                     "the window on the workspace its rule named")
        # The whole workspace and not the 300x200 the client asked for: a lone
        # tiled window fills the output (there is no stack for it to share with)
        check(frame, WIDTH - 100, HEIGHT - 100, MAGENTA,
              "the window the rule placed on 4, tiled rather than floating")

        compositor.ok("signal_client 2 TERM")
        compositor.ok("signal_client 1 TERM")
        compositor.ok("workspace 1")

        # A float rule: the client's own 300x200, where a tiled window would have
        # been given the master column and covered (100, 300)
        compositor.spawn_client(
            "%s --size %dx%d --color 0000ff --app-id editor"
            " --title 'Developer Tools — inn'"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]))
        compositor.ok("wait_mapped 3")
        frame = pump(compositor, FLOAT_BOX[0] - 50, FLOAT_BOX[1] // 2, BLUE,
                     "the floating window, at the size it asked for")
        check(frame, 100, HEIGHT // 2, BACKGROUND,
              "the master column of a window the rule floated")

        compositor.ok("signal_client 3 TERM")

        # The same app_id twice: the later rule tiles the editor and the earlier
        # one floats everything else, so both windows are the other one's proof
        compositor.spawn_client(
            "%s --size %dx%d --color ffff00 --app-id browser"
            " --title 'Editor — tab'"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]))
        compositor.ok("wait_mapped 4")
        pump(compositor, 100, HEIGHT // 2, YELLOW,
             "the window the later rule tiles, in the master column")
        compositor.ok("signal_client 4 TERM")

        compositor.spawn_client(
            "%s --size %dx%d --color ffff00 --app-id browser"
            " --title 'Some other page'"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]))
        compositor.ok("wait_mapped 5")
        frame = pump(compositor, FLOAT_BOX[0] - 50, FLOAT_BOX[1] // 2, YELLOW,
                     "the window only the earlier rule speaks about, floating")
        check(frame, 100, HEIGHT // 2, BACKGROUND,
              "the master column of the window the earlier rule floats")
        compositor.ok("signal_client 5 TERM")

        # An untitled window: no title rule can match yet, so it opens where it
        # was started — and the title that follows is what moves it
        compositor.spawn_client(
            "%s --size %dx%d --color ff00ff --app-id firefox --title ''"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]), control=True)
        compositor.ok("wait_mapped 6")
        pump(compositor, 100, HEIGHT // 2, MAGENTA,
             "the untitled window, on the workspace it was started on")
        compositor.client_channel_open()
        compositor.client_command("title Private Browsing — Mozilla Firefox")
        pump(compositor, 100, HEIGHT // 2, BACKGROUND,
             "the untitled window once its title arrived and the rule applied")
        compositor.ok("workspace 4")
        pump(compositor, 100, HEIGHT // 2, MAGENTA,
             "the window on 4 once the title that matches its rule arrived")

        # The chance is spent: a rename that a fresh rule would act on leaves the
        # window where it is — on 4, where its first matching title put it, and
        # not on 2, where `* "Splash"` would have sent it
        compositor.client_command("title Splash")
        frame = pump(compositor, 100, HEIGHT // 2, MAGENTA,
                     "the renamed window, still in the master column on 4")
        check(frame, FLOAT_BOX[0] - 50, FLOAT_BOX[1] // 2, MAGENTA,
              "the renamed window, still filling the master column")

        compositor.ok("workspace 1")
        pump(compositor, WIDTH // 2, HEIGHT // 2, BACKGROUND,
             "the workspace the renamed window was not dragged back to")
        compositor.ok("signal_client 6 TERM")

    # The same second chance for a float, in a session of its own: the window
    # maps untitled and takes the master column, and the title that matches its
    # rule takes it out of the layout there and then — (350, 100) is inside the
    # master column and outside the 300x200 the client asked for
    os.environ["WET_CONFIG"] = write_config(directory, CONFIG)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size %dx%d --color 0000ff --app-id editor --title ''"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]), control=True)
        compositor.ok("wait_mapped 1")
        pump(compositor, 350, 100, BLUE,
             "the untitled window, in the master column")
        compositor.client_channel_open()
        compositor.client_command("title Developer Tools — inn")
        pump(compositor, 350, 100, BACKGROUND,
             "the window out of the layout, the moment its title arrived")
        check(compositor.dump(), 150, 100, BLUE,
              "the window in its own box once the rule floated it")

    # A rule may name the title bar. The file gives every window one, and the
    # one window whose rule says `none` has its content where the bar was: the
    # bar above the other window's tile is the focused border's colour
    frame_config = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
new_window = bottom
titlebar = all
rule = nobar * titlebar none
"""
    os.environ["WET_CONFIG"] = write_config(directory, frame_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size %dx%d --color ffff00 --app-id nobar"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]))
        compositor.ok("wait_mapped 1")
        check(pump(compositor, 100, 2, YELLOW,
                   "the window whose rule took its bar away"),
              100, 60, YELLOW, "the window, from its first pixel down")

        compositor.spawn_client(
            "%s --size %dx%d --color 0000ff --app-id barbar"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]))
        compositor.ok("wait_mapped 2")
        # The stack's window and not the master's: the bar is the line at the
        # top of its tile, and the window starts under it
        frame = pump(compositor, 500, 60, BLUE,
                     "the window the file gives a bar")
        check(frame, 500, 2, (0, 84, 120),
              "the bar above it, in the focused border's colour")
        compositor.ok("signal_client 1 TERM")
        compositor.ok("signal_client 2 TERM")

    # `tiled_first`: one app_id for a browser's windows, so the rule speaks
    # about the set — the first window takes the layout, the later ones float
    first_config = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
new_window = bottom
rule = twowin * tiled_first
"""
    os.environ["WET_CONFIG"] = write_config(directory, first_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size %dx%d --color ffff00 --app-id twowin --title 'One'"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]))
        compositor.ok("wait_mapped 1")
        pump(compositor, 350, 100, YELLOW,
             "the first window of the app, in the master column")

        compositor.spawn_client(
            "%s --size %dx%d --color 0000ff --app-id twowin --title 'Two'"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]))
        compositor.ok("wait_mapped 2")
        # The second one floats at the box it asked for, so the master column is
        # still the first window's at a point the 300x200 float cannot cover
        frame = pump(compositor, 150, 100, BLUE,
                     "the second window of the app, floating")
        check(frame, 350, 100, YELLOW,
              "the first window, still in the master column")

        # The tiled one dies: the place comes free, and the next window of the
        # app takes the layout instead of floating
        compositor.ok("signal_client 1 TERM")
        compositor.spawn_client(
            "%s --size %dx%d --color ff00ff --app-id twowin --title 'Three'"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]))
        compositor.ok("wait_mapped 3")
        pump(compositor, 350, 100, MAGENTA,
             "the window that took the tiled place the dead one left")
        compositor.ok("signal_client 2 TERM")
        compositor.ok("signal_client 3 TERM")

    # A rule that says neither what to match nor what to do: the file is refused,
    # defaults or not, and the refusal names the shape
    os.environ["WET_CONFIG"] = write_config(directory, BROKEN)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        text = log_text(compositor)
        if "rule = <app_id|*>" not in text:
            raise fx.ScenarioError("a malformed rule line was not named: %r"
                                   % text[-600:])
        if "keeping the defaults" not in text:
            raise fx.ScenarioError("the refused file was applied anyway: %r"
                                   % text[-600:])

    print("rules: app_id and title decide the workspace, the float and the "
          "bar, the last matching rule wins, a late title gets one chance, and "
          "`tiled_first` floats the windows after the first")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("rules", main))
