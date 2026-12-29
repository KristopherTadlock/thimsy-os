"""The Thimsy patch by topic (tools/patch-topics): every change outside Nano has one topic, and the topics
applied one after another give what the whole patch gives (docs/lineage-base.md)."""
from __future__ import annotations

import os
import re
import subprocess
import sys
import tempfile
import unittest

from tests import util

TOOL = os.path.join(util.ROOT, "tools", "patch-topics")
if TOOL not in sys.path:
    sys.path.insert(0, TOOL)

import patch_topics as pt  # noqa: E402


def git(cwd, *args, stdin=None):
    r = subprocess.run(["git", "-c", "core.autocrlf=false", *args], cwd=cwd, input=stdin, capture_output=True)
    if r.returncode:
        raise AssertionError("git %s: %s" % (args[0], r.stderr.decode("utf-8", "replace")[:600]))
    return r.stdout


def before_image(section):
    """A file the section applies to: its own old lines where they were, and a line of its own elsewhere."""
    lines = {}
    _, hunks = pt.cut(section)
    for h in hunks:
        n = h.old
        for x in h.rest.split(b"\n")[1:]:
            if x[:1] in (b" ", b"-"):
                lines[n] = x[1:]
                n += 1
    last = max(lines, default=0) + 5
    return b"".join(lines.get(i, b"other line %d" % i) + b"\n" for i in range(1, last + 1))


def apply_all(files, patches):
    """{path: bytes} after git applies PATCHES, one after another, to FILES."""
    with tempfile.TemporaryDirectory() as d:
        git(d, "init", "-q")
        for p, data in files.items():
            full = os.path.join(d, *p.split("/"))
            os.makedirs(os.path.dirname(full), exist_ok=True)
            with open(full, "wb") as f:
                f.write(data)
        for data in patches:
            if data:
                git(d, "apply", "--whitespace=nowarn", "-", stdin=data)
        out = {}
        for p in files:
            with open(os.path.join(d, *p.split("/")), "rb") as f:
                out[p] = f.read()
        return out


def split_of(patch, rules):
    topics, parsed = pt.parse_rules(rules)
    return pt.Split(patch, topics, parsed, "nano/")


def diff(old, new, context=3):
    with tempfile.TemporaryDirectory() as d:
        git(d, "init", "-q")
        with open(os.path.join(d, "f"), "wb") as f:
            f.write(old)
        git(d, "add", "f")
        with open(os.path.join(d, "f"), "wb") as f:
            f.write(new)
        return git(d, "diff", "--no-color", "--no-ext-diff", "-U%d" % context)


class ThePatch(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.split = pt.load()

    def test_every_change_has_one_topic(self):
        self.assertEqual(self.split.problems, [], "tools/patch-topics/topics.txt does not fit the patch")

    def test_nothing_is_lost_or_doubled(self):
        whole = [s.path for s, _ in self.split.whole]
        shared = [s.path for s, _, _ in self.split.shared]
        self.assertEqual(sorted(whole + shared), sorted(s.path for s in self.split.patch.sections))
        rendered = {}
        for t in self.split.order():
            for s in pt.Patch.parse(self.split.render(t)).sections:
                rendered.setdefault(s.path, []).append(s.data)
        by_path = {s.path: s.data for s in self.split.patch.sections}
        for p in whole:
            self.assertEqual(rendered[p], [by_path[p]], p)
        for s, _, got in self.split.shared:
            pieces = sum(len(pt.cut(x)[1]) for d in rendered[s.path] for x in pt.Patch.parse(d).sections)
            self.assertEqual(pieces, len(got), s.path)

    def test_the_topics_in_order_give_the_whole_patch(self):
        # A file of one topic is that topic's section unchanged (above), so only the shared files can differ.
        shared = {s.path: s for s, _, _ in self.split.shared}
        self.assertTrue(shared)
        files = {p: before_image(s) for p, s in shared.items()}
        want = apply_all(files, [b"".join(s.data for s in shared.values())])
        steps = []
        for t in self.split.order()[:-1]:
            steps.append(b"".join(s.data for s in pt.Patch.parse(self.split.render(t)).sections
                                  if s.path in shared))
        got = apply_all(files, steps)
        for p in shared:
            self.assertNotEqual(want[p], files[p], p)
            self.assertEqual(got[p], want[p], p)


class Rules(util.TestCase):
    OLD = b"".join(b"line %d\n" % i for i in range(1, 61))

    def test_pieces_go_to_their_topics_whatever_the_order(self):
        new = self.OLD.replace(b"line 5\n", b"red one\nred two\n").replace(b"line 30\n", b"").replace(
            b"line 50\n", b"line 50\nred three\nred four\n").replace(b"line 58\n", b"line 58 blue\n")
        for context in (0, 1, 3):
            patch = diff(self.OLD, new, context)
            for names in ("red blue", "blue red"):
                rules = "".join("topic %s x\n" % n for n in names.split()) + "red f has red\nblue f\n"
                split = split_of(patch, rules)
                self.assertEqual(split.problems, [])
                steps = [split.render(t) for t in split.order()]
                self.assertTrue(steps[0] and steps[1])
                with self.subTest(context=context, names=names):
                    with tempfile.TemporaryDirectory() as d:
                        git(d, "init", "-q")
                        with open(os.path.join(d, "f"), "wb") as f:
                            f.write(self.OLD)
                        for s in steps[:2]:
                            git(d, "apply", "--unidiff-zero", "-", stdin=s)
                        with open(os.path.join(d, "f"), "rb") as f:
                            self.assertEqual(f.read(), new)

    def test_a_change_without_a_topic_is_named(self):
        patch = diff(self.OLD, self.OLD.replace(b"line 5\n", b"red\n").replace(b"line 40\n", b"blue\n"))
        self.assertRegex("\n".join(split_of(patch, "topic red x\nred f has red\n").problems),
                         r"^f, piece 2 has no topic")
        self.assertRegex("\n".join(split_of(patch, "topic red x\nred g\n").problems), r"f, piece 1 has no topic")

    def test_a_rule_nothing_fits_is_named(self):
        patch = diff(self.OLD, self.OLD.replace(b"line 5\n", b"red\n"))
        got = split_of(patch, "topic red x\ntopic old x\nred f\nold f has gone\n").problems
        self.assertEqual(len(got), 2)
        self.assertIn("nothing in the patch fits `f has gone`", got[0])
        self.assertIn("topic old holds nothing", got[1])

    def test_a_rules_file_with_a_mistake_is_refused(self):
        for bad in ("red f\n", "topic red\n", "topic red x\ntopic red y\n", "topic red x\nred f with red\n",
                    "topic red x\nred\n", "topic nano x\n"):
            with self.subTest(bad=bad), self.assertRaises(pt.TopicError):
                pt.parse_rules(bad)

    def test_the_document_names_every_topic(self):
        with open(os.path.join(util.ROOT, "docs", "lineage-base.md"), encoding="utf-8") as f:
            doc = f.read()
        with open(pt.RULES, encoding="utf-8") as f:
            topics, _ = pt.parse_rules(f.read())
        missing = [t for t in list(topics) + [pt.NANO] if not re.search(r"`%s`" % re.escape(t), doc)]
        self.assertEqual(missing, [], "docs/lineage-base.md, \"The patch, by topic\"")


if __name__ == "__main__":
    unittest.main()
