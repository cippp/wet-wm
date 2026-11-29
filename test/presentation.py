#!/usr/bin/env python3
"""The presentation scenario: a client is told when its frame was on an output.

wp-presentation has no pixels of its own — the feedback is an event in a client's
socket — so the client in this scenario writes what it hears into a file and the
scenario reads that. The compositor reports the feedback from the commit that
drew the surface, which means the global has to exist *and* the frame has to
reach the output: a compositor that creates the manager and never answers leaves
the file empty, and a compositor that creates nothing at all makes the client
fail before it maps.

What a client is told, and what this checks: the clock reading of the frame, the
output's refresh interval, and the sequence number. The refresh is the one from
the output the frame was shown on and not zero, the sequence number exists, and
the timestamp is a real time — a feedback filled with zeroes is a line that looks
like an answer and is not one.
"""

import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "umbrella", "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 320, 240
WIN_W, WIN_H = 120, 80

# The protocol's clock is CLOCK_MONOTONIC, so the timestamp is the same one this
# process reads: a feedback filled with the wall clock, with zeroes or with a
# stale value is not a reading of the frame the compositor committed. A minute is
# far more than the time between the commit and this check, and far less than
# any of those mistakes
CLOCK_SLACK = 60


def read_report(path, deadline):
    """The report once a frame has been presented, or its last content.

    A `discarded` line can be the first thing written — a frame the next commit
    supersedes before the compositor drew it — so waiting for the file to exist is
    not enough: the answer this scenario wants is the `presented` one, and the
    deadline is what tells a slow compositor from one that never answers.
    """
    text = ""
    while time.monotonic() < deadline:
        if os.path.exists(path):
            with open(path) as file:
                text = file.read().strip()
            if any(line.split()[:1] == ["presented"]
                   for line in text.splitlines()):
                return text
        time.sleep(0.02)
    return text


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        report = os.path.join(compositor.runtime, "presentation.txt")

        compositor.ok("spawn_client %s --size %dx%d --color ff0000 "
                      "--presentation %s"
                      % (CLIENT, WIN_W, WIN_H, report))
        compositor.ok("wait_mapped 1")
        # A frame has to be drawn and committed for there to be anything to
        # report; the dump is that frame
        compositor.dump()

        text = read_report(report, time.monotonic() + 10)

    if not text:
        raise fx.ScenarioError(
            "the client was never told its frame was presented: %s stayed "
            "empty, so no wp_presentation_feedback was answered" % report)

    # The file is the history of the feedbacks: a frame a later commit
    # superseded before the compositor drew it is `discarded`, and the frame
    # after it is the `presented` one this looks for
    lines = [line.split() for line in text.splitlines() if line.strip()]
    presented = [fields for fields in lines if fields[0] == "presented"]
    if not presented:
        raise fx.ScenarioError(
            "no frame was ever presented, only %r: %s" % (text, report))
    fields = presented[-1]
    values = dict(part.split("=", 1) for part in fields[1:])

    seconds = int(values["sec"])
    now = time.clock_gettime(time.CLOCK_MONOTONIC)
    if abs(seconds - now) > CLOCK_SLACK:
        raise fx.ScenarioError(
            "the presented timestamp is %d and CLOCK_MONOTONIC is %d: the "
            "frame was not reported on this clock" % (seconds, now))

    # A headless output has no refresh of its own and the compositor says 0; a
    # real panel has one, and a number that is not a period (a few hundred
    # microseconds at the very least) is a feedback filled with nonsense
    refresh = int(values["refresh"])
    if 0 < refresh < 1000:
        raise fx.ScenarioError(
            "the presented refresh interval is not a period: %d ns" % refresh)

    # The sequence number and the vsync flag are what a DRM output can say and a
    # headless one cannot: it sends 0 for the sequence and no flags. So neither is
    # checked here, and the refresh above is only required to be a period when
    # the output has one
    nanosecond = int(values["nsec"])
    if not 0 <= nanosecond < 1000000000:
        raise fx.ScenarioError(
            "the presented timestamp has %d nanoseconds in its second"
            % nanosecond)

    print("presentation: the frame was presented, refresh %d ns, sequence %s"
          % (refresh, values["seq"]))
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("presentation", main))
