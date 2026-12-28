#!/usr/bin/env python3
"""The OSD drop directory: `$XDG_RUNTIME_DIR/wet/osd` is an input.

A file put in the directory is shown as the WM's OSD and removed when its time
is up. The watcher is inotify in the Wayland loop, not the one-second tick, so
the plate is there without `wet --tick` and without waiting for a tick:

* a plain `>` write (IN_CLOSE_WRITE) and an atomic rename into the directory
  (IN_MOVED_TO) both show the plate;
* `volume` with `70` draws `volume 70%` with a 70% bar; a `.txt` file shows its
  text and no bar;
* a value above 100 (a PipeWire boost) is accepted up to 150 with a full bar,
  and past 150 it is ignored and removed like any other bad drop;
* the file stays while its OSD is on screen and is gone after `osd_timeout`;
* writing the file that is on screen again updates its plate at once and
  restarts its clock, instead of queueing behind itself;
* two files dropped together are shown one after the other (the first is
  removed, the second still shows after it, then goes too);
* a file that is not a value and not `.txt` is ignored and removed;
* `osd_timeout = 0` draws nothing and still consumes the file.

Mutations caught: no IN_MOVED_TO (an atomic save never shows); no IN_CLOSE_WRITE
(a plain `>` never shows); the file not unlinked at timeout (it is still there);
a single slot without the queue (the second file is lost or both get removed at
the first timeout); a rewrite of the visible file queued instead of updating the
plate (the old value stays up); the runtime clock not restarted on that update
(the file is unlinked early, while its plate is still up); the value limit back
at 100 (a 130 file is ignored: the OSD draws nothing).
"""

import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])

WIDTH, HEIGHT = 800, 600
TIMEOUT_MS = 700
WAIT = TIMEOUT_MS / 1000 + 0.15

CONFIG = ("background = #000000\nnotify_timeout = 8000\n"
          "osd_timeout = %d\ninfobar = bottom\nanimations = 0\n"
          % TIMEOUT_MS)

PAD = 10
TOP_ROWS = 100
LIGHT = 300


def frame(compositor):
    compositor.ok("settle")
    return compositor.dump("-")


def plate(compositor, background):
    image = frame(compositor)
    xs, ys = [], []
    for y in range(0, min(TOP_ROWS, HEIGHT)):
        for x in range(WIDTH):
            if pixel(image, x, y) != background:
                xs.append(x)
                ys.append(y)
    if not xs:
        return None
    return {"image": image, "x": min(xs), "right": max(xs),
            "width": max(xs) - min(xs) + 1,
            "top": min(ys), "bottom": max(ys),
            "height": max(ys) - min(ys) + 1}


def bright(colour):
    return sum(colour) > LIGHT


def bar(drawn):
    lefts, rights, rows = [], [], []
    for y in range(drawn["bottom"] - PAD + 1, drawn["bottom"] + 1):
        found = [x for x in range(drawn["x"], drawn["right"] + 1)
                 if bright(pixel(drawn["image"], x, y))]
        if found:
            rows.append(y)
            lefts.extend(found)
            rights.append(max(found))
    if not rows:
        return None
    return {"left": min(lefts), "width": max(rights) - min(lefts) + 1}


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError(message)


def drop_atomic(osd_dir, runtime, name, content):
    """Write outside the directory and rename in: only IN_MOVED_TO fires."""
    temporary = os.path.join(runtime, name + ".incoming")
    with open(temporary, "w") as file:
        file.write(content)
    os.rename(temporary, os.path.join(osd_dir, name))


def drop_plain(osd_dir, name, content):
    """Open, write, close in the directory: IN_CLOSE_WRITE fires."""
    with open(os.path.join(osd_dir, name), "w") as file:
        file.write(content)


def check_bar(compositor, background, value, what):
    drawn = plate(compositor, background)
    expect(drawn is not None, what + ": the OSD drew nothing")
    drawn_bar = bar(drawn)
    expect(drawn_bar is not None, what + ": the OSD has no bar")
    inner = drawn["width"] - 2 * PAD
    # Above 100 the bar is full (the text carries the number)
    share = min(value, 100)
    expect(abs(drawn_bar["width"] - inner * share / 100) <= 3,
           "%s: the bar is %d px of %d inner px, not %d%%"
           % (what, drawn_bar["width"], inner, share))
    return drawn


def check_bar_soon(compositor, background, value, what, timeout=1.5):
    """The inotify event and the control connection are two fds: let the
    event be processed before calling the frame wrong."""
    deadline = time.time() + timeout
    while True:
        try:
            return check_bar(compositor, background, value, what)
        except fx.ScenarioError:
            if time.time() >= deadline:
                raise
            time.sleep(0.05)


def main():
    if shutil.which("fc-match") is None:
        print("skipped: no fontconfig, so a message cannot be drawn")
        return 77

    directory = tempfile.mkdtemp(prefix="wet-osd-dir-")
    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write(CONFIG)
    os.environ["WET_CONFIG"] = config
    compositor = fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"])
    try:
        compositor.ok("settle")
        background = pixel(compositor.dump("-"), WIDTH // 2, HEIGHT // 2)
        runtime = compositor.runtime
        osd_dir = os.path.join(runtime, "wet", "osd")
        expect(os.path.isdir(osd_dir),
               "the compositor did not create $XDG_RUNTIME_DIR/wet/osd")

        # 1. An atomic rename into the directory (IN_MOVED_TO)
        drop_atomic(osd_dir, runtime, "volume", "70\n")
        check_bar(compositor, background, 70, "volume 70 (atomic rename)")
        path = os.path.join(osd_dir, "volume")
        expect(os.path.exists(path),
               "the file was removed while its OSD is still on screen")
        time.sleep(WAIT)
        expect(plate(compositor, background) is None,
               "the OSD from the directory is still there after osd_timeout")
        expect(not os.path.exists(path),
               "the file is still in osd/ after its OSD ended")

        # 2. A plain `>` write (IN_CLOSE_WRITE)
        drop_plain(osd_dir, "brightness", "40\n")
        check_bar(compositor, background, 40, "brightness 40 (plain write)")
        path = os.path.join(osd_dir, "brightness")
        time.sleep(WAIT)
        expect(not os.path.exists(path),
               "the plain-written file is still there after its OSD ended")

        # 2b. The same visible file written again: immediate update, new clock
        drop_plain(osd_dir, "volume", "65\n")
        check_bar(compositor, background, 65, "volume 65 before the rewrite")
        time.sleep(0.45)
        drop_plain(osd_dir, "volume", "60\n")
        drop_plain(osd_dir, "volume", "55\n")
        check_bar_soon(compositor, background, 55,
                       "volume 55 after two quick rewrites")
        path = os.path.join(osd_dir, "volume")
        time.sleep(0.45)
        expect(os.path.exists(path),
               "the refreshed file was unlinked on its old clock")
        check_bar(compositor, background, 55,
                  "volume 55 still up on the restarted clock")
        time.sleep(WAIT)
        expect(not os.path.exists(path),
               "the refreshed file is still there after its new osd_timeout")
        expect(plate(compositor, background) is None,
               "the refreshed OSD is still there after its new osd_timeout")

        # 2c. A value above 100 (a PipeWire boost): accepted up to 150 with a
        # full bar; past 150 it is ignored and removed
        drop_atomic(osd_dir, runtime, "volume", "130\n")
        check_bar(compositor, background, 130, "volume 130 (over 100)")
        path = os.path.join(osd_dir, "volume")
        time.sleep(WAIT)
        expect(not os.path.exists(path),
               "the 130 file is still there after its OSD ended")
        drop_atomic(osd_dir, runtime, "volume", "160\n")
        time.sleep(0.25)
        expect(plate(compositor, background) is None,
               "volume 160 drew an OSD, past the 150 limit")
        expect(not os.path.exists(os.path.join(osd_dir, "volume")),
               "volume 160 was not removed")

        # 3. Two files at once: shown one after the other, neither lost
        drop_atomic(osd_dir, runtime, "volume", "30\n")
        drop_atomic(osd_dir, runtime, "brightness", "80\n")
        check_bar(compositor, background, 30, "first of two: volume 30")
        first = os.path.join(osd_dir, "volume")
        second = os.path.join(osd_dir, "brightness")
        expect(os.path.exists(first) and os.path.exists(second),
               "the second file was removed before it was shown")
        time.sleep(WAIT)
        expect(not os.path.exists(first),
               "the first file is still there after its OSD ended")
        expect(os.path.exists(second),
               "the second queued file vanished with the first")
        check_bar(compositor, background, 80, "second of two: brightness 80")
        time.sleep(WAIT)
        expect(not os.path.exists(second),
               "the second file is still there after its OSD ended")
        expect(plate(compositor, background) is None,
               "a plate is still on screen after both files ended")

        # 4. A .txt file is free text with no bar
        drop_atomic(osd_dir, runtime, "hello.txt", "hello from the osd\n")
        drawn = plate(compositor, background)
        expect(drawn is not None, "hello.txt drew nothing")
        expect(bar(drawn) is None, "a .txt OSD drew a bar")
        time.sleep(WAIT)
        expect(not os.path.exists(os.path.join(osd_dir, "hello.txt")),
               "hello.txt is still there after its OSD ended")

        # 5. A file that is not a value and not .txt is ignored and removed
        drop_atomic(osd_dir, runtime, "junk", "not a number\n")
        time.sleep(0.25)
        expect(plate(compositor, background) is None,
               "junk drew an OSD")
        expect(not os.path.exists(os.path.join(osd_dir, "junk")),
               "junk was not removed")

        # 6. osd_timeout = 0: the file is consumed and nothing is drawn
        with open(config, "w") as file:
            file.write("background = #000000\nnotify_timeout = 8000\n"
                       "osd_timeout = 0\ninfobar = bottom\nanimations = 0\n")
        compositor.ok("reload")
        drop_atomic(osd_dir, runtime, "volume", "50\n")
        time.sleep(0.25)
        expect(plate(compositor, background) is None,
               "osd_timeout = 0 drew an OSD from the directory")
        expect(not os.path.exists(os.path.join(osd_dir, "volume")),
               "osd_timeout = 0 left the file in osd/")
    finally:
        compositor.close()


if __name__ == "__main__":
    try:
        sys.exit(main() or 0)
    except fx.ScenarioError as error:
        print("FAIL: %s" % error)
        sys.exit(1)
