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
* a title that arrives after the window is on screen is a second chance: a
  window a rule asks a title about is not in the layout while it has not named
  itself, and the title that follows is what puts it where its rule says — a
  float included. The window is drawn where a float goes from its first frame,
  so the layout never takes it in and gives it back: that is the flick, and the
  `flick` section below reads the other windows' boxes to prove it does not
  happen;
* a rule may name the title bar: `titlebar none` on a window in a session whose
  file says `titlebar = all` opens it without one, and its content starts where
  the bar would have been;
* `tiled_first` is about the windows of an app and not about one of them: the
  first window to match takes the layout and the next one floats, and the place
  comes free when the tiled one dies;
* a title rule that did not match the first title still gets its chance on a
  later rename — a browser maps with a placeholder name and says which window
  it is a moment later — while a rule that has matched is spent and is not
  applied again by a later rename;
* a `rule` line that does not say what to do or what to match is refused, and the
  refusal names the shape the line should have, because a rule that is silently
  ignored is a window in the wrong place;
* rules are one-shot by default: an app_id-only `float` is not re-applied when
  the title changes, while `follow` asks for that rule to run again on every
  title/app_id change and never undoes its value when the title stops matching;
* `exact` makes the match the whole string instead of a substring;
* `size`, `pos` and `center` place a float where the rule asks, including the
  first time a tiled window leaves the layout;
* `blur`, `shadow` and `opacity` override the file's effects for one window,
  and `follow` can apply an opacity change on a rename;
* `sticky`, `fullscreen` and `maximize` ask for the window state a rule names.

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


def state_lines(compositor):
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        return file.read().splitlines()


def state_of(compositor, id):
    """The window's record in `state`, as words: the fields gained over time, so
    a check reads the words and not their positions."""
    for line in state_lines(compositor):
        if line.startswith("client %d " % id):
            return line.split()
    raise fx.ScenarioError("no client %d in the state: %s"
                           % (id, state_lines(compositor)))


def geom(compositor, id):
    record = state_of(compositor, id)
    index = record.index("geom")
    return " ".join(record[index + 1:index + 3])


def layout(compositor, id):
    """`float` or `tile`, which the line says right after the output's name."""
    return state_of(compositor, id)[6]


def current_workspace(compositor):
    for line in state_lines(compositor):
        if line.startswith("current workspace "):
            return int(line.split()[2])
    raise fx.ScenarioError("no current workspace in the state: %s"
                           % (state_lines(compositor),))


def expect(condition, what):
    if not condition:
        raise fx.ScenarioError(what)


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

        # An untitled window of an app a title rule speaks about: the rules
        # cannot answer yet, so the window is not in the layout — it is drawn
        # where a float goes, at the size the client asked for — and the title
        # that follows is what puts it on 4
        compositor.spawn_client(
            "%s --size %dx%d --color ff00ff --app-id firefox --title ''"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]), control=True)
        compositor.ok("wait_mapped 6")
        expect(layout(compositor, 6) == "float",
               "the untitled window took a tile: %r" % (state_of(compositor, 6),))
        expect(geom(compositor, 6).endswith("%dx%d" % FLOAT_BOX),
               "the untitled window is not at the size it asked for: %r"
               % (geom(compositor, 6),))
        # Nothing on the workspace took a tile, so the corner the master column
        # would start in is the wallpaper — and the window itself is not drawn
        # there either: its rule names workspace 4, so it waits hidden instead
        # of flashing on workspace 1 until the title moves it
        check(compositor.dump(), 100, HEIGHT // 2, BACKGROUND,
              "the untitled window, kept out of the layout")
        check(compositor.dump(), 100, 100, BACKGROUND,
              "the untitled window, drawn on workspace 1 before its title")
        compositor.client_channel_open()
        compositor.client_command("title Private Browsing — Mozilla Firefox")
        pump(compositor, 100, HEIGHT // 2, BACKGROUND,
             "the untitled window once its title arrived and the rule applied")
        compositor.ok("workspace 4")
        pump(compositor, 100, HEIGHT // 2, MAGENTA,
             "the window on 4 once the title that matches its rule arrived")

        # A title rule that did not match the first title gets a later chance:
        # the rename to "Splash" moves the window to 2, where `* "Splash"` sends
        # it — the rule had never matched before
        compositor.client_command("title Splash")
        compositor.ok("settle")
        compositor.ok("workspace 2")
        frame = pump(compositor, 100, HEIGHT // 2, MAGENTA,
                     "the renamed window, in the master column on 2")
        check(frame, FLOAT_BOX[0] - 50, FLOAT_BOX[1] // 2, MAGENTA,
              "the renamed window, filling the master column on 2")

        # ...and the rule that has matched once is spent: the title still
        # matches `firefox "Private Browsing"`, but it does not send the window
        # back to 4
        compositor.client_command("title Private Browsing — again")
        compositor.ok("settle")
        frame = pump(compositor, 100, HEIGHT // 2, MAGENTA,
                     "the renamed window, still in the master column on 2")
        compositor.ok("workspace 1")
        pump(compositor, WIDTH // 2, HEIGHT // 2, BACKGROUND,
             "the workspace the renamed window was not dragged back to")
        compositor.ok("signal_client 6 TERM")

    # The same second chance for a float, in a session of its own: the window
    # maps untitled and waits outside the layout, and the title that matches its
    # rule leaves it in exactly the box it was drawn in — the first window's
    # record answers that, and (350, 100) is inside the master column and outside
    # the 300x200 the client asked for
    os.environ["WET_CONFIG"] = write_config(directory, CONFIG)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size %dx%d --color 0000ff --app-id editor --title ''"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]), control=True)
        compositor.ok("wait_mapped 1")
        expect(layout(compositor, 1) == "float",
               "the untitled window took the master column")
        before = geom(compositor, 1)
        check(compositor.dump(), 350, 100, BACKGROUND,
              "the untitled window, out of the layout")
        compositor.client_channel_open()
        compositor.client_command("title Developer Tools — inn")
        pump(compositor, 150, 100, BLUE,
             "the window in its own box once the rule floated it")
        expect(geom(compositor, 1) == before,
               "the title moved a float that was already in its box: %s came "
               "back as %s" % (before, geom(compositor, 1)))

    # A window hidden while it waits for a title that names a workspace comes
    # back on this workspace when the title matches nothing: the wait is decided
    # by the title, and the window must not stay invisible because a rule that
    # could have moved it exists
    os.environ["WET_CONFIG"] = write_config(directory, CONFIG)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size %dx%d --color ff00ff --app-id firefox --title ''"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]), control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        check(compositor.dump(), 100, 100, BACKGROUND,
              "the window waiting for a workspace title, drawn before it")
        compositor.client_channel_open()
        compositor.client_command("title Some other page")
        compositor.ok("settle")
        expect(layout(compositor, 1) == "tile",
               "the title that matched no workspace rule left the window "
               "hidden or floating: %r" % (state_of(compositor, 1),))
        check(compositor.dump(), 100, 100, MAGENTA,
              "the window shown on this workspace once its title kept it here")
        if compositor.ok("focused") != ["focused 1"]:
            raise fx.ScenarioError("the window shown after the wait did not "
                                   "take the focus")

    # `sendfollow` on a rule goes with `workspace <n>`: the view follows the
    # window to its workspace, for a title known at map and for a title that
    # arrives late while the window waits hidden. It never toggles back when
    # the destination is already on screen.
    follow_config = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
rule = followapp "Follow" workspace 2 sendfollow
rule = firefox "Private Browsing" workspace 4 sendfollow
"""
    os.environ["WET_CONFIG"] = write_config(directory, follow_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size %dx%d --color 0000ff --app-id followapp --title Follow"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]))
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        expect(current_workspace(compositor) == 2,
               "the rule sent the window to 2 but the view stayed on %r"
               % (current_workspace(compositor),))
        check(compositor.dump(), 100, 100, BLUE,
              "the followed window, drawn on its workspace")
        if compositor.ok("focused") != ["focused 1"]:
            raise fx.ScenarioError("the followed window did not take the focus")
        # The destination is already on screen: another window with the same
        # rule must stay on 2 and not toggle back to the workspace before it
        compositor.spawn_client(
            "%s --size %dx%d --color ffff00 --app-id followapp --title Follow"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]))
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        expect(current_workspace(compositor) == 2,
               "sendfollow toggled away from the workspace already on screen: "
               "%r" % (current_workspace(compositor),))
        if compositor.ok("focused") != ["focused 2"]:
            raise fx.ScenarioError("the window followed to the workspace on "
                                   "screen did not take the focus")
        compositor.ok("workspace 1")
        compositor.spawn_client(
            "%s --size %dx%d --color ff00ff --app-id firefox --title ''"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]), control=True)
        compositor.ok("wait_mapped 3")
        compositor.ok("settle")
        expect(current_workspace(compositor) == 1,
               "the late-title window switched the view before its title")
        check(compositor.dump(), 100, 100, BACKGROUND,
              "the hidden late-title window, drawn before its title")
        compositor.client_channel_open()
        compositor.client_command("title Private Browsing — Mozilla Firefox")
        compositor.ok("settle")
        expect(current_workspace(compositor) == 4,
               "sendfollow did not follow the late-title window to 4: %r"
               % (current_workspace(compositor),))
        check(compositor.dump(), 100, 100, MAGENTA,
              "the late-title window, drawn on the followed workspace")
        if compositor.ok("focused") != ["focused 3"]:
            raise fx.ScenarioError("the followed late-title window did not "
                                   "take the focus")

    # `rules [<id>]` on the channel: the one question `state` cannot answer —
    # which rule matched a window, which of them are spent, and which window is
    # still waiting for its title
    intro_config = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
rule = intro "Splash" float
rule = intro * float follow
rule = waitapp "Late" float
"""
    os.environ["WET_CONFIG"] = write_config(directory, intro_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        listing = compositor.ok("rules")
        expect(any(line.startswith("rule 1 app_id intro")
                   for line in listing),
               "the rules listing did not name rule 1: %r" % (listing,))
        compositor.spawn_client(
            "%s --size %dx%d --color 0000ff --app-id intro --title Splash"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]))
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        reply = compositor.ok("rules 1")
        line = [l for l in reply if l.startswith("client 1 ")][0]
        expect("phase=settled" in line and "matched=1,2" in line
               and "follow=2" in line,
               "the matched rules of client 1: %r" % (line,))
        compositor.spawn_client(
            "%s --size %dx%d --color ffff00 --app-id waitapp --title ''"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]), control=True)
        compositor.ok("wait_mapped 2")
        reply = compositor.ok("rules 2")
        line = [l for l in reply if l.startswith("client 2 ")][0]
        expect("phase=waiting_title" in line and "matched=-" in line,
               "the waiting window's rules: %r" % (line,))

    # `follow` is level-triggered and re-applies every action of the line,
    # `workspace <n>` included: a window the rule put on 2 that the person moves
    # back to 1 goes back to 2 on the next title that matches again. That is the
    # documented behaviour and not a surprise — a rule that should move a window
    # once leaves `follow` off
    follow_level_config = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
rule = backapp "Back" workspace 2 follow
"""
    os.environ["WET_CONFIG"] = write_config(directory, follow_level_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size %dx%d --color 0000ff --app-id backapp --title Back"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]), control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        record = state_of(compositor, 1)
        expect(record[record.index("workspace") + 1] == "2",
               "the follow rule did not move the window to 2: %r" % record)
        # The person moves it back to 1 by hand, through the session file
        session = os.path.join(compositor.runtime, "wet", "session")
        with open(session) as file:
            text = file.read()
        with open(session, "w") as file:
            file.write(text.replace("client 1 workspace 2",
                                    "client 1 workspace 1"))
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            record = state_of(compositor, 1)
            if record[record.index("workspace") + 1] == "1":
                break
            time.sleep(0.01)
        compositor.ok("settle")
        record = state_of(compositor, 1)
        expect(record[record.index("workspace") + 1] == "1",
               "the manual move to 1 did not take: %r" % record)
        # ...and the next matching title drags it back to 2, which is what
        # `follow` means: the rule is level-triggered, not edge-triggered
        compositor.client_channel_open()
        compositor.client_command("title Back again")
        compositor.ok("settle")
        record = state_of(compositor, 1)
        expect(record[record.index("workspace") + 1] == "2",
               "the follow rule did not re-apply on the next matching title: "
               "%r" % record)

    # A `size`/`pos` rule that arrives with the title moves a window that is
    # already a float: the rule is the box, not only the flag
    geom_config = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
titlebar = none
rule = geomapp * float
rule = geomapp "Resized" size 220x140 pos 40 60
"""
    os.environ["WET_CONFIG"] = write_config(directory, geom_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size %dx%d --color 0000ff --app-id geomapp --title ''"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]), control=True)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        compositor.client_channel_open()
        compositor.client_command("title Resized")
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            if geom(compositor, 1) == "40,60 220x140":
                break
            compositor.ok("settle")
        expect(geom(compositor, 1) == "40,60 220x140",
               "the late title's size/pos rule did not move the float: %s"
               % geom(compositor, 1))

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

    # The flick: a rule that asks about a title, on a window that maps without
    # one, must not take the window through the layout. The new window would be
    # the master for as long as its name is missing, so the two windows already
    # there would shrink for it — and grow back when the title sent it floating.
    # Their records are the proof: no box moves, for the whole of the wait
    flick_config = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
rule = devtools "Tools" float
"""
    os.environ["WET_CONFIG"] = write_config(directory, flick_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size %dx%d --color ffff00 --app-id other --title 'One'"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]))
        compositor.ok("wait_mapped 1")
        compositor.spawn_client(
            "%s --size %dx%d --color 0000ff --app-id other --title 'Two'"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]))
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        boxes = {id: geom(compositor, id) for id in (1, 2)}
        # The second window took the master column and the first the stack
        check(compositor.dump(), 100, HEIGHT // 2, BLUE,
              "the window that took the master column")
        check(compositor.dump(), WIDTH - 100, HEIGHT // 2, YELLOW,
              "the window in the stack")

        compositor.spawn_client(
            "%s --size %dx%d --color ff00ff --app-id devtools --title ''"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]), control=True)
        compositor.ok("wait_mapped 3")
        compositor.ok("settle")
        # Waited for, and not taken in and out again: the two boxes are what
        # they were before the third window existed
        for id in (1, 2):
            expect(geom(compositor, id) == boxes[id],
                   "the window waiting for its title resized client %d: %s "
                   "became %s" % (id, boxes[id], geom(compositor, id)))
        expect(layout(compositor, 3) == "float",
               "the window waiting for its title took a tile: %r"
               % (state_of(compositor, 3),))
        check(compositor.dump(), WIDTH - 100, HEIGHT // 2, YELLOW,
              "the stack, with the third window out of the layout")

        # The title arrives and the rule floats it — where it already is. A
        # window that had gone into the layout would jump out of the master
        # column here, and the two others would grow back into their boxes
        parked = geom(compositor, 3)
        compositor.client_channel_open()
        compositor.client_command("title Tools — inn")
        compositor.ok("settle")
        expect(geom(compositor, 3) == parked,
               "the title moved the window it floated: %s came back as %s"
               % (parked, geom(compositor, 3)))
        for id in (1, 2):
            expect(geom(compositor, id) == boxes[id],
                   "client %d resized when the title arrived: %s became %s"
                   % (id, boxes[id], geom(compositor, id)))
        check(compositor.dump(), WIDTH - 100, HEIGHT // 2, YELLOW,
              "the stack, after the third window's title")

    # A client that never says what it is called: the wait cannot last for ever,
    # so the window joins the layout on its own — and the title it gave late (or
    # never) is not a reason to move it afterwards
    os.environ["WET_CONFIG"] = write_config(directory, flick_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size %dx%d --color ff00ff --app-id devtools --title ''"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]), control=True)
        compositor.ok("wait_mapped 1")
        expect(layout(compositor, 1) == "float",
               "the untitled window took a tile before its name had a chance")
        # The wait is half a second; a second is enough for it to end
        time.sleep(1.0)
        compositor.ok("settle")
        expect(layout(compositor, 1) == "tile",
               "a window that never gave a title stayed out of the layout: %r"
               % (state_of(compositor, 1),))
        check(compositor.dump(), 100, HEIGHT // 2, MAGENTA,
              "the window that never gave a title, in the layout")

    # A rule that says neither what to match nor what to do: that line does
    # nothing — no rule — and the message names the shape. The file's other
    # lines are still the file's
    os.environ["WET_CONFIG"] = write_config(directory, BROKEN)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        text = log_text(compositor)
        if "rule = <app_id|*>" not in text:
            raise fx.ScenarioError("a malformed rule line was not named: %r"
                                   % text[-600:])

    # One-shot: an app_id-only float rule is decided once, at map (and its
    # first title/app_id), so a rename after the person tiled the window does
    # not float it again. `follow` asks for the opposite for that rule.
    once_config = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
rule = onceapp * float
"""
    os.environ["WET_CONFIG"] = write_config(directory, once_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size %dx%d --color ffff00 --app-id onceapp --title One"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]), control=True)
        compositor.ok("wait_mapped 1")
        expect(layout(compositor, 1) == "float",
               "an app_id float rule did not float the window: %r"
               % (layout(compositor, 1),))
        compositor.ok("focus 1")
        compositor.ok("key f")
        compositor.ok("settle")
        expect(layout(compositor, 1) == "tile",
               "the float key did not tile the window: %r"
               % (layout(compositor, 1),))
        compositor.client_channel_open()
        compositor.client_command("title Two")
        compositor.ok("settle")
        expect(layout(compositor, 1) == "tile",
               "a rename re-applied a one-shot float rule: %r"
               % (state_of(compositor, 1),))

    # `follow`: the same app_id-only float rule, but the rename comes back to
    # it — the person tiled the window, the next title floats it again.
    follow_config = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
rule = followapp * float follow
"""
    os.environ["WET_CONFIG"] = write_config(directory, follow_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size %dx%d --color ffff00 --app-id followapp --title One"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]), control=True)
        compositor.ok("wait_mapped 1")
        expect(layout(compositor, 1) == "float",
               "a follow float rule did not float at map: %r"
               % (layout(compositor, 1),))
        compositor.ok("focus 1")
        compositor.ok("key f")
        compositor.ok("settle")
        expect(layout(compositor, 1) == "tile",
               "the float key did not tile the follow window: %r"
               % (layout(compositor, 1),))
        compositor.client_channel_open()
        compositor.client_command("title Two")
        compositor.ok("settle")
        expect(layout(compositor, 1) == "float",
               "a follow rule did not re-apply on a rename: %r"
               % (layout(compositor, 1),))

    # A title rule with follow, and the no-undo half: it floats when the title
    # starts matching, and a title that stops matching leaves the window where
    # it is.
    pop_config = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
rule = popapp "Pop" float follow
"""
    os.environ["WET_CONFIG"] = write_config(directory, pop_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size %dx%d --color ffff00 --app-id popapp --title One"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]), control=True)
        compositor.ok("wait_mapped 1")
        expect(layout(compositor, 1) == "tile",
               "a non-matching title floated the window: %r"
               % (layout(compositor, 1),))
        compositor.client_channel_open()
        compositor.client_command("title Pop")
        compositor.ok("settle")
        expect(layout(compositor, 1) == "float",
               "a follow title rule did not float the window: %r"
               % (layout(compositor, 1),))
        compositor.client_command("title Other")
        compositor.ok("settle")
        expect(layout(compositor, 1) == "float",
               "a follow rule undid its value when the title stopped "
               "matching: %r" % (layout(compositor, 1),))

    # A title rule is not limited to the title a window maps with: a browser
    # maps with a placeholder name and says "Private Browsing" a moment later.
    # The app_id rule floats the window at map and the title rule, which did not
    # match then, runs on the rename and tiles it on 4 — without `follow`. Once
    # it has matched it is spent: the window is floated by hand, and a rename
    # that still matches does not tile it again.
    late_config = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
rule = lateapp * float
rule = lateapp "Private" tile workspace 4
"""
    os.environ["WET_CONFIG"] = write_config(directory, late_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size %dx%d --color ff00ff --app-id lateapp --title Placeholder"
            % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1]), control=True)
        compositor.ok("wait_mapped 1")
        expect(layout(compositor, 1) == "float",
               "the placeholder title did not take the app_id float rule: "
               "%r" % (state_of(compositor, 1),))
        compositor.client_channel_open()
        compositor.client_command("title Private Browsing")
        compositor.ok("settle")
        compositor.ok("workspace 4")
        pump(compositor, 100, HEIGHT // 2, MAGENTA,
             "the window on 4 once the later title matched its rule")
        expect(layout(compositor, 1) == "tile",
               "the later title did not tile the window: %r"
               % (state_of(compositor, 1),))
        compositor.ok("focus 1")
        compositor.ok("key f")
        compositor.ok("settle")
        expect(layout(compositor, 1) == "float",
               "the float key did not float the window: %r"
               % (layout(compositor, 1),))
        compositor.client_command("title Private Browsing — again")
        compositor.ok("settle")
        expect(layout(compositor, 1) == "float",
               "a rename re-applied a spent title rule: %r"
               % (state_of(compositor, 1),))

    # `exact`: the whole string has to match, not a substring; `*` stays any.
    exact_config = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
rule = fire * float exact
rule = * "Pop" float exact
"""
    os.environ["WET_CONFIG"] = write_config(directory, exact_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        cases = [
            ("firefox", "Other", "tile",
             "an exact app_id matched a longer app_id"),
            ("fire", "Other", "float",
             "an exact app_id did not match the same app_id"),
            ("other", "Pop-up", "tile",
             "an exact title matched a longer title"),
            ("other", "Pop", "float",
             "an exact title did not match the same title"),
        ]
        for index, (app_id, title, want, what) in enumerate(cases, 1):
            compositor.spawn_client(
                "%s --size %dx%d --color ffff00 --app-id %s --title '%s'"
                % (CLIENT, FLOAT_BOX[0], FLOAT_BOX[1], app_id, title))
            compositor.ok("wait_mapped %d" % index)
            compositor.ok("settle")
            expect(layout(compositor, index) == want,
                   "%s: %r" % (what, layout(compositor, index)))
            compositor.ok("signal_client %d TERM" % index)
            compositor.ok("settle")

    # Initial float geometry: `size`, `pos` and `center`, and the same size and
    # place when a tiled window is floated for the first time.
    geom_config = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
titlebar = none
rule = geomapp * float size 200x150 pos 40 30
rule = centerapp * float size 300x200 center
rule = geomtile * tile size 180x120 pos 60 50
"""
    os.environ["WET_CONFIG"] = write_config(directory, geom_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size 300x200 --color ffff00 --app-id geomapp --title G"
            % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        expect(geom(compositor, 1) == "40,30 200x150",
               "size/pos float: %r" % (geom(compositor, 1),))
        compositor.ok("signal_client 1 TERM")
        compositor.spawn_client(
            "%s --size 300x200 --color ffff00 --app-id centerapp --title C"
            % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        expect(geom(compositor, 2) == "250,200 300x200",
               "center float: %r" % (geom(compositor, 2),))
        compositor.ok("signal_client 2 TERM")
        compositor.spawn_client(
            "%s --size 300x200 --color ffff00 --app-id geomtile --title T"
            % CLIENT)
        compositor.ok("wait_mapped 3")
        compositor.ok("settle")
        expect(layout(compositor, 3) == "tile",
               "geomtile did not start tiled: %r"
               % (layout(compositor, 3),))
        compositor.ok("focus 3")
        compositor.ok("key f")
        compositor.ok("settle")
        expect(geom(compositor, 3) == "60,50 180x120",
               "the tiled window's first float ignored the rule geometry: %r"
               % (geom(compositor, 3),))

    # A rule can pin the window: the sticky state shows in `state` and the
    # infobar carries its cell from map.
    sticky_config = """\
layout = float
border = 0
gaps = 0
out_gaps = 0
titlebar = none
infobar = top
rule = stickapp * float sticky
"""
    os.environ["WET_CONFIG"] = write_config(directory, sticky_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size 300x200 --color ff0000 --app-id stickapp --title S"
            % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        expect("sticky" in state_of(compositor, 1),
               "the sticky rule did not pin the window: %r"
               % (state_of(compositor, 1),))
        compositor.spawn_client(
            "%s --size 300x200 --color ff0000 --app-id plainapp --title P"
            % CLIENT)
        compositor.ok("wait_mapped 2")
        expect("sticky" not in state_of(compositor, 2),
               "a plain window became sticky: %r"
               % (state_of(compositor, 2),))

    # Maximize and fullscreen from a rule, at map.
    state_config = """\
layout = tile
border = 0
gaps = 0
out_gaps = 0
rule = fullapp * fullscreen
rule = maxapp * maximize
"""
    os.environ["WET_CONFIG"] = write_config(directory, state_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size 300x200 --color ff0000 --app-id fullapp --title F"
            % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        expect("fullscreen" in state_of(compositor, 1),
               "the fullscreen rule did not fullscreen the window: %r"
               % (state_of(compositor, 1),))
        expect(geom(compositor, 1) == "0,0 %dx%d" % (WIDTH, HEIGHT),
               "the fullscreen rule's box: %r" % (geom(compositor, 1),))
        compositor.ok("signal_client 1 TERM")
        compositor.spawn_client(
            "%s --size 300x200 --color ff0000 --app-id maxapp --title M"
            % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        expect("maximized" in state_of(compositor, 2),
               "the maximize rule did not maximize the window: %r"
               % (state_of(compositor, 2),))
        expect(geom(compositor, 2) == "0,0 %dx%d" % (WIDTH, HEIGHT),
               "the maximize rule's box: %r" % (geom(compositor, 2),))

    # Per-window opacity: half of red over green is (127, 127, 0) and the
    # window with no rule stays opaque; follow re-applies opacity on a rename.
    opacity_config = """\
layout = float
placement = center
border = 0
gaps = 0
out_gaps = 0
titlebar = none
shadow = 0
blur = 0 0
background = #00ff00
rule = dimapp * float opacity 50
rule = fadeapp "Dim" opacity 50 follow
"""
    os.environ["WET_CONFIG"] = write_config(directory, opacity_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size 300x200 --color ff0000 --app-id dimapp --title D"
            % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        time.sleep(0.2)
        compositor.ok("settle")
        expect(near(pixel(compositor.dump(), 150, 100), (127, 127, 0), 1),
               "a rule opacity of 50 over green: %r"
               % (pixel(compositor.dump(), 150, 100),))
        compositor.ok("signal_client 1 TERM")
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size 300x200 --color ff0000 --app-id fadeapp --title One"
            % CLIENT, control=True)
        compositor.ok("wait_mapped 2")
        compositor.ok("focus 2")
        compositor.ok("settle")
        # The opaque window is on top of the dimmed one at the centre; the
        # focus is on it and its pixels are full red
        check(compositor.dump(), 150, 100, (255, 0, 0),
              "a window with no opacity rule")
        compositor.client_channel_open()
        compositor.client_command("title Dim")
        compositor.ok("settle")
        expect(near(pixel(compositor.dump(), 150, 100), (127, 127, 0), 1),
               "follow opacity after a matching rename: %r"
               % (pixel(compositor.dump(), 150, 100),))
        compositor.client_command("title Other")
        compositor.ok("settle")
        expect(near(pixel(compositor.dump(), 150, 100), (127, 127, 0), 1),
               "follow opacity after the title stopped matching: %r"
               % (pixel(compositor.dump(), 150, 100),))

    # Per-window shadow: `shadow 0` drops the shadow of a window the file
    # normally draws one for (the ring is red at 2 px left of the window).
    shadow_config = """\
layout = float
placement = center
border = 0
gaps = 0
out_gaps = 0
titlebar = none
radius = 0
shadow = 12
shadow_color = #ff0000
shadow_focus_color = #ff0000
background = #101010
rule = plainapp * float
rule = noshadow * float shadow 0
"""
    os.environ["WET_CONFIG"] = write_config(directory, shadow_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size 300x200 --color 0000ff --app-id plainapp --title P"
            % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 250 200")
        compositor.ok("settle")
        frame = compositor.dump()
        got = pixel(frame, 248, 300)
        expect(got[0] > 70 and got[1] < 40,
               "the shadowed window has no red ring at 248,300: %r" % (got,))
        compositor.ok("signal_client 1 TERM")
        compositor.spawn_client(
            "%s --size 300x200 --color 0000ff --app-id noshadow --title N"
            % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("move 2 250 200")
        compositor.ok("settle")
        frame = compositor.dump()
        got = pixel(frame, 248, 300)
        expect(all(abs(channel - 16) < 8
                   for channel in got),
               "`shadow 0` left a shadow at 248,300: %r" % (got,))

    # Per-window blur: `blur 0` leaves the sharp checker under a translucent
    # window where the default blur averages the two checks.
    blur_config = """\
layout = float
placement = center
border = 0
gaps = 0
out_gaps = 0
titlebar = none
radius = 0
smart_border = 0
blur = 3 5
blur_cache = 0
blur_round_tile = 0
rule = noblur * float blur 0
"""
    os.environ["WET_CONFIG"] = write_config(directory, blur_config)
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("set_wallpaper checker 4 #00ff00 #ffffff")
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size 300x200 --color 10101080 --app-id plainblur --title B"
            % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        blurred = pixel(compositor.dump(), 154, 102)
        expect(40 <= blurred[0] <= 105,
               "the blurred checker under the window is not an average: %r"
               % (blurred,))
        compositor.ok("signal_client 1 TERM")
        compositor.ok("settle")
        compositor.spawn_client(
            "%s --size 300x200 --color 10101080 --app-id noblur --title N"
            % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        sharp = pixel(compositor.dump(), 154, 102)
        expect(sharp[0] < 25 or sharp[0] > 115,
               "`blur 0` left the blurred average under the window: %r"
               % (sharp,))

    # Per-window invert and the global `invert`: a red window becomes cyan,
    # and an `invert 0` rule keeps a window red under the global switch
    def invert_pixel(config):
        os.environ["WET_CONFIG"] = write_config(directory, config)
        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
            compositor.ok("settle")
            compositor.spawn_client(
                "%s --size 300x200 --color ff0000 --app-id invapp --title I"
                % CLIENT)
            compositor.ok("wait_mapped 1")
            compositor.ok("settle")
            return pixel(compositor.dump(), 150, 100)

    base_config = """\
layout = float
placement = center
border = 0
gaps = 0
out_gaps = 0
titlebar = none
radius = 0
background = #101010
"""
    got = invert_pixel(base_config + "rule = invapp * float invert 1\n")
    expect(got == (0, 255, 255),
           "`invert 1` did not turn red into cyan: %r" % (got,))
    got = invert_pixel(base_config + "invert = 1\n")
    expect(got == (0, 255, 255),
           "global invert did not turn red into cyan: %r" % (got,))
    got = invert_pixel(base_config +
                       "invert = 1\nrule = invapp * float invert 0\n")
    expect(got == (255, 0, 0),
           "`invert 0` did not keep the window red: %r" % (got,))

    print("rules: one-shot and follow, exact, geometry, effects, sticky and "
          "state decide a window; the last matching rule wins and `tiled_first` "
          "floats the windows after the first")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("rules", main))
