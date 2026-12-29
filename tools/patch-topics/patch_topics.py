#!/usr/bin/env python3
"""The Thimsy patch by topic (docs/lineage-base.md, "The patch, by topic").

    patch_topics.py list             what each topic holds: files, pieces, lines
    patch_topics.py check            every section and piece of the patch has one topic, and every rule is used
    patch_topics.py export DIR       one patch file per topic; applied in order they give the same tree
    patch_topics.py show TOPIC       that topic's patch, on stdout

patches/thimsy/ stays as it is, one patch in parts, and the build still applies that. topics.txt beside this
file says which topic every change outside Nano belongs to; Nano's own files are the topic `nano`. The export
is what a move to another base works with: one topic at a time, each with its own test.

topics.txt has one rule a line; blank lines and text after # are skipped:

    topic NAME  what it is            a topic; topics are exported in the order they are named here
    NAME  PATH                        the file at PATH, or with a * the files that match (* crosses folders)
    NAME  PATH  has TEXT              only the pieces (@@ hunks) of PATH with TEXT in a line they add or
                                      remove; the others go by the file's next rule

The first rule that fits decides, so a file's `has` rules come before its plain one.
"""
from __future__ import annotations

import fnmatch
import os
import re
import sys
from typing import Dict, List, Optional, Tuple

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tools", "nano-tree"))

from nanotree.config import NanoTreeError, Upstream  # noqa: E402
from nanotree.patchfile import Patch, Section  # noqa: E402
from nanotree.series import PATCH_DIR_REL, read_series_dir  # noqa: E402

RULES = os.path.join(HERE, "topics.txt")
NANO = "nano"
_HUNK = re.compile(rb"(?m)^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@")
_NAME = re.compile(r"^[a-z][a-z0-9-]*$")


class TopicError(Exception):
    pass


class Rule:
    def __init__(self, line: int, topic: str, path: str, text: Optional[str]):
        self.line, self.topic, self.path, self.text, self.used = line, topic, path, text, False

    def fits(self, path: str) -> bool:
        return fnmatch.fnmatchcase(path, self.path) if "*" in self.path else path == self.path


class Hunk:
    """One @@ piece: its old start, its line counts, and its bytes after the numbers."""

    def __init__(self, data: bytes):
        m = _HUNK.match(data)
        self.old, self.new = int(m[1]), int(m[3])
        self.nold = 1 if m[2] is None else int(m[2])
        self.nnew = 1 if m[4] is None else int(m[4])
        self.rest = data[m.end():]
        self.delta = self.nnew - self.nold

    def changed(self) -> bytes:
        return b"\n".join(x for x in self.rest.split(b"\n")[1:] if x[:1] in (b"+", b"-"))

    def at(self, old: int, new: int) -> bytes:
        def span(start, count):
            return b"%d" % start if count == 1 else b"%d,%d" % (start, count)
        return b"@@ -" + span(old, self.nold) + b" +" + span(new, self.nnew) + b" @@" + self.rest


def parse_rules(text: str) -> Tuple[Dict[str, str], List[Rule]]:
    topics: Dict[str, str] = {}
    rules: List[Rule] = []
    for n, raw in enumerate(text.splitlines(), 1):
        line = re.sub(r"(^|\s)#.*$", "", raw).strip()
        if not line:
            continue
        words = line.split(None, 2)
        if words[0] == "topic":
            if len(words) < 3 or not _NAME.match(words[1]) or words[1] in topics:
                raise TopicError("topics.txt:%d: topic NAME description, each name once" % n)
            topics[words[1]] = words[2]
            continue
        if words[0] not in topics:
            raise TopicError("topics.txt:%d: no topic %s is named above this line" % (n, words[0]))
        if len(words) < 2 or (len(words) == 3 and not words[2].startswith("has ")):
            raise TopicError("topics.txt:%d: NAME PATH, or NAME PATH has TEXT" % n)
        rules.append(Rule(n, words[0], words[1], words[2][4:].strip() if len(words) == 3 else None))
    if NANO in topics:
        raise TopicError("topics.txt: `%s` is Nano's own folder and is not named here" % NANO)
    return topics, rules


def cut(section: Section) -> Tuple[bytes, List[Hunk]]:
    """The section's header and its hunks. A new, deleted or binary file has none: it moves whole."""
    if section.binary or section.added or section.deleted:
        return section.data, []
    starts = [m.start() for m in _HUNK.finditer(section.data)]
    if not starts:
        return section.data, []
    ends = starts[1:] + [len(section.data)]
    return section.data[:starts[0]], [Hunk(section.data[a:b]) for a, b in zip(starts, ends)]


class Split:
    """The patch's sections with the topic of each, or of each of its hunks."""

    def __init__(self, data: bytes, topics: Dict[str, str], rules: List[Rule], nano_prefix: str):
        self.topics = dict(topics)
        self.problems: List[str] = []
        self.whole: List[Tuple[Section, str]] = []
        self.shared: List[Tuple[Section, bytes, List[Tuple[Hunk, str]]]] = []
        self.patch = Patch.parse(data)
        if self.patch.preamble.strip():
            self.problems.append("the patch has text before its first file, which no topic holds")
        for s in self.patch.sections:
            if s.path.startswith(nano_prefix):
                self.whole.append((s, NANO))
                continue
            mine = [r for r in rules if r.fits(s.path)]
            head, hunks = cut(s)
            got = [(h, self._topic(s, h, mine, i)) for i, h in enumerate(hunks, 1)] or [
                (None, self._topic(s, None, mine, 0))]
            names = {t for _, t in got}
            if None in names:
                continue
            if len(names) == 1:
                self.whole.append((s, names.pop()))
            elif "old mode" in s.header:
                self.problems.append("%s changes its mode and has several topics; give it one" % s.path)
            else:
                self.shared.append((s, head, got))
        for r in rules:
            if not r.used:
                self.problems.append("topics.txt:%d: nothing in the patch fits `%s%s`" % (
                    r.line, r.path, " has " + r.text if r.text else ""))
        used = {t for _, t in self.whole} | {t for _, _, g in self.shared for _, t in g}
        for t in topics:
            if t not in used:
                self.problems.append("topic %s holds nothing" % t)

    def _topic(self, s: Section, h: Optional[Hunk], rules: List[Rule], number: int) -> Optional[str]:
        body = h.changed() if h else s.data
        for r in rules:
            if r.text is None or r.text.encode("utf-8") in body:
                r.used = True
                return r.topic
        self.problems.append("%s%s has no topic: add a rule to tools/patch-topics/topics.txt" % (
            s.path, ", piece %d" % number if number else ""))
        return None

    def order(self) -> List[str]:
        return list(self.topics) + [NANO]

    def render(self, topic: str) -> bytes:
        """TOPIC's patch, for a tree that has every topic before it in order()."""
        rank = {t: i for i, t in enumerate(self.order())}
        out = [(s.path, s.data) for s, t in self.whole if t == topic]
        for s, head, got in self.shared:
            if all(t != topic for _, t in got):
                continue
            # The blob ids name the file before and after all topics, not this one.
            body = [re.sub(rb"(?m)^index [^\n]*\n", b"", head)]
            earlier = mine = 0
            for h, t in got:
                if t == topic:
                    # A piece that only adds starts at the line it follows (git's count of 0).
                    old = h.old + earlier
                    body.append(h.at(old, old + mine + (not h.nold) - (not h.nnew)))
                    mine += h.delta
                elif rank[t] < rank[topic]:
                    earlier += h.delta
            out.append((s.path, b"".join(body)))
        out.sort(key=lambda x: x[0].encode("utf-8", "surrogateescape"))
        return b"".join(b for _, b in out)


def load(root: str = ROOT) -> Split:
    data = read_series_dir(os.path.join(root, *PATCH_DIR_REL.split("/")))
    if data is None:
        raise TopicError("no Thimsy patch under %s" % PATCH_DIR_REL)
    with open(RULES, encoding="utf-8") as f:
        topics, rules = parse_rules(f.read())
    return Split(data, topics, rules, Upstream.load(root).prefix)


def main(argv: List[str]) -> int:
    if not argv or argv[0] not in ("list", "check", "export", "show") or len(argv) != (
            1 if argv[0] in ("list", "check") else 2):
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 2
    split = load()
    if split.problems:
        for p in split.problems:
            print(p, file=sys.stderr)
        return 1
    if argv[0] == "check":
        print("every change has one topic: %d topics, %d files, %d of them shared" % (
            len(split.order()), len(split.patch.sections), len(split.shared)))
    elif argv[0] == "list":
        for t in split.order():
            p = Patch.parse(split.render(t))
            lines = [x for s in p.sections if not s.binary for x in s.data.split(b"\n")]
            print("%-16s %5d files %7d added %6d removed  %s" % (
                t, len(p.sections), sum(x[:1] == b"+" and x[:4] != b"+++ " for x in lines),
                sum(x[:1] == b"-" and x[:4] != b"--- " for x in lines),
                split.topics.get(t, "Nano, the home menu: its own folder")))
    elif argv[0] == "show":
        if argv[1] not in split.order():
            raise TopicError("no topic %s" % argv[1])
        sys.stdout.buffer.write(split.render(argv[1]))
    else:
        os.makedirs(argv[1], exist_ok=True)
        if os.listdir(argv[1]):
            raise TopicError("%s is not empty" % argv[1])
        for i, t in enumerate(split.order(), 1):
            with open(os.path.join(argv[1], "%02d-%s.patch" % (i, t)), "wb") as f:
                f.write(split.render(t))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except (TopicError, NanoTreeError) as e:
        print(e, file=sys.stderr)
        sys.exit(1)
