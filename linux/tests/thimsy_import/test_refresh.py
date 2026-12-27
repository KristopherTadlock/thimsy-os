"""BUILD-12: a series refreshed to apply at zero fuzz, as Buildroot applies it (-F0 -g0 -p1 -t -N)."""

from __future__ import annotations

import io
import json
import os
import shutil
import sys
import tarfile
import unittest
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _common as c  # noqa: E402
from thimsy_import import refresh  # noqa: E402

HAVE_PATCH = shutil.which("patch") is not None
LINUX = c.LINUX

# A file as the "tarball" has it, and the same file as the patch author had it: line 3
# differs, so a hunk whose context holds line 3 applies only with fuzz.
PRISTINE = b"".join(b"line %d\n" % i for i in range(1, 41))
AUTHORS = PRISTINE.replace(b"line 3\n", b"line three\n")

FUZZY = b"""From: Someone <someone@example.org>
Subject: [PATCH] change line 5 and line 30

---
 a.c | 4 ++--
 1 file changed, 2 insertions(+), 2 deletions(-)

diff --git a/a.c b/a.c
index 1111111..2222222 100644
--- a/a.c
+++ b/a.c
@@ -2,7 +2,7 @@
 line 2
 line three
 line 4
-line 5
+line FIVE
 line 6
 line 7
 line 8
@@ -27,7 +27,7 @@
 line 27
 line 28
 line 29
-line 30
+line THIRTY
 line 31
 line 32
 line 33
diff --git a/b.c b/b.c
new file mode 100644
index 0000000..3333333
--- /dev/null
+++ b/b.c
@@ -0,0 +1,2 @@
+new file
+no newline at the end
\\ No newline at end of file
--
2.43.0
"""

CLEAN = b"""--- linux.orig/a.c\t2026-01-01 00:00:00.000000000 +0000
+++ linux/a.c\t2026-01-01 00:00:00.000000000 +0000
@@ -38,3 +38,3 @@
 line 38
-line 39
+line 39 changed
 line 40
"""


def section(old: bytes, new: bytes, *hunks: bytes) -> bytes:
    return b"--- " + old + b"\n+++ " + new + b"\n" + b"".join(hunks)


SIX = b"@@ -5,3 +5,3 @@\n line 5\n-line 6\n+line SIX\n line 7\n"
# Line 7 changed by an author who had SIX already, and by one who had not.
SEVEN_AFTER_SIX = b"@@ -6,3 +6,3 @@\n line SIX\n-line 7\n+line SEVEN\n line 8\n"
SEVEN_WITHOUT_SIX = b"@@ -6,3 +6,3 @@\n line 6\n-line 7\n+line SEVEN\n line 8\n"


def make_tarball(dirpath: Path, version: str = "1.2.3") -> Path:
    path = dirpath / ("linux-%s.tar.xz" % version)
    with tarfile.open(str(path), "w:xz") as tf:
        for name, data in (("a.c", PRISTINE), ("untouched.c", b"x\n")):
            info = tarfile.TarInfo("linux-%s/%s" % (version, name))
            info.size = len(data)
            tf.addfile(info, io.BytesIO(data))
    return path


class SplitTest(unittest.TestCase):
    def test_round_trip_and_paths(self):
        for data in (FUZZY, CLEAN):
            header, sections = refresh.split(data)
            self.assertEqual(header + b"".join(s.data() for s in sections), data)
        header, sections = refresh.split(FUZZY)
        self.assertTrue(header.startswith(b"From: Someone"))
        self.assertEqual([s.path for s in sections], ["a.c", "b.c"])
        self.assertEqual([len(s.hunks) for s in sections], [2, 1])
        self.assertEqual(sections[1].old, None)
        self.assertEqual(b"".join(sections[1].tail), b"--\n2.43.0\n")
        self.assertEqual(refresh.touched_paths(CLEAN), ["a.c"])

    def test_round_trip_on_the_committed_series(self):
        # Every patch the import wrote splits and joins back to the same bytes.
        root = LINUX / "gpl" / "generated"
        found = 0
        for p in sorted(root.glob("*/linux/patches/*/*.patch")):
            data = p.read_bytes()
            body = data.split(b"\n", 1)[1]
            header, sections = refresh.split(body)
            with self.subTest(patch=p.name):
                self.assertEqual(header + b"".join(s.data() for s in sections), body)
                self.assertTrue(sections)
            found += 1
        self.assertGreater(found, 0)

    def test_names_that_are_no_plain_path_stop(self):
        # Each would be read, written or looked for somewhere else than in the scratch tree.
        for name in (b"a/../x.c", b"a//tmp/x.c", b"a/b/../../../x.c", b"a/C:/x.c", b"a/..\\x.c",
                     b'"a/sp\\303\\251.c"'):
            with self.subTest(name=name), self.assertRaisesRegex(refresh.ImportError_, "not a plain path"):
                refresh.touched_paths(section(name, name, SIX))
        self.assertEqual(refresh.touched_paths(section(b"/dev/null", b"b/d/x..y.c", SIX)), ["d/x..y.c"])

    def test_unified_hunks(self):
        before = b"a\nb\nc\n"
        after = b"a\nB\nc"
        self.assertEqual(refresh.unified_hunks(before, after),
                         [[b"@@ -1,3 +1,3 @@\n", b" a\n", b"-b\n", b"-c\n", b"+B\n",
                           b"+c\n\\ No newline at end of file\n"]])
        self.assertEqual(refresh.unified_hunks(b"", b"x\n"), [[b"@@ -0,0 +1 @@\n", b"+x\n"]])


@unittest.skipUnless(HAVE_PATCH, "GNU patch is not on PATH")
class RefreshTest(unittest.TestCase):
    def test_fuzzy_patch_rewritten_clean_one_kept(self):
        with c.TempDir() as tmp:
            tb = make_tarball(tmp)
            # The fuzzy patch fails Buildroot's -F0 as ROCKNIX ships it.
            p1, p2 = tmp / "0001-fuzzy.patch", tmp / "0002-clean.patch"
            p1.write_bytes(FUZZY)
            p2.write_bytes(CLEAN)
            lines = []
            self.assertEqual(refresh.check_series([p1, p2], tb, say=lines.append), 1)
            self.assertTrue(lines[0].startswith("FAILED"))
            rows = refresh.refresh_series([("0001", FUZZY), ("0002", CLEAN)], tb)
            (new1, paths1), (new2, paths2) = rows
            self.assertEqual(paths1, ["a.c"])
            self.assertEqual((new2, paths2), (CLEAN, []))
            # Header, the sections' own lines and the trailer are kept; only a.c's hunks change.
            h_old, s_old = refresh.split(FUZZY)
            h_new, s_new = refresh.split(new1)
            self.assertEqual(h_new, h_old)
            self.assertEqual([s.preamble for s in s_new], [s.preamble for s in s_old])
            self.assertEqual(s_new[1].data(), s_old[1].data())
            self.assertNotIn(b" line three\n", new1)
            self.assertIn(b"-line 5\n+line FIVE\n", new1)
            self.assertIn(b"-line 30\n+line THIRTY\n", new1)
            p1.write_bytes(new1)
            self.assertEqual(refresh.check_series([p1, p2], tb, say=lines.append), 0)

    def test_a_patch_that_needs_no_fuzz_comes_back_byte_for_byte(self):
        with c.TempDir() as tmp:
            tb = make_tarball(tmp)
            self.assertEqual(refresh.refresh_series([("x", CLEAN)], tb), [(CLEAN, [])])

    def check(self, tmp, *patches):
        """check_series over (name, data) patches: (number failed, output lines)."""
        files = []
        for i, (name, data) in enumerate(patches):
            files.append(tmp / str(i) / name)
            files[-1].parent.mkdir()
            files[-1].write_bytes(data)
        lines = []
        return refresh.check_series(files, make_tarball(tmp), say=lines.append), lines

    def test_two_sections_for_one_file(self):
        # A patch file of several mails (0010-msm-resource-cleanup.patch has five sections for
        # dpu_encoder.c). patch's dry run reads every section against the unpatched file.
        depends = section(b"a/a.c", b"b/a.c", SIX) + section(b"a/a.c", b"b/a.c", SEVEN_AFTER_SIX)
        with c.TempDir() as tmp:
            self.assertEqual(self.check(tmp, ("1.patch", depends))[0], 0)
            self.assertEqual(refresh.refresh_series([("1", depends)], tmp / "linux-1.2.3.tar.xz"), [(depends, [])])
        # Buildroot stops at this one, though its dry run passes; with fuzz it applies.
        drifted = section(b"a/a.c", b"b/a.c", SIX) + section(b"a/a.c", b"b/a.c", SEVEN_WITHOUT_SIX)
        with c.TempDir() as tmp:
            failed, lines = self.check(tmp, ("1.patch", drifted), ("2.patch", CLEAN))
            self.assertEqual(failed, 1, lines)
            self.assertTrue(lines[0].startswith("FAILED"))
            self.assertTrue(lines[-1].startswith("ok"))
            (new, paths), = refresh.refresh_series([("1", drifted)], tmp / "linux-1.2.3.tar.xz")
            self.assertEqual(paths, ["a.c"])
            self.assertIn(b"-line 7\n+line SEVEN\n", new)
        with c.TempDir() as tmp:
            self.assertEqual(self.check(tmp, ("1.patch", new), ("2.patch", CLEAN))[0], 0)

    def test_a_patch_that_changes_the_file_it_creates(self):
        data = (section(b"/dev/null", b"b/b.c", b"@@ -0,0 +1,2 @@\n+one\n+two\n")
                + section(b"a/b.c", b"b/b.c", b"@@ -1,2 +1,2 @@\n one\n-two\n+TWO\n"))
        with c.TempDir() as tmp:
            self.assertEqual(self.check(tmp, ("1.patch", data))[0], 0)

    def test_a_patch_with_a_rename(self):
        # GNU patch does the rename, in Buildroot too. The file has no --- line to name it.
        rename = b"diff --git a/a.c b/z.c\nsimilarity index 100%\nrename from a.c\nrename to z.c\n"
        with c.TempDir() as tmp:
            moved = section(b"a/z.c", b"b/z.c", SIX)
            failed, lines = self.check(tmp, ("1.patch", rename), ("2.patch", moved))
            self.assertEqual(failed, 0, lines)
            tb = tmp / "linux-1.2.3.tar.xz"
            self.assertEqual(refresh.refresh_series([("1", rename)], tb), [(rename, [])])
        # A file the kernel does not have: it applies in no way, and the refresh cannot rewrite it.
        gone = rename.replace(b"a.c", b"gone.c")
        with c.TempDir() as tmp:
            failed, lines = self.check(tmp, ("1.patch", gone))
            self.assertEqual(failed, 1, lines)
            with self.assertRaisesRegex(refresh.ImportError_, "^1: a git binary, rename or copy patch"):
                refresh.refresh_series([("1", gone)], tmp / "linux-1.2.3.tar.xz")

    def test_a_renames_names_are_plain_paths_too(self):
        with self.assertRaisesRegex(refresh.ImportError_, "not a plain path"):
            refresh.touched_paths(b"diff --git a/a.c b/z.c\nrename from ../a.c\nrename to z.c\n")

    def test_two_patches_of_one_name_in_two_folders(self):
        with c.TempDir() as tmp:
            failed, lines = self.check(tmp, ("1.patch", CLEAN), ("1.patch", section(b"a/a.c", b"b/a.c", SIX)))
            self.assertEqual(failed, 1, lines)
            self.assertIn("same file name", lines[-1])

    def test_a_patch_that_does_not_apply_even_with_fuzz_stops(self):
        bad = CLEAN.replace(b"line 38\n-line 39\n+line 39 changed\n line 40\n",
                            b"line 98\n-line 99\n+line 99 changed\n line 100\n").replace(b"@@ -38,3 +38,3 @@",
                                                                                          b"@@ -98,3 +98,3 @@")
        with c.TempDir() as tmp:
            tb = make_tarball(tmp)
            with self.assertRaises(refresh.ImportError_):
                refresh.refresh_series([("bad", bad)], tb)


class BuildrootTest(unittest.TestCase):
    def test_the_rules_are_the_pinned_buildroots(self):
        # On a Buildroot update: read support/scripts/apply-patches.sh again (its options and
        # what it refuses), correct refresh.py if it changed, then its BUILDROOT.
        text = (LINUX / "build.sh").read_text(encoding="utf-8")
        self.assertIn('\nBR_VERSION="%s"\n' % refresh.BUILDROOT, text)

    @unittest.skipUnless(os.environ.get("THIMSY_BUILDROOT"), "THIMSY_BUILDROOT is not set")
    def test_buildroots_script_says_so(self):
        text = (Path(os.environ["THIMSY_BUILDROOT"]) / "support" / "scripts" / "apply-patches.sh").read_text(
            encoding="utf-8")
        line, = [l for l in text.splitlines() if "-F0" in l]
        for flag in refresh.APPLY_F0:
            self.assertIn(flag, line.split())
        self.assertIn("duplicate filename", text)
        self.assertNotIn("rename", text)


class ImportGuardTest(unittest.TestCase):
    def test_a_refreshed_family_needs_the_tarball(self):
        # Re-importing a family whose committed series was refreshed, without the tarball,
        # would quietly write ROCKNIX's fuzzy patches back.
        with c.TempDir() as tmp:
            self.assertEqual(c.run(tmp, "RK3566")[0], 0)
            rj = tmp / "generated" / "rk3566" / "rocknix.json"
            doc = json.loads(rj.read_text(encoding="utf-8"))
            doc["linux"]["refreshed"] = {"on": "linux-7.3.5", "patches": {"04-device/x.patch": ["a.c"]}}
            rj.write_text(json.dumps(doc), encoding="utf-8")
            code, _o, err = c.run(tmp, "RK3566")
            self.assertEqual(code, 2)
            self.assertIn("--kernel-tarball", err)

    def test_tarball_name_and_hash_are_checked(self):
        with c.TempDir() as tmp:
            tb = make_tarball(tmp, "9.9.9")
            code, _o, err = c.run(tmp / "out", "RK3566", None, "--kernel-tarball", str(tb))
            self.assertEqual(code, 2)
            self.assertIn("is not linux-", err)


if __name__ == "__main__":
    unittest.main()
