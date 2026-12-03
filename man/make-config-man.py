#!/usr/bin/env python3
"""`wet-config(5)` from `config.example`: one source, so the example a person
copies and the page that describes it cannot disagree.

    make-config-man.py ../config.example > wet-config.5

The example is already a man page in disguise: one block per key, a comment
block above the line that says what the key does and shows it, and `## Name`
lines between groups of them. The page is that text with the syntax turned into
roff — the comment below its key, the line as the example, `## Name` as a
section — so there is one text to keep right and not two.

Three things the page adds to a plain conversion:

* above every key, a `\\" key: <name>` comment. It draws nothing; it is the page
  saying which keys it documents, and `test/man_unit.py` reads it to compare
  them with the parser's table in `lib/config/config.c` — a key added to one of
  them and not the other fails that test.
* a run of indented lines (the lists: `tile`, `master`, the actions of `bind`)
  is set `nf`, so the columns stay columns instead of being re-wrapped into a
  sentence.
* roff's own characters are escaped: `\\`, a line that starts with a dot, and the
  hyphens of `#RRGGBB` and `--dump-config`.

A block whose prose is not its key's (`#` on a line alone ends the paragraph,
and the shape the file already had separates the two) is set as a paragraph of
its own: nothing here invents an order, it only follows the blank lines and the
`#` the writer put in.
"""

import re
import sys

WIDTH = 74

# A key line: `gaps = 8`, `workspace 2 = code`, `layout 3 = monocle`,
# `animations[bar] = 120`, `bind super+j = workspace 2`, and the commented-out
# form of any of them (`# shadow = 12`: the default is what the file keeps).
KEY = re.compile(r"^(#\s*)?([a-z][a-z0-9_]*)"
                 r"((?: [0-9]+)?(?:\[[^\]]+\])?"
                 r"| [A-Za-z0-9_+]+)?"
                 r"\s*=\s*(.*)$")

SECTION = re.compile(r"^##\s+(.*\S)\s*$")


def escape(text):
    """The characters that are roff's rather than the writer's.

    A word in backticks in the source is a key, a value or a command: it is set
    bold, because roff would turn the backticks into quotation marks.
    """
    parts = text.split("`")
    for i, part in enumerate(parts):
        part = part.replace("\\", "\\\\").replace("-", "\\-")
        if part[:1] in (".", "'"):
            part = "\\&" + part
        parts[i] = part
    # an odd segment is between two backticks
    return "".join("\\fB" + p + "\\fR" if i % 2 else p
                   for i, p in enumerate(parts))


def wrap(text, width=WIDTH):
    lines, line = [], ""
    for word in text.split():
        if line and len(line) + 1 + len(word) > width:
            lines.append(line)
            line = word
        elif not line:
            line = word
        else:
            line += " " + word
    if line:
        lines.append(line)
    return lines


def blocks(text):
    """The example as entry blocks: blank lines and a lone `#` separate them."""
    out, cur = [], []
    for line in text.splitlines():
        stripped = line.strip()
        if not stripped:
            if cur:
                out.append(cur)
            cur = []
            continue
        cur.append(stripped)
        if stripped == "#":
            out.append(cur)
            cur = []
    if cur:
        out.append(cur)
    return out


def entry(page, block):
    prose, tables, examples = [], [], []
    table = []
    for line in block:
        if line == "#":
            if table:
                tables.append(table)
                table = []
            prose.append("")            # a paragraph break
            continue
        comment = line.startswith("#")
        body = line[1:].lstrip() if comment else line
        if comment and line[1:].startswith("  "):
            table.append(body)
            continue
        if table:
            tables.append(table)
            table = []
        match = KEY.match(line)
        if match:
            sub = (match.group(3) or "").strip()
            examples.append((match.group(2),
                             (" " + sub) if sub and not sub.startswith("[")
                             else sub,
                             match.group(4).strip()))
            continue
        prose.append(body)
    if table:
        tables.append(table)

    for name, _, _ in examples:
        page.write('.\\" key: ' + name)
    if examples:
        name, sub, _ = examples[0]
        tag = name + sub
        page.write(".TP")
        page.write(".B " + escape(tag if len(tag) <= 24 else name))
        page.write(".RS")
        page.write(".nf")
        for name, sub, value in examples:
            page.write(escape(name + sub + (" = " + value if value else "")))
        page.write(".fi")
        page.write(".RE")

    paragraphs, current = [], []
    for line in prose:
        if not line:
            if current:
                paragraphs.append(current)
            current = []
        else:
            current.append(line)
    if current:
        paragraphs.append(current)

    for paragraph in paragraphs:
        page.write(".PP")
        for line in wrap(" ".join(paragraph)):
            page.write(escape(line))
    for table in tables:
        page.write(".PP")
        page.write(".RS")
        page.write(".nf")
        for line in table:
            page.write(escape(line))
        page.write(".fi")
        page.write(".RE")


class Out:
    """One line at a time, which is what roff is."""

    def __init__(self, stream):
        self.stream = stream

    def write(self, line=""):
        self.stream.write(line + "\n")


def main():
    source = open(sys.argv[1], encoding="utf-8").read()
    version = sys.argv[2] if len(sys.argv) > 2 else "0.1.0"
    write = Out(sys.stdout)
    out = write.write

    out('.TH WET\\-CONFIG 5 "2026\\-12\\-03" "wet-wm ' + version
        + '" "File formats"')
    # No hyphenation: a key is a name, and `blur_cache` broken as `blur-
    # cache` is a key that does not exist. The gaps a justified line then
    # needs are the smaller price
    out(".hy 0")
    out(".SH NAME")
    out("wet\\-config \\- the configuration file of the wet compositor")
    out(".SH DESCRIPTION")

    for block in blocks(source):
        section = None
        if len(block) == 1:
            section = SECTION.match(block[0])
        if section:
            out(".SH " + escape(section.group(1).upper()))
            continue
        entry(write, block)
    return 0


if __name__ == "__main__":
    sys.exit(main())
