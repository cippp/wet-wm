#!/usr/bin/env python3
"""`notify-send` raises the same plate the channel's `notify` does.

The toast is the WM's own node (src/notify.c) and the channel has a command that
draws it. What a bar, a script or any program that does not know this compositor
has is the session bus: `org.freedesktop.Notifications`, the name every
notification client looks for. This scenario owns that name on a bus of its own
and talks to it the way those programs do.

One property each:

* the name is answered: `GetServerInformation` says `wet`, and `GetCapabilities`
  offers `body` and not the things this server does not have (actions, mark-up) —
  a capability it reads is a feature it will use;
* `Notify` draws: the plate appears at the top of the screen, and the background
  that was there is still the background around it;
* the id it answers is what closes it: `CloseNotification` takes the plate off
  the screen;
* the timeout is the client's: a notification that asks for a short one goes by
  itself, without anything else asking;
* a click on the plate is the default action: the notification's `default` key
  comes back as `ActionInvoked`, and the plate goes. `actions` is the capability
  a browser reads before it sends anything at all.

* a `urgency` of 2 is the plate in the config's critical colour, while 0 and 1
  are the ordinary one: the hint is read, not ignored.

The last phase is a real client (`notify-send`, which is libnotify's own tool and
so the shape a browser sends) rather than `dbus-send`, whose hints dictionary is
empty and which no program does.

The bus is this scenario's (`dbus-daemon --session`, an address of its own) and
is handed to the compositor explicitly — the harness never gives a compositor a
bus by default, because a name taken on the developer's own session bus would
take the notifications of the desktop this test is running on.

Skipped when the machine has no `dbus-daemon` or no `dbus-send`, or when the
build has no libdbus-1 (`-Ddbus=disabled`): the compositor then says so in its
log and the channel's command is the only way in, which is the behaviour every
other scenario already covers.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

# `image-data` is a struct in a variant, which `dbus-send` cannot spell: that one
# message is sent with Python's own dbus binding. The scenario's other checks do
# not need it, so a machine without it loses those two and says so
try:
    import dbus
except ImportError:
    dbus = None

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600

# The screen the plate has to stand out against, and the plate itself: the two
# colours src/notify.c draws with
BACKGROUND = (0, 255, 0)
PLATE = (0x1d, 0x20, 0x21)
# ...and the plate of a message a client marked critical. The config below sets
# it to a colour nothing else draws, so the key is read and not a constant
CRITICAL = (0x33, 0x66, 0x99)
# The config's own timeout is much longer than the one the client asks for, so
# the plate going away is the client's timeout being read and not a coincidence
CONFIG = ("background = #00ff00\nlayout = tile\nborder = 0\n"
          "notify_timeout = 8000\nnotify_critical_color = #336699\n"
          "notify_icon_size = 24\nicon_theme = wet-test\n")

# The icon the client's desktop entry points at: a solid square nothing else
# draws, so "the plate has a picture" is one pixel
ICON = (255, 0, 255)
ICON_SVG = ("<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24'>"
            "<rect width='24' height='24' fill='#ff00ff'/></svg>")
THEME = ("[Icon Theme]\nName=wet-test\nDirectories=24x24/apps\n\n"
         "[24x24/apps]\nSize=24\nType=Fixed\n")

# The middle of the top edge, where the plate goes: inside its top padding, above
# the text
PLATE_X = WIDTH // 2
PLATE_Y = 28

NAME = "org.freedesktop.Notifications"
PATH = "/org/freedesktop/Notifications"

# The left button, in the protocol's numbering (`pointer <x> <y> <button>`)
BTN_LEFT = 0x110


def call(env, method, *arguments, timeout=20):
    """One method call on this scenario's bus, and its reply as text."""
    result = subprocess.run(
        ["dbus-send", "--session", "--print-reply", "--type=method_call",
         "--dest=" + NAME, PATH, NAME + "." + method] + list(arguments),
        capture_output=True, text=True, env=env, timeout=timeout)
    if result.returncode != 0:
        raise fx.ScenarioError("dbus-send %s failed: %s"
                               % (method, result.stderr.strip()))
    return result.stdout


def said(reply):
    """The strings in a reply, in the order the reply has them."""
    return re.findall(r'string "(.*)"', reply)


def the_id(reply):
    match = re.search(r"uint32 (\d+)", reply)
    if match is None:
        raise fx.ScenarioError("the reply has no id in it: %r" % reply)
    return match.group(1)


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def sound_log(path, want, limit=3.0):
    """The player that was started, and what it was started with: the script the
    config names writes its argv to a file, so a sound is a line in a file and
    the test needs no audio device."""
    deadline = time.monotonic() + limit
    while time.monotonic() < deadline:
        if os.path.exists(path):
            with open(path) as file:
                if want in file.read():
                    return
        time.sleep(0.02)
    seen = ""
    if os.path.exists(path):
        with open(path) as file:
            seen = file.read()
    raise fx.ScenarioError("the player was not started with %r: %r"
                           % (want, seen))


def plate_has(image, colour):
    """Whether the plate's band has a pixel of `colour` in it: where the icon is
    depends on how wide the plate came out, and a scan does not care."""
    for y in range(24, 24 + 46):
        for x in range(0, WIDTH):
            if pixel(image, x, y) == tuple(colour):
                return True
    return False


def plate_gone(compositor, what, limit=3.0):
    """The plate leaves on its own or on request, and the screen is the
    background again: polled, because the clock is the compositor's."""
    deadline = time.monotonic() + limit
    while time.monotonic() < deadline:
        if pixel(frame(compositor), PLATE_X, PLATE_Y) == BACKGROUND:
            return
        time.sleep(0.02)
    raise fx.ScenarioError("%s: the plate is still on the screen" % what)


def send_pixels(address, width, height, colour, channels=4):
    """One `Notify` whose `image-data` is a solid `colour`.

    The hint is a struct inside a variant, which `dbus-send` cannot spell: its
    `dict:string:variant:` takes the basic types and nothing else. So this one
    message is sent from Python, through the same bus the scenario's other
    calls go to, and the way a client with a pixbuf in hand sends one.
    """
    bus = dbus.bus.BusConnection(address)
    object_path = bus.get_object(NAME, PATH)
    notifications = dbus.Interface(object_path, NAME)
    red, green, blue = colour
    row = bytes([255, red, green, blue]) * width
    pixels = row * height
    image = dbus.Struct(
        (dbus.Int32(width), dbus.Int32(height), dbus.Int32(width * 4),
         dbus.Boolean(True), dbus.Int32(8), dbus.Int32(channels),
         dbus.ByteArray(pixels)),
        signature="iiibiiay")
    notifications.Notify("nothing-here", dbus.UInt32(0), "", "pixels", "",
                         dbus.Array([], signature="s"),
                         dbus.Dictionary({"image-data": image},
                                         signature="sv"),
                         dbus.Int32(2500))


def main():
    for program in ("dbus-daemon", "dbus-send", "dbus-monitor"):
        if shutil.which(program) is None:
            print("notify_dbus: skipped, %s is not on this machine" % program)
            return

    directory = tempfile.mkdtemp()
    bus = subprocess.Popen(
        ["dbus-daemon", "--session", "--nofork", "--print-address"],
        stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    try:
        address = bus.stdout.readline().strip()
        if address == "":
            raise fx.ScenarioError("dbus-daemon did not say its address")
        env = dict(os.environ, DBUS_SESSION_BUS_ADDRESS=address)

        path = os.path.join(directory, "config")
        os.environ["WET_CONFIG"] = path

        # The players a notification starts, as scripts that write their argv
        # to a file: one named like canberra (flags and a sound name) and one
        # like everything else (a file). Nothing touches an audio device
        sound = os.path.join(directory, "sound")
        canberra = os.path.join(directory, "canberra-gtk-play")
        plain = os.path.join(directory, "plain-player")
        for program in (canberra, plain):
            with open(program, "w") as file:
                file.write("#!/bin/sh\nprintf '%%s\\n' \"$*\" >> %s\n" % sound)
            os.chmod(program, 0o755)

        def write_config(command, extra=""):
            with open(path, "w") as file:
                file.write(CONFIG + "notify_sound_command = %s\n" % command
                           + extra)

        write_config(canberra)

        # A theme and a desktop entry of the scenario's own, in XDG's own
        # place: the icon is #ff00ff, a colour nothing else draws, so "the
        # plate has a picture" is one pixel
        data = os.path.join(directory, "data")
        apps = os.path.join(data, "applications")
        theme_icon = os.path.join(data, "icons", "wet-test", "24x24", "apps")
        os.makedirs(apps)
        os.makedirs(theme_icon)
        with open(os.path.join(data, "icons", "wet-test", "index.theme"),
                  "w") as file:
            file.write(THEME)
        with open(os.path.join(theme_icon, "wet-test-icon.svg"), "w") as file:
            file.write(ICON_SVG)
        with open(os.path.join(apps, "wet-test-app.desktop"), "w") as file:
            file.write("[Desktop Entry]\nName=Wet test\nIcon=wet-test-icon\n")
        # A second entry whose `Icon=` is a path, which the spec allows and a
        # real entry on this machine uses
        with open(os.path.join(apps, "wet-test-path.desktop"), "w") as file:
            file.write("[Desktop Entry]\nName=Wet test, by path\nIcon=%s\n"
                       % os.path.join(theme_icon, "wet-test-icon.svg"))
        # ...and one that names the file, extension and all, which is a name
        # with an extension in the theme's eyes
        with open(os.path.join(apps, "wet-test-ext.desktop"), "w") as file:
            file.write("[Desktop Entry]\nName=Wet test, by file name\n"
                       "Icon=wet-test-icon.svg\n")
        os.environ["XDG_DATA_HOME"] = data

        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                           bus=address) as compositor:
            if "org.freedesktop.Notifications on the session bus" not in \
                    compositor.log_tail():
                # A build without libdbus-1, or a name that was taken: the log
                # is the whole of what this session loses, and the scenario has
                # nothing to test
                print("notify_dbus: skipped, the compositor did not take the "
                      "name: %s" % compositor.log_tail().strip().splitlines()[-1])
                return

            info = said(call(env, "GetServerInformation"))
            if info[:2] != ["wet", "wet-wm"]:
                raise fx.ScenarioError("the server information is %r, expected "
                                       "wet/wet-wm" % (info,))
            capabilities = said(call(env, "GetCapabilities"))
            if "body" not in capabilities:
                raise fx.ScenarioError("the server does not offer body: %r"
                                       % (capabilities,))
            # `actions` has to be there: Firefox offers a default action on
            # every notification and sends nothing at all to a server that
            # cannot take one. `body-markup` is still a promise not kept
            if "actions" not in capabilities:
                raise fx.ScenarioError("the server does not offer actions: %r"
                                       % (capabilities,))
            # ...and `icon-static`, because a picture is drawn either way: the
            # client's `app_icon` on the plate, or the pixels of `image-data`
            if "icon-static" not in capabilities:
                raise fx.ScenarioError("the server does not offer icon-static: "
                                       "%r" % (capabilities,))
            for offered in ("body-markup", "persistence"):
                if offered in capabilities:
                    raise fx.ScenarioError("the server offers %r and does not "
                                           "implement it" % offered)

            # The background is the screen, and the plate is not on it yet
            check_pixel(frame(compositor), PLATE_X, PLATE_Y,
                        "the screen before the notification", BACKGROUND)

            reply = call(env, "Notify", "string:dbus-send", "uint32:0",
                         "string:", "string:hello from the bus", "string:",
                         "array:string:", "dict:string:variant:", "int32:2000")
            first = the_id(reply)
            check_pixel(frame(compositor), PLATE_X, PLATE_Y,
                        "the plate a notification raised", PLATE)
            check_pixel(frame(compositor), WIDTH // 2, HEIGHT // 2,
                        "the screen under the plate", BACKGROUND)

            # The id it answered is how the client takes it back
            call(env, "CloseNotification", "uint32:" + first)
            plate_gone(compositor, "Closed")

            # A short timeout is the client's, and the plate goes by itself
            call(env, "Notify", "string:dbus-send", "uint32:0",
                 "string:", "string:brief", "string:", "array:string:",
                 "dict:string:variant:", "int32:300")
            check_pixel(frame(compositor), PLATE_X, PLATE_Y,
                        "the plate a brief notification raised", PLATE)
            plate_gone(compositor, "Expired")

            # A click on the plate is the default action, and the bus hears it
            signals = os.path.join(directory, "signals")
            monitor = subprocess.Popen(
                ["dbus-monitor", "--session",
                 "type='signal',interface='org.freedesktop.Notifications'"],
                stdout=open(signals, "w"), stderr=subprocess.DEVNULL, env=env)
            try:
                time.sleep(0.5)
                call(env, "Notify", "string:dbus-send", "uint32:0",
                     "string:", "string:clickable", "string:",
                     "array:string:default,Activate",
                     "dict:string:variant:", "int32:8000")
                check_pixel(frame(compositor), PLATE_X, PLATE_Y,
                            "the plate an action notification raised", PLATE)
                compositor.ok("pointer %d %d %d" % (PLATE_X, PLATE_Y,
                                                    BTN_LEFT))
                plate_gone(compositor, "Clicked")
            finally:
                monitor.terminate()
                monitor.wait(timeout=10)
            with open(signals) as file:
                seen = file.read()
            if "member=ActionInvoked" not in seen \
                    or 'string "default"' not in seen:
                raise fx.ScenarioError("the click did not invoke the action: "
                                       "%r" % seen[-400:])
            if "member=NotificationClosed" not in seen:
                raise fx.ScenarioError("the clicked plate was not closed on "
                                       "the bus: %r" % seen[-400:])

            # The client a browser is: Firefox speaks through libnotify, so
            # libnotify's own tool is the shape that has to work — an `app_name`,
            # a `desktop-entry` and an `urgency` hint, and an icon this server
            # does not draw. `dbus-send` above sends an empty hints dictionary,
            # which is not what any real client sends
            if shutil.which("notify-send") is not None:
                sent = subprocess.run(
                    ["notify-send", "-a", "firefox", "-u", "normal",
                     "-i", "firefox", "-t", "2500", "libnotify",
                     "the client a browser uses"],
                    capture_output=True, text=True, env=env, timeout=20)
                if sent.returncode != 0:
                    raise fx.ScenarioError("notify-send failed: %s"
                                           % sent.stderr.strip())
                check_pixel(frame(compositor), PLATE_X, PLATE_Y,
                            "the plate a libnotify client raised", PLATE)
                plate_gone(compositor, "libnotify", limit=4.0)

                # The hint that changes the plate: `urgency` is a byte, and 2 is
                # the one a person must not miss. 0 and 1 are the ordinary
                # colours — the same pixels, not a different shade
                for urgency, want, what in (("low", PLATE, "a low-urgency"),
                                            ("critical", CRITICAL,
                                             "a critical")):
                    sent = subprocess.run(
                        ["notify-send", "-a", "firefox", "-u", urgency,
                         "-t", "2500", "libnotify", "the urgency hint"],
                        capture_output=True, text=True, env=env, timeout=20)
                    if sent.returncode != 0:
                        raise fx.ScenarioError(
                            "notify-send -u %s failed: %s"
                            % (urgency, sent.stderr.strip()))
                    check_pixel(frame(compositor), PLATE_X, PLATE_Y,
                                "the plate %s notification raised" % what,
                                want)
                    plate_gone(compositor, "urgency", limit=4.0)

            # The icon: the client names a desktop entry, the entry names an
            # icon, and the icon is drawn at the plate's left edge
            call(env, "Notify", "string:dbus-send", "uint32:0", "string:",
                 "string:with an icon", "string:", "array:string:",
                 "dict:string:variant:desktop-entry,string:wet-test-app",
                 "int32:2500")
            image = frame(compositor)
            check_pixel(image, PLATE_X, PLATE_Y,
                        "the plate of a message with an icon", PLATE)
            if not plate_has(image, ICON):
                raise fx.ScenarioError("the plate has no icon in it: the "
                                       "desktop entry's Icon= is not drawn")
            plate_gone(compositor, "icon", limit=4.0)

            # The same picture named by path, without a theme in the way
            call(env, "Notify", "string:dbus-send", "uint32:0", "string:",
                 "string:an icon by path", "string:", "array:string:",
                 "dict:string:variant:desktop-entry,string:wet-test-path",
                 "int32:2500")
            image = frame(compositor)
            if not plate_has(image, ICON):
                raise fx.ScenarioError("an entry whose Icon= is a path draws no "
                                       "icon")
            plate_gone(compositor, "icon by path", limit=4.0)

            # The same icon named with its extension
            call(env, "Notify", "string:dbus-send", "uint32:0", "string:",
                 "string:an icon by file name", "string:", "array:string:",
                 "dict:string:variant:desktop-entry,string:wet-test-ext",
                 "int32:2500")
            image = frame(compositor)
            if not plate_has(image, ICON):
                raise fx.ScenarioError("an entry whose Icon= has an extension "
                                       "draws no icon")
            plate_gone(compositor, "icon by file name", limit=4.0)

            # ...and `app_icon`: the icon the client hands over itself, for a
            # client whose name is in no theme entry and no entry at all. The
            # path is the picture; the name the message gives is not
            call(env, "Notify", "string:nothing-here", "uint32:0",
                 "string:" + os.path.join(theme_icon, "wet-test-icon.svg"),
                 "string:app_icon", "string:", "array:string:",
                 "dict:string:variant:", "int32:2500")
            image = frame(compositor)
            if not plate_has(image, ICON):
                raise fx.ScenarioError("a client whose app_icon is a path draws "
                                       "no icon")
            plate_gone(compositor, "app_icon", limit=4.0)

            # ...and the same, without a path: a name the theme does know, which
            # is what a client that says `-i firefox` sends
            call(env, "Notify", "string:nothing-here", "uint32:0",
                 "string:wet-test-icon", "string:app_icon by name",
                 "string:", "array:string:", "dict:string:variant:",
                 "int32:2500")
            image = frame(compositor)
            if not plate_has(image, ICON):
                raise fx.ScenarioError("a client whose app_icon is a theme name "
                                       "draws no icon")
            plate_gone(compositor, "app_icon by name", limit=4.0)

            # ...and the pixels the client draws itself: the `image-data` hint,
            # a struct in a variant. A client with a pixbuf in hand sends this
            # and not a name, and the picture is the one it sent
            if dbus is None:
                print("notify_dbus: skipped the image-data runs, python3-dbus "
                      "is not on this machine")
                return
            send_pixels(address, 24, 24, ICON)
            image = frame(compositor)
            if not plate_has(image, ICON):
                raise fx.ScenarioError("the pixels a client handed over are not "
                                       "on the plate")
            plate_gone(compositor, "image-data", limit=4.0)

            # ...and a shape the reader does not know is refused whole, not
            # half-decoded: three channels is not ARGB32, and the plate is a
            # plate with no picture rather than one with striped pixels
            send_pixels(address, 24, 24, ICON, channels=3)
            image = frame(compositor)
            check_pixel(image, PLATE_X, PLATE_Y,
                        "the plate of an image with three channels", PLATE)
            if plate_has(image, ICON):
                raise fx.ScenarioError("an image with three channels was drawn")
            plate_gone(compositor, "image-data refused", limit=4.0)

            # The sound a client asks for by name: canberra's own spelling, a
            # flag and the theme's name
            call(env, "Notify", "string:dbus-send", "uint32:0", "string:",
                 "string:with a sound name", "string:", "array:string:",
                 "dict:string:variant:sound-name,string:dialog-warning",
                 "int32:2500")
            sound_log(sound, "-i dialog-warning")
            plate_gone(compositor, "sound name", limit=4.0)

            # The player a file needs: a plain program and the path as its only
            # argument
            write_config(plain)
            compositor.ok("reload")
            beep = os.path.join(directory, "beep.oga")
            call(env, "Notify", "string:dbus-send", "uint32:0", "string:",
                 "string:with a sound file", "string:", "array:string:",
                 "dict:string:variant:sound-file,string:" + beep, "int32:2500")
            sound_log(sound, beep)
            plate_gone(compositor, "sound file", limit=4.0)

            # The line is a command line and not a program name: an argument of
            # the player's own is kept, and the sound is added after it
            write_config(canberra + " -V 15")
            compositor.ok("reload")
            call(env, "Notify", "string:dbus-send", "uint32:0", "string:",
                 "string:a player with an argument", "string:", "array:string:",
                 "dict:string:variant:sound-name,string:dialog-warning",
                 "int32:2500")
            sound_log(sound, "-V 15 -i dialog-warning")
            plate_gone(compositor, "command with an argument", limit=4.0)

            # `notify_sound[<urgency>]`: the sound a client that sends no hint
            # gets, per urgency, and nothing for the urgencies the file leaves
            # out — the same message, two urgencies, one player line and none
            write_config(canberra, "notify_sound[2] = dialog-error\n")
            compositor.ok("reload")
            call(env, "Notify", "string:dbus-send", "uint32:0", "string:",
                 "string:a critical message", "string:", "array:string:",
                 "dict:string:variant:urgency,byte:2", "int32:2500")
            sound_log(sound, "-i dialog-error")
            plate_gone(compositor, "fallback sound", limit=4.0)

            silent = open(sound).read()
            call(env, "Notify", "string:dbus-send", "uint32:0", "string:",
                 "string:an ordinary message", "string:", "array:string:",
                 "dict:string:variant:urgency,byte:1", "int32:2500")
            time.sleep(0.5)
            if open(sound).read() != silent:
                raise fx.ScenarioError("an urgency with no fallback played "
                                       "a sound")
            plate_gone(compositor, "no fallback", limit=4.0)

            write_config(canberra)
            compositor.ok("reload")

            # `suppress-sound` is a client asking for silence, and a client that
            # asks for a sound the session cannot play is still a plate
            before = open(sound).read()
            call(env, "Notify", "string:dbus-send", "uint32:0", "string:",
                 "string:a silent notification", "string:", "array:string:",
                 "dict:string:variant:sound-file,string:" + beep
                 + ",suppress-sound,boolean:true", "int32:2500")
            time.sleep(0.5)
            if open(sound).read() != before:
                raise fx.ScenarioError("suppress-sound still started a player")
            plate_gone(compositor, "suppressed sound", limit=4.0)

            write_config("/nonexistent/wet-no-player")
            compositor.ok("reload")
            call(env, "Notify", "string:dbus-send", "uint32:0", "string:",
                 "string:no player on this machine", "string:", "array:string:",
                 "dict:string:variant:sound-file,string:" + beep, "int32:2500")
            check_pixel(frame(compositor), PLATE_X, PLATE_Y,
                        "the plate of a message with no player to play it",
                        PLATE)
            if open(sound).read() != before:
                raise fx.ScenarioError("a player that does not exist still ran")
            plate_gone(compositor, "no player", limit=4.0)

            # ...and a client the theme knows nothing about is a plate without
            # a picture, with its message still drawn
            call(env, "Notify", "string:nothing-here", "uint32:0",
                 "string:", "string:no icon for this one", "string:",
                 "array:string:",
                 "dict:string:variant:desktop-entry,string:nothing-here",
                 "int32:2500")
            image = frame(compositor)
            check_pixel(image, PLATE_X, PLATE_Y,
                        "the plate of a client without an icon", PLATE)
            if plate_has(image, ICON):
                raise fx.ScenarioError("a client with no theme entry still has "
                                       "an icon")
            plate_gone(compositor, "no icon", limit=4.0)

        print("notify_dbus: a notification on the bus is the plate the channel "
              "draws")
    finally:
        bus.terminate()
        bus.wait(timeout=10)


if __name__ == "__main__":
    sys.exit(fx.run("notify_dbus", main))
