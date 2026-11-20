#!/usr/bin/env python3
"""A browser's notification reaches the plate, which is the capability question.

This is the scenario that came out of a real session: the plate answered every
client on the bus that a test wrote, and Firefox showed nothing. The reason is
not the message and not the parse — it is `GetCapabilities`. Firefox offers the
person a default action on every notification it sends (a click on the toast is
how the tab that asked for it comes back), and it sends no notification at all to
a server that cannot take one. With only `["body"]` advertised, the browser's
D-Bus traffic stops after `GetServerInformation` and `GetCapabilities`: measured
on this machine, zero `Notify` calls, while `["body", "actions"]` gets them.

So the property here is a page's notification, drawn.

* the profile is this scenario's own, created empty with the prefs that grant
  the permission — the person's profile is not touched and no prompt is clicked;
* the page is served over `http://127.0.0.1`, which is a secure context, since
  the Notification API is not there otherwise;
* Firefox runs as a client of the compositor under test (the harness spawns it,
  so it inherits the fixture's `WAYLAND_DISPLAY` and the private bus), and what
  is looked for is the plate's own colour at the top of the screen, above the
  browser's window.

Skipped when the machine has no test Firefox (the binary is a path at configure
time) or no `dbus-daemon`: a browser without a bus is a browser whose
notifications have nowhere to go, which is the thing being measured.
"""

import http.server
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
FIREFOX = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

# The plate's colour, from src/notify.c, at the middle of the top edge where it
# goes: above the browser's window, and inside its top padding (above the text)
PLATE = (0x1d, 0x20, 0x21)
# The text, likewise, and the row its line is on: below the plate's padding
TEXT = (0xeb, 0xdb, 0xb2)
PLATE_X = WIDTH // 2
PLATE_Y = 28
TEXT_Y = 44

CONFIG = "background = #00ff00\nlayout = tile\nborder = 0\nnotify_timeout = 8000\n"

# What a browser needs to send the notification without a person clicking a
# permission prompt: the permission is granted for every page, and nothing
# requires a gesture first. The rest keeps the first run quiet
USER_JS = """\
user_pref("permissions.default.desktop-notification", 1);
user_pref("dom.webnotifications.enabled", true);
user_pref("dom.webnotifications.requireuserinteraction", false);
user_pref("alerts.useSystemBackend", true);
user_pref("browser.shell.checkDefaultBrowser", false);
user_pref("browser.startup.page", 0);
user_pref("browser.aboutwelcome.enabled", false);
user_pref("browser.sessionstore.resume_from_crash", false);
user_pref("datareporting.policy.dataSubmissionEnabled", false);
user_pref("toolkit.telemetry.enabled", false);
user_pref("app.update.enabled", false);
user_pref("app.update.auto", false);
user_pref("app.normandy.enabled", false);
user_pref("signon.rememberSignons", false);
"""

PAGE = """\
<!doctype html><meta charset="utf-8"><title>wet notify</title>
<body style="background:#c00">
<script>
function fire() {
  try { new Notification("Firefox", {body: "a notification from the page"}); }
  catch (e) { document.title = "ERR " + e; }
}
Notification.requestPermission().then(fire);
setTimeout(fire, 1500);
</script>
"""


def serve(directory):
    """The page, on a port the kernel picked: a fixed one is a port some other
    test or session may already have."""
    with open(os.path.join(directory, "index.html"), "w") as file:
        file.write(PAGE)

    class Handler(http.server.SimpleHTTPRequestHandler):
        def __init__(self, *args, **kwargs):
            super().__init__(*args, directory=directory, **kwargs)

        def log_message(self, *args):
            pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server.server_address[1]


def plate(compositor, deadline):
    """The frame in which the plate is on the screen, looked for rather than
    waited for: a browser's first start is seconds long and no fixed sleep is
    right for it."""
    frame = None
    while time.monotonic() < deadline:
        compositor.ok("settle")
        frame = compositor.dump("-")
        if pixel(frame, PLATE_X, PLATE_Y) == PLATE:
            return frame
        time.sleep(0.1)
    seen = pixel(frame, PLATE_X, PLATE_Y) if frame is not None else None
    raise fx.ScenarioError("the browser's notification never drew the plate: "
                           "(%d, %d) is %r, expected %r"
                           % (PLATE_X, PLATE_Y, seen, PLATE))


def main():
    if shutil.which("dbus-daemon") is None:
        print("notify_firefox: skipped, dbus-daemon is not on this machine")
        return

    directory = tempfile.mkdtemp()
    bus = subprocess.Popen(
        ["dbus-daemon", "--session", "--nofork", "--print-address"],
        stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    try:
        address = bus.stdout.readline().strip()
        if address == "":
            raise fx.ScenarioError("dbus-daemon did not say its address")

        path = os.path.join(directory, "config")
        with open(path, "w") as file:
            file.write(CONFIG)
        os.environ["WET_CONFIG"] = path

        profile = os.path.join(directory, "profile")
        os.mkdir(profile)
        with open(os.path.join(profile, "user.js"), "w") as file:
            file.write(USER_JS)

        port = serve(directory)

        with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"],
                           bus=address) as compositor:
            if "org.freedesktop.Notifications on the session bus" not in \
                    compositor.log_tail():
                print("notify_firefox: skipped, the compositor did not take "
                      "the name: %s"
                      % compositor.log_tail().strip().splitlines()[-1])
                return

            # The harness spawns it, so it is a client of the compositor under
            # test with the fixture's display and the fixture's bus
            compositor.spawn_client(
                "%s -profile %s -no-remote http://127.0.0.1:%d/"
                % (FIREFOX, profile, port))
            compositor.ok("wait_mapped 1")

            image = plate(compositor, time.monotonic() + 60)
            # The letters: the text colour somewhere on the line the message is
            # drawn on, which is what a box of the plate's own colour has not
            letters = [PLATE_X + dx for dx in range(-250, 251)
                       if pixel(image, PLATE_X + dx, TEXT_Y) == TEXT]
            if not letters:
                raise fx.ScenarioError("the plate has no text in it: row %d "
                                       "is all plate" % TEXT_Y)

        print("notify_firefox: a page's notification is the plate a browser's "
              "client puts on the screen")
    finally:
        bus.terminate()
        bus.wait(timeout=10)


if __name__ == "__main__":
    sys.exit(fx.run("notify_firefox", main))
