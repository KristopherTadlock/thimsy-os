# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""tests/parallel.py, which tests/run.sh runs the Python tests with under THIMSY_TEST_JOBS: it runs the same
tests as one unittest discover, in several processes, and fails where one would or where a test is lost."""
import os
import re
import sys

from tests import util

PASS = """import os, unittest
class A(unittest.TestCase):
    def test_one(self): pass
    def test_two(self): self.skipTest("not here")
class B(unittest.TestCase):
    @classmethod
    def setUpClass(cls): cls.ready = True
    def test_three(self): self.assertTrue(self.ready)
    def test_four(self): self.assertTrue(self.ready)
    def test_five(self): self.assertTrue(self.ready)
"""


class Parallel(util.TestCase):
    def setUp(self):
        super().setUp()
        self.write("top/sub/__init__.py", "")
        self.write("top/__init__.py", "")
        self.write("top/sub/test_a.py", PASS)
        self.write("top/test_b.py", PASS)

    def run_it(self, *options, jobs="3", need_all=""):
        return util.run([sys.executable, "-I", os.path.join(util.TESTS, "parallel.py"), jobs, self.path("top"),
                         self.tmp, *options], env={"THIMSY_IMAGE": "", "THIMSY_TEST_PART": "", "THIMSY_NEED_ALL": need_all})

    def test_it_runs_every_test_of_every_file(self):
        proc = self.run_it("-v")
        self.assertOk(proc)
        self.assertRegex(proc.stdout, r"ran 10 tests in \d+ s, 3 at once \(skipped=2\)\n.*: OK\n$")
        for name in ("top.sub.test_a.B.test_five", "top.test_b.A.test_one"):
            self.assertIn(name, proc.stdout)
        # -k as unittest has it; the files with no such test are no failure.
        proc = self.run_it("-k", "test_b.B")
        self.assertOk(proc)
        self.assertIn("ran 3 tests", proc.stdout)

    def test_a_failure_an_error_or_a_crash_fails_it(self):
        for name, text in (("a failure", PASS.replace("self.assertTrue(self.ready)", "self.fail('no')", 1)),
                           ("a file that does not load", "import nothing_of_this_name"),
                           ("a class that is not set up", PASS.replace("cls.ready = True", "raise OSError('no')")),
                           ("a crash", PASS.replace("def test_one(self): pass", "def test_one(self): os._exit(0)"))):
            with self.subTest(name):
                self.write("top/test_c.py", text)
                proc = self.run_it()
                self.assertEqual(proc.returncode, 1, proc.stdout)
                self.assertIn("FAILED: ", proc.stdout)
                self.assertIn("test_c.py", proc.stdout.splitlines()[-1])

    def test_a_test_skipped_for_want_of_something_fails_it_where_all_are_to_run(self):
        """THIMSY_NEED_ALL=1: only the reasons of tests/skips.txt pass, each with what it names."""
        proc = self.run_it("-k", "test_a.A", need_all="1")
        self.assertEqual(proc.returncode, 1, proc.stdout)
        self.assertIn("\n  top.sub.test_a.A.test_two: not here\n", proc.stdout)
        self.assertIn("(1 skipped for want of something)", proc.stdout.splitlines()[-1])
        for why, ok in (("no AOSP tree at /x", True), ("slow test (tests/run.sh slow)", True), ("no zstd", False),
                        ("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts", False)):
            self.write("top/sub/test_a.py", PASS.replace("not here", why))
            with self.subTest(why):
                proc = self.run_it("-k", "test_a.A", need_all="1")
                self.assertEqual(proc.returncode, 0 if ok else 1, proc.stdout)
                self.assertIn("ran 2 tests", proc.stdout)

    def test_a_lost_test_fails_it(self):
        # Fewer tests in the file's own process than discover finds.
        self.write("top/test_c.py", PASS + "if 'THIMSY_TEST_OBJECTS' in os.environ and '-p' in __import__('sys').argv: del B\n")
        proc = self.run_it()
        self.assertEqual(proc.returncode, 1, proc.stdout)
        self.assertIn("(ran 12 tests, but the folder has 15)", proc.stdout)

    def test_no_test_at_all_fails_it(self):
        self.assertEqual(self.run_it("-k", "no_such_test").returncode, 1)

    def test_a_split_files_parts_are_the_whole(self):
        """The files SPLIT names run in several processes: each test in one of them."""
        os.rename(self.path("top/test_b.py"), self.path("top/test_nano_units.py"))
        proc = self.run_it("-v")
        self.assertOk(proc)
        self.assertRegex(proc.stdout, r"test_nano_units\.py, part 1 of \d")
        ran = re.findall(r"\((top\.test_nano_units\.\w+\.\w+)\)", proc.stdout)
        self.assertEqual(len(ran), 5)
        self.assertEqual(len(set(ran)), 5)

    def test_split_names_files_there_are(self):
        sys.path.insert(0, util.TESTS)
        try:
            from parallel import SPLIT
        finally:
            sys.path.remove(util.TESTS)
        there = {n for d in ("tests/unit", "tools/nano-tree/tests", "linux/tests") for n in os.listdir(os.path.join(util.ROOT, d))}
        self.assertEqual(set(SPLIT) - there, set())
