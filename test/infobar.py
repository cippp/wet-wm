#!/usr/bin/env python3
"""The infobar: the second bar, its workspace dots and its module slots.

`infobar = bottom` is a plate of its own, at an edge of its own: nine dots, the
current workspace lit, and after them the lines the `infobar_module` commands
print. This scenario reads that plate, presses a dot and turns the wheel over it,
and then measures where a fixed-width slot puts the plate.

The bar is not the launchbar's: there is no `bar` line here at all, so a plate
that has dots and no icons is a plate of the infobar's own. A compositor that
still draws modules on the launcher fails every run.

The last two runs are the width's two halves: the same 80 px slot holding `a`
and `aaaaaaaa`. The plate must start at the same place in both — that is what a
fixed width is for, and a slot drawn with the text's own width moves it.

The urgency run has a bus of its own: a critical notification for an application
whose window is on workspace 3 wears the config's critical colour on dot 3 while
workspace 1 is on screen, and showing that workspace puts the dot back to lit.
"""

import os
import shutil
import subprocess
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
ICON = 24
PADDING = ICON // 8
THICKNESS = ICON + 2 * PADDING
DOT = ICON // 3
DOT_GAP = ICON // 6
DOTS = 9 * DOT + 8 * DOT_GAP
PLATE = (29, 32, 33)

# The notification badge at the plate's right end: the gap the modules use and a
# dot of its own, so the plate is that much longer and starts that much further
# left than the dots alone
BADGE = ICON // 2 + DOT

# ...and the idle inhibitor's dot after it, with the same gap and size: the
# plate's right end is two dots, not one
IDLE = ICON // 2 + DOT

# The plate of dots and the two dots at its right end, centred: its width is the
# dots, the badge, the inhibitor's dot and the padding
DOTS_PLATE_X = (WIDTH - (DOTS + BADGE + IDLE + 2 * PADDING)) // 2


def dot_centre(index):
    """The centre of the dot for workspace `index` (1..9), on the bottom."""
    x = DOTS_PLATE_X + PADDING + (index - 1) * (DOT + DOT_GAP) + DOT // 2
    y = HEIGHT - THICKNESS + (THICKNESS - DOT) // 2 + DOT // 2
    return x, y


def plate_left(frame):
    """Where the bottom plate starts, scanning a row above the dots and text."""
    y = HEIGHT - THICKNESS + 1
    for x in range(WIDTH):
        if pixel(frame, x, y) == PLATE:
            return x
    raise fx.ScenarioError("no infobar plate at the bottom: row %d is empty"
                           % y)


def dot_colour(frame, index):
    return pixel(frame, *dot_centre(index))


# The dots are premultiplied white over the plate: the lit one is near-white,
# the others are a shade lighter than the plate
LIT = 200
DIM = 150

# A workspace with a critical notification waiting wears the config's critical
# colour — opaque, so the dot is exactly that colour
URGENT = (0x33, 0x66, 0x99)


def is_lit(colour):
    return colour[0] > LIT and colour[1] > LIT and colour[2] > LIT


def is_dim(colour):
    return colour[0] < DIM and colour[1] < DIM and colour[2] < DIM


def dots(compositor):
    """Nine dots, the first lit, and a press on the second lights that one."""
    time.sleep(0.2)
    frame = compositor.dump("-")
    left = plate_left(frame)
    if left != DOTS_PLATE_X:
        raise fx.ScenarioError("the dots' plate starts at %d, not %d: %s"
                               % (left, DOTS_PLATE_X, (left, DOTS_PLATE_X)))
    lit = dot_colour(frame, 1)
    rest = dot_colour(frame, 2)
    if not is_lit(lit):
        raise fx.ScenarioError("workspace 1's dot is %s, not lit" % (lit,))
    if not is_dim(rest):
        raise fx.ScenarioError("workspace 2's dot is %s before the press"
                               % (rest,))

    compositor.ok("pointer_motion %d %d" % dot_centre(2))
    compositor.ok("pointer_press %d %d left" % dot_centre(2))
    time.sleep(0.4)
    frame = compositor.dump("-")
    first = dot_colour(frame, 1)
    second = dot_colour(frame, 2)
    if not is_dim(first) or not is_lit(second):
        raise fx.ScenarioError("after a press on dot 2 the dots are %s and %s"
                               % (first, second))


def scroll(compositor):
    """The wheel over the plate steps through the workspaces, and wraps."""
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2,
                                             HEIGHT - THICKNESS // 2))
    compositor.ok("scroll vertical -1")
    time.sleep(0.4)
    frame = compositor.dump("-")
    if not is_dim(dot_colour(frame, 1)) \
            or not is_lit(dot_colour(frame, 9)):
        raise fx.ScenarioError("a scroll back from workspace 1 did not wrap "
                               "to 9")
    compositor.ok("scroll vertical 1")
    time.sleep(0.4)
    frame = compositor.dump("-")
    if not is_lit(dot_colour(frame, 1)):
        raise fx.ScenarioError("a scroll forward did not come back to 1")


# The calendar's plate is the infobar's own colour, over a background that is
# none of its pixels: a popup is counted, not pointed at
BACKGROUND = (0, 255, 0)


# The strip an autohide bar answers over: `infobar = bottom 6` is six px of the
# screen's edge, as long as the plate
STRIP = 6


def infobar_pixels(frame):
    """The plate's pixels at the bottom edge: what a bar that is away leaves none
    of, and what a bar that is out is made of."""
    count = 0
    for y in range(HEIGHT - THICKNESS, HEIGHT):
        for x in range(200, 600):
            if pixel(frame, x, y) == PLATE:
                count += 1
    return count


def autohide(compositor):
    """`infobar = bottom 6`: a plate that stands while nothing covers it.

    It is the launchbar's rule, not a bar that hides from an empty screen: out
    while the screen under it is free, away under a window that reaches the
    edge, and back while the pointer is in its strip. The plate's own height is
    not the strip — that is the two hundred pixels of a window's bottom edge a
    bar with a strip and a plate-sized hit box would eat — and the strip is as
    long as the plate, not as the edge, which is the jump a person sees while
    the pointer is held beside it — and a fullscreen window has the screen, so
    its strip draws nothing either; when that window closes, the plate is back
    over the window that was under it, which is the state and not the pointer.
    """
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT // 2))
    compositor.ok("settle")
    frame = compositor.dump("-")
    standing = infobar_pixels(frame)
    if standing < 1000:
        raise fx.ScenarioError("a bar with nothing over it is away: %d px"
                               % standing)

    # A window over the plate is what takes it away: the tiling's own, whose
    # bottom edge is the screen's
    compositor.spawn_client("%s --size 300x200 --color 0000ff" % CLIENT,
                            control=True)
    compositor.ok("settle")
    frame = compositor.dump("-")
    covered = infobar_pixels(frame)
    if covered != 0:
        raise fx.ScenarioError("the bar stayed over the window: %d px"
                               % covered)

    # Where the plate would be is not the strip: the frame after the motion is
    # the one that has to stay empty
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT - THICKNESS // 2))
    compositor.ok("settle")
    frame = compositor.dump("-")
    hidden = infobar_pixels(frame)
    if hidden != 0:
        raise fx.ScenarioError("the plate's own height summoned the bar: %d px"
                               % hidden)

    # The strip does
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT - 2))
    compositor.ok("settle")
    frame = compositor.dump("-")
    shown = infobar_pixels(frame)
    if shown < 1000:
        raise fx.ScenarioError("the strip drew no bar: %d px" % shown)
    if not is_lit(dot_colour(frame, 1)):
        raise fx.ScenarioError("the bar the strip brought out has no lit dot")

    # A fullscreen window has the screen: the same strip draws nothing over it,
    # because a plate out of a film's own edge is the compositor talking over
    # what the person asked for
    compositor.ok("key super+shift+f")
    compositor.ok("settle")
    frame = compositor.dump("-")
    cover = infobar_pixels(frame)
    if cover != 0:
        raise fx.ScenarioError("the bar came out over a fullscreen window: %d px"
                               % cover)
    # ...and it is the state that was in the way, not the strip: out of
    # fullscreen the same pointer brings the plate back
    compositor.ok("key super+shift+f")
    compositor.ok("settle")
    frame = compositor.dump("-")
    if infobar_pixels(frame) < 1000:
        raise fx.ScenarioError("the strip drew nothing after the fullscreen")

    # ...and the strip goes back to the window under the plate when the
    # fullscreen one closes: a plate that came back only over an empty screen
    # would be a plate that stays away for as long as the person works
    compositor.spawn_client("%s --size %dx%d --color 00ff00"
                            % (CLIENT, WIDTH, HEIGHT), control=True)
    compositor.ok("wait_mapped 2")
    compositor.ok("settle")
    compositor.ok("key super+shift+f")
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT // 2))
    compositor.ok("settle")
    if infobar_pixels(compositor.dump("-")) != 0:
        raise fx.ScenarioError("the second window's fullscreen drew the plate")
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT - 2))
    compositor.ok("settle")
    if infobar_pixels(compositor.dump("-")) != 0:
        raise fx.ScenarioError("the second fullscreen window's strip drew the "
                               "plate")
    compositor.ok("signal_client 2 TERM")
    deadline = time.time() + 5
    while time.time() < deadline:
        with open(os.path.join(compositor.runtime, "wet", "state")) as state:
            if len([line for line in state if line.startswith("client ")]) == 1:
                break
        time.sleep(0.05)
    compositor.ok("settle")
    if infobar_pixels(compositor.dump("-")) < 1000:
        raise fx.ScenarioError("the plate did not come back when the fullscreen "
                               "window closed")

    # Past the plate, and its grace, the bar is away again
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2,
                                             HEIGHT - THICKNESS - 3))
    compositor.ok("settle")
    frame = compositor.dump("-")
    gone = infobar_pixels(frame)
    if gone != 0:
        raise fx.ScenarioError("past the plate the bar stayed out: %d px"
                               % gone)

    # The strip is as long as the plate: the edge beside it is the window's, and
    # a strip along the whole edge would bring the plate out and take it away
    # again on the next frame
    beside = DOTS_PLATE_X - 5
    compositor.ok("pointer_motion %d %d" % (beside, HEIGHT - 2))
    compositor.ok("settle")
    frame = compositor.dump("-")
    edge = infobar_pixels(frame)
    if edge != 0:
        raise fx.ScenarioError("the strip answered beside the plate: %d px"
                               % edge)

    # ...and a strip inside it, past the plate's left, brings it out
    compositor.ok("pointer_motion %d %d" % (DOTS_PLATE_X + 2, HEIGHT - 2))
    compositor.ok("settle")
    frame = compositor.dump("-")
    if infobar_pixels(frame) < 1000:
        raise fx.ScenarioError("the strip past the plate's left drew no bar")

    # The window goes and the plate stands again, with the pointer away from
    # the edge: a bar that stayed away on a free screen is a bar to summon
    compositor.ok("signal_client 1 TERM")
    deadline = time.time() + 5
    while time.time() < deadline:
        with open(os.path.join(compositor.runtime, "wet", "state")) as state:
            if "client " not in state.read():
                break
        time.sleep(0.05)
    compositor.ok("pointer_motion %d %d" % (WIDTH // 2, HEIGHT // 2))
    compositor.ok("settle")
    frame = compositor.dump("-")
    if infobar_pixels(frame) < 1000:
        raise fx.ScenarioError("the bar stayed away with no window over it")


def calendar_slot():
    """The centre of a 64 px module slot after the dots, on the bottom."""
    plate = (WIDTH - (DOTS + BADGE + IDLE + ICON // 2 + 64 + 2 * PADDING)) // 2
    x = plate + PADDING + DOTS + ICON // 2
    return x + 32, HEIGHT - THICKNESS // 2


def calendar_pixels(frame):
    """The plate's pixels above the bar: the popup's own box."""
    count = 0
    for y in range(300, 560):
        for x in range(200, 600):
            if pixel(frame, x, y) == PLATE:
                count += 1
    return count


def calendar(compositor):
    """A press on the clock opens the calendar, and a press anywhere takes it
    down — including the clock's own."""
    # The module's first line is a command away
    time.sleep(0.6)
    centre = calendar_slot()
    before = calendar_pixels(compositor.dump("-"))
    if before != 0:
        raise fx.ScenarioError("a calendar is up before any press: %d px"
                               % before)

    compositor.ok("pointer_motion %d %d" % centre)
    compositor.ok("pointer_press %d %d left" % centre)
    time.sleep(0.4)
    opened = calendar_pixels(compositor.dump("-"))
    if opened < 1000:
        raise fx.ScenarioError("a press on the clock drew no calendar: %d px "
                               "above the bar" % opened)

    # A press outside is the popup's and puts it away
    compositor.ok("pointer_press 100 300 left")
    time.sleep(0.4)
    closed = calendar_pixels(compositor.dump("-"))
    if closed != 0:
        raise fx.ScenarioError("a press outside left the calendar up: %d px"
                               % closed)

    # ...and the clock opens it again, and the same press closes it: while the
    # popup is up every press is its own, so it is not reopened at once
    compositor.ok("pointer_press %d %d left" % centre)
    time.sleep(0.4)
    if calendar_pixels(compositor.dump("-")) < 1000:
        raise fx.ScenarioError("the clock did not open the calendar again")
    compositor.ok("pointer_press %d %d left" % centre)
    time.sleep(0.4)
    if calendar_pixels(compositor.dump("-")) != 0:
        raise fx.ScenarioError("a press on the clock did not put its calendar "
                               "away")


def notify(env, hints, summary):
    """One `Notify` on the scenario's bus, with a hints dictionary `dbus-send`
    can spell: `key,type:value,key,type:value`."""
    result = subprocess.run(
        ["dbus-send", "--session", "--print-reply", "--type=method_call",
         "--dest=org.freedesktop.Notifications",
         "/org/freedesktop/Notifications",
         "org.freedesktop.Notifications.Notify",
         "string:infobar-test", "uint32:0", "string:", "string:" + summary,
         "string:", "array:string:", "dict:string:variant:" + hints,
         "int32:8000"],
        capture_output=True, text=True, env=env, timeout=20)
    if result.returncode != 0:
        raise fx.ScenarioError("dbus-send Notify failed: %s"
                               % result.stderr.strip())


def urgent():
    """A critical notification lights its application's workspace, and showing
    that workspace puts the dot out."""
    for program in ("dbus-daemon", "dbus-send"):
        if shutil.which(program) is None:
            print("infobar: skipped the urgency run, %s is not on this machine"
                  % program)
            return

    bus = subprocess.Popen(["dbus-daemon", "--session", "--nofork",
                            "--print-address"],
                           stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                           text=True)
    try:
        address = bus.stdout.readline().strip()
        if address == "":
            raise fx.ScenarioError("dbus-daemon did not say its address")
        env = dict(os.environ, DBUS_SESSION_BUS_ADDRESS=address)

        directory = tempfile.mkdtemp()
        path = os.path.join(directory, "config")
        with open(path, "w") as file:
            file.write("infobar = bottom\nlayout = tile\nborder = 0\n"
                       "notify_critical_color = #336699\n"
                       "notify_timeout = 8000\n")
        os.environ["WET_CONFIG"] = path
        try:
            with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                               bus=address) as compositor:
                if "org.freedesktop.Notifications on the session bus" \
                        not in compositor.log_tail():
                    print("infobar: skipped the urgency run, the compositor "
                          "did not take the name")
                    return

                # The application whose message this will be, on workspace 3,
                # with the workspace it is on left behind
                compositor.ok("workspace 3")
                compositor.ok("settle")
                line = compositor.channel.line(
                    "spawn_client %s --app-id wet-urgent --size 200x150 "
                    "--color 0000ff" % CLIENT)
                compositor.ok("wait_mapped %s" % line.split()[-1])
                compositor.ok("workspace 1")
                compositor.ok("settle")
                time.sleep(0.3)

                # A critical message from an application with no window is the
                # session's: the plate says it, and no dot is anybody's
                notify(env, "urgency,byte:2", "no window")
                frame_now = compositor.dump("-")
                if not is_lit(dot_colour(frame_now, 1)) \
                        or not is_dim(dot_colour(frame_now, 3)):
                    raise fx.ScenarioError(
                        "a critical message from no window marked a dot")

                # ...and neither is a normal message from the application
                notify(env, "desktop-entry,string:wet-urgent,urgency,byte:1",
                       "normal")
                frame_now = compositor.dump("-")
                if not is_dim(dot_colour(frame_now, 3)):
                    raise fx.ScenarioError(
                        "a normal message marked a workspace: %s"
                        % (dot_colour(frame_now, 3),))

                # The critical one: workspace 3's dot is the plate's red, while
                # workspace 1 is still the lit one
                notify(env, "desktop-entry,string:wet-urgent,urgency,byte:2",
                       "critical")
                frame_now = compositor.dump("-")
                third = dot_colour(frame_now, 3)
                if third != URGENT:
                    raise fx.ScenarioError(
                        "a critical message on workspace 3 left dot 3 %s, "
                        "not %s" % (third, URGENT))
                if not is_lit(dot_colour(frame_now, 1)):
                    raise fx.ScenarioError(
                        "the critical message moved the lit dot off 1")

                # Seen: showing the workspace takes the mark away
                compositor.ok("workspace 3")
                compositor.ok("settle")
                time.sleep(0.3)
                frame_now = compositor.dump("-")
                if not is_lit(dot_colour(frame_now, 3)) \
                        or not is_dim(dot_colour(frame_now, 1)):
                    raise fx.ScenarioError(
                        "after showing workspace 3 its dot is %s and dot 1 is "
                        "%s" % (dot_colour(frame_now, 3),
                                dot_colour(frame_now, 1)))

                # ...and leaving it again does not put the mark back: the
                # message was seen, not still waiting
                compositor.ok("workspace 1")
                compositor.ok("settle")
                time.sleep(0.3)
                frame_now = compositor.dump("-")
                if not is_lit(dot_colour(frame_now, 1)) \
                        or not is_dim(dot_colour(frame_now, 3)):
                    raise fx.ScenarioError(
                        "workspace 3 is still marked after it was shown: %s"
                        % (dot_colour(frame_now, 3),))
        finally:
            os.environ.pop("WET_CONFIG", None)
    finally:
        bus.terminate()
        bus.wait(timeout=10)


# The cell of a window that asked for the screen from another workspace: a fixed
# width, the config's critical colour, and a gap after it like a module's
JUMP_WIDTH = 6 * ICON
JUMP = JUMP_WIDTH + ICON // 2


def cell_left():
    """Where the plate starts when it carries the urgent cell."""
    return (WIDTH - (DOTS + JUMP + BADGE + IDLE + 2 * PADDING)) // 2


def ink(frame, left):
    """How many pixels of the urgent cell are the critical colour's blue.

    The line is anti-aliased over the plate, so a glyph's core is the colour the
    text was drawn in and its edges are not; counting the cores is enough to say
    whether anything was drawn, and the blue is what tells the cell from the
    plate even at the smallest font a config can ask for (the plate is grey and
    the config's critical colour here is `#336699`).
    """
    x0 = left + PADDING + DOTS + ICON // 2
    y0 = HEIGHT - THICKNESS
    seen = 0
    for x in range(x0, x0 + JUMP_WIDTH):
        for y in range(y0, y0 + THICKNESS):
            r, g, b = pixel(frame, x, y)
            if b - r > 30 and b > 80:
                seen += 1
    return seen


def focused(compositor):
    reply = compositor.ok("focused")
    return int(reply[0].split()[1]) if reply else -1


def jump(compositor):
    """A window on another workspace asks to be activated: the plate carries a
    cell with its name, and a press on that cell brings the workspace with the
    window focused — the window does not move."""
    compositor.spawn_client("%s --app-id wet-jump --size 300x200 --color 0000ff"
                            % CLIENT, control=True)
    compositor.ok("wait_mapped 1")
    compositor.ok("settle")
    time.sleep(0.2)
    if plate_left(compositor.dump("-")) != DOTS_PLATE_X:
        raise fx.ScenarioError("the plate grew a cell before any window asked")

    # Away from the screen: the window keeps its place on workspace 2
    compositor.ok("key super+shift+2")
    compositor.ok("settle")
    compositor.client_command("activate")
    compositor.ok("settle")
    time.sleep(0.3)

    frame = compositor.dump("-")
    left = plate_left(frame)
    if left != cell_left():
        raise fx.ScenarioError(
            "an activation from workspace 2 put the plate at %d, not %d: %s"
            % (left, cell_left(), (left, cell_left())))
    drawn = ink(frame, left)
    if drawn < 20:
        raise fx.ScenarioError(
            "the urgent cell is there but empty: %d pixels of text" % drawn)
    # ...and the request did not take the screen: workspace 1 is still on show,
    # and the window on 2 did not take the keyboard
    if focused(compositor) == 1:
        raise fx.ScenarioError("the activation from workspace 2 took the focus")

    # The press: the screen goes to the window
    centre = (left + PADDING + DOTS + ICON // 2 + JUMP_WIDTH // 2,
              HEIGHT - THICKNESS // 2)
    compositor.ok("pointer_motion %d %d" % centre)
    compositor.ok("pointer_press %d %d left" % centre)
    compositor.ok("settle")
    time.sleep(0.3)

    frame = compositor.dump("-")
    if not is_lit(dot_colour(frame, 2)) or not is_dim(dot_colour(frame, 1)):
        raise fx.ScenarioError(
            "a press on the urgent cell left the dots %s and %s"
            % (dot_colour(frame, 1), dot_colour(frame, 2)))
    if focused(compositor) != 1:
        raise fx.ScenarioError("the urgent window did not take the focus: %d"
                               % focused(compositor))
    if plate_left(frame) != DOTS_PLATE_X:
        raise fx.ScenarioError("the cell is still on the plate after the press")

    # Seen is seen: going back to workspace 1 does not ask again
    compositor.ok("workspace 1")
    compositor.ok("settle")
    time.sleep(0.3)
    frame = compositor.dump("-")
    if plate_left(frame) != DOTS_PLATE_X:
        raise fx.ScenarioError(
            "the cell came back on workspace 1: the window was not seen")


def jump_seen():
    """The workspace is what clears the mark, not only the focus: a window that
    was asking is seen when its workspace comes on screen, even if the window on
    top of it is the one that takes the keyboard — leaving again does not ask a
    second time."""
    def body(compositor):
        compositor.spawn_client("%s --app-id wet-jump-a --size 300x200 "
                                "--color 0000ff" % CLIENT, control=True)
        compositor.ok("wait_mapped 1")
        compositor.spawn_client("%s --app-id wet-jump-b --size 300x200 "
                                "--color ff0000" % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        # Both of them away, the second one last: it is the window on top
        compositor.ok("focus 1")
        compositor.ok("key super+shift+2")
        compositor.ok("settle")
        compositor.ok("key super+shift+2")
        compositor.ok("settle")
        compositor.ok("workspace 1")
        compositor.ok("settle")

        compositor.client_command("activate")
        compositor.ok("settle")
        time.sleep(0.3)
        if plate_left(compositor.dump("-")) != cell_left():
            raise fx.ScenarioError(
                "an activation from workspace 2 put no cell on the plate")

        # The workspace comes on screen from the keys, not from the cell: the
        # window on top takes the keyboard, and the one that asked does not
        compositor.ok("key super+2")
        compositor.ok("settle")
        time.sleep(0.3)
        if focused(compositor) != 2:
            raise fx.ScenarioError(
                "workspace 2 focused client %d, not the window on top"
                % focused(compositor))

        compositor.ok("workspace 1")
        compositor.ok("settle")
        time.sleep(0.3)
        frame = compositor.dump("-")
        if plate_left(frame) != DOTS_PLATE_X:
            raise fx.ScenarioError(
                "the cell came back: showing the workspace did not clear it")

    run("infobar = bottom\nlayout = tile\nborder = 0\n"
        "notify_critical_color = #336699\n", body)


def reload_keeps_fd0():
    """A reload that restarts the modules must leave fd 0 alone.

    `modules_finish` closes the pipe of every slot; a slot the config leaves
    empty has no pipe, and a zeroed struct reads as fd 0 — the compositor's
    stdin, or a control connection that the next accept hands the number to,
    whose reply then goes to a closed fd.
    """
    def body(compositor):
        pid = compositor.process.pid
        if not os.path.exists("/proc/%d/fd/0" % pid):
            raise fx.ScenarioError("the compositor has no fd 0 to begin with")
        # Its number, not just the name: the closed fd is handed to the next
        # pipe, so the slot that closed it is the one that took it
        was = os.readlink("/proc/%d/fd/0" % pid)
        # The file has to differ, or there is nothing for the reload to restart
        with open(os.environ["WET_CONFIG"], "w") as file:
            file.write("infobar = top\n"
                       "infobar_module = probe 60000 80 printf b\n")
        compositor.command("reload")
        now = os.readlink("/proc/%d/fd/0" % pid) \
            if os.path.exists("/proc/%d/fd/0" % pid) else "nothing"
        if now != was:
            raise fx.ScenarioError(
                "a reload with one module closed the compositor's fd 0: "
                "%s became %s" % (was, now))
        # The channel still answers: the reply is not lost on a dead fd
        compositor.command("workspace")

    run("infobar = top\ninfobar_module = probe 60000 80 printf a\n", body)


def width_probe(text):
    """A run that returns where the plate starts with `text` in an 80 px slot."""
    result = {}

    def body(compositor):
        time.sleep(0.4)
        result["left"] = plate_left(compositor.dump("-"))

    run("infobar = bottom\n"
        "infobar_module = probe 60000 80 printf %s\n" % text, body)
    return result["left"]


def run(text, body):
    directory = tempfile.mkdtemp()
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(text)
    os.environ["WET_CONFIG"] = path
    try:
        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
            body(compositor)
    finally:
        os.environ.pop("WET_CONFIG", None)


def main():
    print(" infobar = bottom")
    run("infobar = bottom\n", dots)
    print(" infobar = bottom, scroll over the plate")
    run("infobar = bottom\n", scroll)
    print(" infobar_module = probe 60000 80 printf <short|long>")
    short = width_probe("a")
    long = width_probe("aaaaaaaa")
    if short != long:
        raise fx.ScenarioError("an 80 px slot moved the plate: %d and %d"
                               % (short, long))
    # The dots and the padding plus the gap and the slot: a plate that starts
    # anywhere else is not the slot's width
    want = (WIDTH - (DOTS + BADGE + IDLE + ICON // 2 + 80 + 2 * PADDING)) // 2
    if short != want:
        raise fx.ScenarioError("an 80 px slot puts the plate at %d, not %d"
                               % (short, want))
    print(" infobar = bottom %d, the strip" % STRIP)
    run("infobar = bottom %d\nbackground = #000000\nanimations = 0\n"
        "layout = tile\n" % STRIP, autohide)
    print(" a reload restarts the module and leaves fd 0 open")
    reload_keeps_fd0()
    print(" infobar_calendar = clock")
    run("infobar = bottom\n"
        "background = #00ff00\n"
        "infobar_module = clock 60000 64 date +%H:%M\n"
        "infobar_calendar = clock\n", calendar)
    print(" a critical notification pins its workspace's dot")
    urgent()
    print(" an activation from another workspace puts a cell on the plate")
    run("infobar = bottom\nlayout = tile\nborder = 0\n"
        "notify_critical_color = #336699\n", jump)
    print(" showing the workspace clears the cell, whatever takes the focus")
    jump_seen()
    print("infobar: the dots are the workspaces, and a module's slot is the "
          "width it was given")


if __name__ == "__main__":
    sys.exit(fx.run("infobar", main))
