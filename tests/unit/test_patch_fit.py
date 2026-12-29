"""tools/patch-topics/fit.py: which pieces of the patch fit another branch of the sources, by topic."""
from __future__ import annotations

import os
import subprocess
import sys
import tempfile
import unittest

from tests import util

TOOL = os.path.join(util.ROOT, "tools", "patch-topics")
if TOOL not in sys.path:
    sys.path.insert(0, TOOL)

import fit  # noqa: E402
import patch_topics as pt  # noqa: E402

RULES = "topic one  the first\ntopic two  the second\ntwo a/b/shared.txt has second\none *shared.txt\none a/b/*\ntwo c/*\n"


def git(cwd, *args):
    r = subprocess.run(["git", "-c", "core.autocrlf=false", "-c", "user.name=t", "-c", "user.email=t@example.com",
                        "-c", "commit.gpgsign=false", *args], cwd=cwd, capture_output=True)
    if r.returncode:
        raise AssertionError(r.stderr.decode("utf-8", "replace"))
    return r.stdout


def write(root, files):
    for path, text in files.items():
        full = os.path.join(root, *path.split("/"))
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "wb") as f:
            f.write(text.encode())


LINES = ["line %d" % i for i in range(1, 41)]


def text(**changes):
    return "\n".join(changes.get("l%d" % i, x) for i, x in enumerate(LINES, 1)) + "\n"


class Fit(util.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = tmp.name
        # The patch: three files changed, one added, one removed.
        old = os.path.join(self.dir, "old")
        write(old, {"a/b/shared.txt": text(), "a/b/own.txt": text(), "c/x.txt": text(), "c/gone.txt": "x\n"})
        git(old, "init", "-q")
        git(old, "add", "-A")
        write(old, {"a/b/shared.txt": text(l5="first", l30="second"), "a/b/own.txt": text(l3="ours"),
                    "c/x.txt": text(l9="ours"), "c/new.txt": "new\n"})
        os.remove(os.path.join(old, "c", "gone.txt"))
        git(old, "add", "-N", "c/new.txt")
        topics, rules = pt.parse_rules(RULES)
        self.split = pt.Split(git(old, "diff", "--no-ext-diff"), topics, rules, "nano/")
        self.assertEqual(self.split.problems, [])

    def upstream(self, name, files):
        root = os.path.join(self.dir, name)
        write(root, files)
        git(root, "init", "-q", "-b", "next")
        git(root, "config", "uploadpack.allowFilter", "true")
        git(root, "config", "uploadpack.allowAnySHA1InWant", "true")
        git(root, "add", "-A")
        git(root, "commit", "-q", "-m", "x")
        return "file://" + root.replace(os.sep, "/").replace("//", "/")

    def fit(self, ab, c):
        ups = {"a/b": (self.upstream("ab", ab), "next"), "c": (self.upstream("c", c), "next")}
        commits, results = fit.run(self.split, ups, os.path.join(self.dir, "cache"))
        self.assertEqual(sorted(commits), ["a/b", "c"])
        return {f.path: r for f, r in results}, fit.table(self.split, results)

    def test_the_same_source_fits(self):
        got, rows = self.fit({"shared.txt": text(), "own.txt": text()}, {"x.txt": text(), "gone.txt": "x\n"})
        self.assertEqual({r[0] for r in got.values()}, {"fits"})
        self.assertEqual(rows, [("one", 0, 2, 0), ("two", 0, 3, 0)])

    def test_each_piece_counts_for_its_topic(self):
        # The second topic's lines of the shared file changed, one file moved away, a name of ours is taken.
        got, rows = self.fit({"shared.txt": text(l30="theirs"), "other.txt": "x\n"},
                             {"x.txt": "above\n" + text(), "gone.txt": "x\n", "new.txt": "theirs\n"})
        self.assertEqual(got["a/b/shared.txt"], ("work", ["two"]))
        self.assertEqual(got["a/b/own.txt"], ("not there", ["one"]))
        self.assertEqual(got["c/x.txt"], ("fits", []))      # moved down by a line, and still found
        self.assertEqual(got["c/new.txt"], ("already there", ["two"]))
        self.assertEqual(rows, [("one", 0, 1, 1), ("two", 1, 3, 1)])

    def test_the_list_of_sources(self):
        ups = fit.parse_upstreams("p/q  https://x/y  # a note\nd https://x/d  v1=w1 v2=w2\n", "v2")
        self.assertEqual(ups, {"p/q": ("https://x/y", "v2"), "d": ("https://x/d", "w2")})
        for bad in ("p\n", "p u\np u\n", "p u v1\n"):
            with self.assertRaises(pt.TopicError):
                fit.parse_upstreams(bad, "v")

    def test_every_project_of_the_patch_has_a_source(self):
        with open(fit.UPSTREAMS, encoding="utf-8") as f:
            ups = fit.parse_upstreams(f.read(), "lineage-21.0")
        paths = {f.path for f in fit.files_of(pt.load())}
        self.assertEqual({p for p in paths if not any(p.startswith(u + "/") for u in ups)}, set())
        self.assertEqual({u for u in ups if not any(p.startswith(u + "/") for p in paths)}, set())


if __name__ == "__main__":
    unittest.main()
