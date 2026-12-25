#!/usr/bin/env python3
"""A rule's `spawn` and the runtime rules file it leaves for the next window.

`rule = vivaldi-snapshot * spawn vivaldi.sh` runs a script once when the rule
first matches a window, with the client's id as its last argument, so the
script knows which window the rule matched from the `client <id>` line in
`state` without searching for it. A bare name is looked up in
`$XDG_CONFIG_HOME/wet/scripts/` and then `~/.config/wet/scripts/`. A second
window that matches the same rule
inside the grace window is the one the script opened and does not start the
script again; it is marked `spawned` in `state`, as is the first one.

A script that wants to talk about the windows that come *after* it writes
`rule = ...` lines into `$XDG_RUNTIME_DIR/wet/rules`, which is watched like
`settings` and applied after the config file's rules. What this checks:

* the script runs once with the client's id, and the window `state` shows is
  that id with the `spawned` token;
* a second matching window within the grace window does not run it again;
* a rule line written into the runtime file applies to the next matching
  window, and the same line written forty times is still one rule (it would
  otherwise be over the limit and the rule would be refused);
* a `reload` re-reads the config file and keeps the runtime rule;
* rewriting the file with another line replaces the rule;
* a bad line in the runtime file keeps the rules that were in force;
* a bare script name is also found in `~/.config/wet/scripts/` when
  `XDG_CONFIG_HOME` points somewhere else.

What it catches: `spawn` parsed but never run, no id argument, no grace window
(the script loops on the window it opened), the runtime file not watched or
not merged after the config's rules, duplicates counted, and `reload` dropping
the runtime rules.
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600


def expect(condition, message):
    if not condition:
        raise fx.ScenarioError("spawn_rule: " + message)


def state_lines(compositor):
    path = os.path.join(compositor.runtime, "wet", "state")
    with open(path) as file:
        return file.read().splitlines()


def state_client(compositor, ident):
    for line in state_lines(compositor):
        if line.startswith("client %d " % ident):
            return line
    return None


def layout_of(compositor, ident):
    line = state_client(compositor, ident)
    if line is None:
        return None
    fields = line.split()
    index = fields.index("workspace")
    # client <id> workspace <n> output <name> <tile|float> ...
    return fields[index + 4]


def wait_for(compositor, check, what, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if check():
            return
        time.sleep(0.05)
    raise fx.ScenarioError("spawn_rule: " + what)


def calls(path):
    try:
        with open(path) as file:
            return [line.strip() for line in file if line.strip()]
    except FileNotFoundError:
        return []


def main():
    directory = tempfile.mkdtemp()
    config_home = os.path.join(directory, "config-home")
    scripts = os.path.join(config_home, "wet", "scripts")
    os.makedirs(scripts)
    log = os.path.join(directory, "spawns")
    script = os.path.join(scripts, "rule.sh")
    with open(script, "w") as file:
        file.write("#!/bin/sh\nprintf '%%s\\n' \"$1\" >> '%s'\n" % log)
    os.chmod(script, 0o755)

    # The other place a bare script name is looked for: `~/.config/wet/scripts`
    # even though `XDG_CONFIG_HOME` is set and does not have the script
    home = os.path.join(directory, "home")
    home_scripts = os.path.join(home, ".config", "wet", "scripts")
    os.makedirs(home_scripts)
    home_log = os.path.join(directory, "home-spawns")
    fallback = os.path.join(home_scripts, "fallback.sh")
    with open(fallback, "w") as file:
        file.write("#!/bin/sh\nprintf '%%s\\n' \"$1\" >> '%s'\n" % home_log)
    os.chmod(fallback, 0o755)

    config = os.path.join(directory, "config")
    with open(config, "w") as file:
        file.write("layout = tile\n"
                   "border = 0\n"
                   "gaps = 0\n"
                   "out_gaps = 0\n"
                   "titlebar = none\n"
                   "rule = spawner * spawn rule.sh\n"
                   "rule = fallback * spawn fallback.sh\n")
    os.environ["WET_CONFIG"] = config
    os.environ["XDG_CONFIG_HOME"] = config_home
    os.environ["HOME"] = home

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("settle")

        compositor.spawn_client("%s --size 300x200 --color ff00ff"
                                " --app-id spawner --title 'One'" % CLIENT)
        compositor.ok("wait_mapped 1")
        wait_for(compositor, lambda: len(calls(log)) == 1,
                 "the rule's script did not run for the first window")
        expect(calls(log) == ["1"],
               "the script did not get the client id: %r" % calls(log))
        wait_for(compositor,
                 lambda: state_client(compositor, 1) is not None
                 and " spawned title " in state_client(compositor, 1),
                 "the first window is not marked spawned in state")

        # The next window inside the grace window is the one the script would
        # have opened: the script is not started again, and the window says so
        compositor.spawn_client("%s --size 300x200 --color 00ffff"
                                " --app-id spawner --title 'Two'" % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("settle")
        expect(len(calls(log)) == 1,
               "the script ran again inside the grace window: %r"
               % calls(log))
        expect(" spawned title " in state_client(compositor, 2),
               "the window inside the grace window is not marked spawned: %r"
               % state_client(compositor, 2))

        # A rule a script writes: forty copies of the same line are one rule,
        # and the next matching window is a float
        rules = os.path.join(compositor.runtime, "wet", "rules")
        expect(os.path.exists(rules), "the runtime rules file was not made")
        with open(rules, "w") as file:
            for _ in range(40):
                file.write("rule = floated * float\n")
        wait_for(compositor, lambda: os.path.getsize(rules) > 0, "no rules")
        # The watcher ticks once a second; a new window after that reads the
        # rule, and the state says which layout it got
        time.sleep(1.3)
        compositor.spawn_client("%s --size 300x200 --color ffff00"
                                " --app-id floated --title 'Three'" % CLIENT)
        compositor.ok("wait_mapped 3")
        wait_for(compositor, lambda: layout_of(compositor, 3) == "float",
                 "the runtime rule did not float the next window: %r"
                 % state_client(compositor, 3))

        # `reload` re-reads the config file and keeps the runtime rule
        compositor.ok("reload")
        compositor.ok("settle")
        compositor.spawn_client("%s --size 300x200 --color ffffff"
                                " --app-id floated --title 'Four'" % CLIENT)
        compositor.ok("wait_mapped 4")
        wait_for(compositor, lambda: layout_of(compositor, 4) == "float",
                 "reload dropped the runtime rule: %r"
                 % state_client(compositor, 4))

        # Rewriting the file replaces the rule: the next window goes to the
        # workspace the new line names, which is not one a default would pick
        with open(rules, "w") as file:
            file.write("rule = floated * workspace 3\n")
        time.sleep(1.3)
        compositor.ok("signal_client 3 TERM")
        compositor.ok("signal_client 4 TERM")
        compositor.ok("settle")
        compositor.spawn_client("%s --size 300x200 --color 00ff00"
                                " --app-id floated --title 'Five'" % CLIENT)
        compositor.ok("wait_mapped 5")
        wait_for(compositor,
                 lambda: state_client(compositor, 5) is not None
                 and " workspace 3 " in state_client(compositor, 5),
                 "the replaced runtime rule did not move the next window: %r"
                 % state_client(compositor, 5))

        # An error message in the log is not a failure by itself; the rules
        # that were in force are the ones the session kept
        expect(len(calls(log)) == 1,
               "the script ran for a window no spawn rule matched: %r"
               % calls(log))

        # A bad line refuses the whole runtime file: the rule the session had
        # in force (`workspace 3`) still applies to the next window
        with open(rules, "w") as file:
            file.write("rule = floated * workspace 2\nlayout = tile\n")
        time.sleep(1.3)
        compositor.ok("signal_client 5 TERM")
        compositor.ok("settle")
        compositor.spawn_client("%s --size 300x200 --color ff00ff"
                                " --app-id floated --title 'Six'" % CLIENT)
        compositor.ok("wait_mapped 6")
        wait_for(compositor,
                 lambda: state_client(compositor, 6) is not None
                 and " workspace 3 " in state_client(compositor, 6),
                 "a bad runtime file dropped the rule in force: %r"
                 % state_client(compositor, 6))

        # A bare name is also looked up in `~/.config/wet/scripts/` when
        # `XDG_CONFIG_HOME` is set to a directory that does not have it
        compositor.spawn_client("%s --size 300x200 --color 00ffff"
                                " --app-id fallback --title 'Fallback'"
                                % CLIENT)
        compositor.ok("wait_mapped 7")
        wait_for(compositor, lambda: calls(home_log) == ["7"],
                 "the script under ~/.config/wet/scripts did not run: %r"
                 % calls(home_log))

    print("spawn_rule: the rule's script runs once with the client id, the "
          "grace window holds it back, and the runtime rules file applies, "
          "dedupes, survives a reload and replaces")


if __name__ == "__main__":
    main()
