#!/usr/bin/env python3
"""A key bound on two lines: the file is applied, and the line that has no effect
is named.

Two lines on one key are one key — the later one wins, as in dwl — because a
config file with a stale line in it should not take every other line down with
it. What must not happen is winning in silence: a person who moved a binding and
left the old line behind has a key that looks bound to nothing, which is
indistinguishable from a compositor that ignored the file.

The assertions are each one property:

* one warning per key written twice, naming both lines (`line 2` replacing
  `on line 1`) and what the lost line said (`workspace 2`) — "duplicate" alone
  would leave the person grepping;
* a file that gives a *default* key another action warns about nothing:
  `bind super+f = close` below is exactly that, and the counts would catch a
  warning that cannot tell the two apart;
* the later line is the one in force: `key e` goes to workspace 3 and `key g` to
  5, not to the actions of the first lines;
* `reload` warns the same way — reading an unchanged file twice is two warnings
  for each key, so the second read's two are the reload's;
* and a file with one line that does not read is still read line by line: the
  bad line is its own message, the duplicate below it warns like any other, and
  the bindings it names are the file's.

The file is not edited behind the compositor's back — and nothing watches it any
more (`test/settings_watch.py` is the live half, and it is another file) — so the
counts are the reads this scenario made: at startup, and on the two `reload`s.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600

# Two keys written twice, and one default key given another action
CONFIG = """\
bind super+e = workspace 2
bind super+e = workspace 3
bind super+g = quit
bind super+g = workspace 5
bind super+f = close
"""

# A line that does not read, and then a duplicate: the bad line is one message
# and the rest of the file is still read
BROKEN = """\
gaps = banana
bind super+e = workspace 4
bind super+e = workspace 2
"""


def write_config(directory, text):
    path = os.path.join(directory, "config")
    with open(path, "w") as file:
        file.write(text)
    return path


def warnings(compositor, key=None):
    """The log's lines about a key written twice, all of them or one key's.

    Filtering on the message rather than counting every line keeps the shape of
    the log out of the assertion; the count is what says how many reads warned.
    """
    with open(compositor.log_path, "r", errors="replace") as log:
        text = log.read()
    lines = [line for line in text.splitlines()
             if "was already bound to" in line]
    if key is None:
        return lines
    return [line for line in lines if "`%s`" % key in line]


def expect(count, lines, what):
    if len(lines) != count:
        raise fx.ScenarioError("%s: %d warning(s), expected %d: %s"
                               % (what, len(lines), count, lines))


def expect_text(line, parts, what):
    for part in parts:
        if part not in line:
            raise fx.ScenarioError("%s: %r is not in %r" % (what, part, line))


def workspace(compositor):
    return compositor.ok("workspace")[0]


def main():
    directory = tempfile.mkdtemp()
    path = write_config(directory, CONFIG)
    os.environ["WET_CONFIG"] = path

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")

        # The startup read warns once per key, and says which line lost
        lines = warnings(compositor)
        expect(2, lines, "the duplicates at startup")
        e = warnings(compositor, "super+e")[0]
        expect_text(e, ["line 2:", "`workspace 2`", "on line 1"],
                    "the first duplicate")
        g = warnings(compositor, "super+g")[0]
        expect_text(g, ["line 4:", "`quit`", "on line 3"],
                    "the second duplicate")
        if warnings(compositor, "super+f"):
            raise fx.ScenarioError("a default key's override was called a "
                                   "duplicate: %s" % warnings(compositor,
                                                              "super+f"))
        if "super+f" in " ".join(lines):
            raise fx.ScenarioError("a warning named the default key: %s"
                                   % lines)

        # And the line in force is the later one, for both keys
        compositor.ok("key e")
        if workspace(compositor) != "workspace 3":
            raise fx.ScenarioError("key e did not take the second line: %s"
                                   % workspace(compositor))
        compositor.ok("key g")
        if workspace(compositor) != "workspace 5":
            raise fx.ScenarioError("key g did not take the second line: %s"
                                   % workspace(compositor))

        # `reload` is a read like the startup one: the same two lines, the same
        # two warnings, so a reload that read the file without looking warns
        # nothing here and the count stays at two
        compositor.ok("reload")
        expect(4, warnings(compositor), "the duplicates a reload read")

        # One bad line does not hide the rest: the duplicate below it warns like
        # any other, and the file — the two lines it could read — is in force
        write_config(directory, BROKEN)
        compositor.ok("reload")
        expect(5, warnings(compositor), "the duplicate after a bad line")
        compositor.ok("key e")
        if workspace(compositor) != "workspace 2":
            raise fx.ScenarioError(
                "the file after the bad line is not in force: %s"
                % workspace(compositor))

    print("config_duplicate_bind: a key written twice warns, and the last line "
          "wins")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("config_duplicate_bind", main))
