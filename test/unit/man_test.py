#!/usr/bin/env python3
"""`wet-config(5)` documents every key `config.example` names, and no other.

The page is generated from the example, so this is the generator's own test: a
key line it does not recognise — a shape it does not match, a block it misreads
— is a key that is in the example and not in the page, and a key the page names
that the example does not is a marker no block wrote. Both are a page that
silently lost a key, which is the one thing a generated page can do wrong.

It is the other half of `config_example`, which reads the example against the
parser's own key list. The chain is parser → example → page, and each test
covers one arrow; neither is vacuous, because the generator and the parser can
each grow a key alone.

What it does not do is render the page: that needs groff, which is not a build
dependency of this repository.
"""

import os
import re
import sys

# The shapes a key line can have, which is the generator's own table: a key, an
# optional number or bracket after it (`layout 2`, `animations[bar]`), a chord
# (`bind super+j`), and the `#` a documented example is usually behind.
KEY = re.compile(r"^#*\s*([a-z][a-z0-9_]*)"
                 r"(?: [0-9]+|\[[^\]]+\]| [A-Za-z0-9_+]+)?"
                 r"\s*=\s*(\S.*)$")

# What the generator writes above every key it documents; roff draws it as
# nothing, and it is the page saying which keys it has
MARKER = re.compile(r"^\.\\\" key: (\S+)$")


def example_keys(path):
    keys = set()
    with open(path, "r", encoding="utf-8") as file:
        for line in file:
            match = KEY.match(line.rstrip("\n"))
            if match:
                keys.add(match.group(1))
    return keys


def page_keys(path):
    keys = set()
    with open(path, "r", encoding="utf-8") as file:
        for line in file:
            match = MARKER.match(line.rstrip("\n"))
            if match:
                keys.add(match.group(1))
    return keys


def main():
    example, page = sys.argv[1], sys.argv[2]
    for path in (example, page):
        if not os.path.exists(path):
            print("man: %s is missing" % os.path.abspath(path), file=sys.stderr)
            return 1

    documented = example_keys(example)
    written = page_keys(page)
    # A parse that found nothing would agree with a page that says nothing
    if len(documented) < 60:
        print("man: only %d keys were read out of %s: %s"
              % (len(documented), example, " ".join(sorted(documented))),
              file=sys.stderr)
        return 1
    if len(written) < 60:
        print("man: only %d keys were documented in %s: %s"
              % (len(written), page, " ".join(sorted(written))),
              file=sys.stderr)
        return 1

    missing = sorted(documented - written)
    extra = sorted(written - documented)
    if missing or extra:
        if missing:
            print("man: the page documents no line for %s"
                  % " ".join(missing), file=sys.stderr)
        if extra:
            print("man: the page documents %s, which the example does not name"
                  % " ".join(extra), file=sys.stderr)
        return 1

    print("man: %d keys, and the page has one for each" % len(documented))
    return 0


if __name__ == "__main__":
    sys.exit(main())
