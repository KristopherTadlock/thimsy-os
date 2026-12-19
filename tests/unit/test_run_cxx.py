# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""tests/run.sh cxx's own rules, on a copy of the script with a stand-in build guard and make:
which suites it asks make for and under which guard class, what a refused suite does, and what
the mode says and returns when the guard holds check-unit back (CU-W40-A3-3). Nothing is built.
"""
import os
import shutil
import sys

from tests import util

GUARD = """#!/bin/sh
# Stand-in for linux/tools/build_guard.sh: refuses (3) the targets named in REFUSE.
target=""
while [ $# -gt 0 ]; do
  [ "$1" = --target ] && { shift; target="$1"; }
  shift
done
echo "guard $target" >> "$CXX_LOG"
for t in $REFUSE; do
  [ "$t" = "$target" ] && { echo "build_guard: refused: stand-in" >&2; exit 3; }
done
exit 0
"""

MAKE = """#!/bin/sh
echo "make $*" >> "$CXX_LOG"
exit 0
"""

PKG_CONFIG = """#!/bin/sh
# Stand-in for pkg-config --exists: finds the modules named in HAVE_PKGS.
for m in $HAVE_PKGS; do
  [ "$m" = "$2" ] && exit 0
done
exit 1
"""

# What the mode runs besides the guard, make and pkg-config; flock is left out, so the copy never
# waits for (or takes) the machine's /tmp/thimsy-cxx.lock.
TOOLS = ("bash", "sh", "dirname", "uname", "cksum", "cut", "nice")


class RunCxx(util.TestCase):
    def setUp(self):
        super().setUp()
        if not sys.platform.startswith("linux"):
            self.skipTest("tests/run.sh cxx runs on Linux (elsewhere it starts itself in WSL)")
        self.bin = self.path("bin")
        os.makedirs(self.bin)
        for tool in TOOLS:
            found = shutil.which(tool)
            if not found:
                self.skipTest(f"{tool} isn't on PATH")
            os.symlink(found, os.path.join(self.bin, tool))
        self.write("bin/make", MAKE, mode=0o755)
        self.write("bin/pkg-config", PKG_CONFIG, mode=0o755)
        self.write("root/linux/tools/build_guard.sh", GUARD)
        shutil.copy(os.path.join(util.TESTS, "run.sh"), self.write("root/tests/run.sh", ""))
        self.log = self.path("log")

    def cxx(self, refuse="", github="", pkgs=""):
        proc = util.run([os.path.join(self.bin, "bash"), self.path("root/tests/run.sh"), "cxx"],
                        env={"PATH": self.bin, "HOME": self.path("home"), "CXX_LOG": self.log,
                             "REFUSE": refuse, "GITHUB_ACTIONS": github, "HAVE_PKGS": pkgs})
        with open(self.log, encoding="utf-8") as f:
            return proc, f.read().splitlines()

    def guard_of(self, log, make_args):
        """The guard class asked for just before the make call whose arguments start MAKE_ARGS."""
        calls = [i for i, line in enumerate(log) if line.startswith("make --no-print-directory -j1 " + make_args + " ")]
        self.assertEqual(len(calls), 1, f"{make_args}:\n" + "\n".join(log))
        return log[calls[0] - 1]

    def test_every_suite_runs_under_its_guard_class(self):
        proc, log = self.cxx()
        self.assertOk(proc)
        self.assertEqual(proc.stdout.splitlines()[-1], "tests/run.sh cxx: every suite passed")
        self.assertEqual(self.guard_of(log, "-C nano/test/host check-unit"), "guard check-unit")
        self.assertEqual(self.guard_of(log, "-C linux/src/thimsy-stage check"), "guard thimsy-session")
        self.assertEqual(self.guard_of(log, "-C linux/src/libthimsy-shade check"), "guard thimsy-padd")
        self.assertEqual(self.guard_of(log, "-C linux/src/libthimsy-plane check"), "guard thimsy-padd")
        self.assertEqual(self.guard_of(log, "-C linux/src/libthimsy-plane check-shell"), "guard thimsy-padd")
        self.assertEqual(self.guard_of(log, "-C linux/tools/overlay-z check"), "guard thimsy-padd")
        # Its own memory floor is off: the guard above replaces it.
        self.assertTrue([line for line in log if "linux/tools/overlay-z check" in line
                         and "MEM_FLOOR_KB=0" in line], log)
        # Every component under linux/src with a Makefile that has a check target has its suite.
        src = os.path.join(util.ROOT, "linux", "src")
        for name in sorted(os.listdir(src)):
            makefile = os.path.join(src, name, "Makefile")
            if os.path.isfile(makefile) and "\ncheck:" in util.slurp(makefile, text=True):
                self.guard_of(log, f"-C linux/src/{name} check")

    def test_the_agents_program_builds_only_where_libdbus_is(self):
        proc, log = self.cxx()
        self.assertOk(proc)
        self.assertIn("=== thimsy-btagent-program: skipped: no libdbus-1 development files", proc.stdout)
        self.assertFalse([line for line in log if "linux/src/thimsy-btagent all" in line], log)
        proc, log = self.cxx(pkgs="dbus-1")
        self.assertOk(proc)
        self.assertNotIn("skipped", proc.stdout)
        self.assertEqual(self.guard_of(log, "-C linux/src/thimsy-btagent all"), "guard thimsy-padd")

    def test_a_refused_suite_fails_the_mode(self):
        proc, log = self.cxx(refuse="thimsy-session")
        self.assertFails(proc, "FAILED:", "thimsy-stage(refused)", "thimsy-session(refused)")
        self.assertNotIn("every suite passed", proc.stdout)
        self.assertFalse([line for line in log if "linux/src/thimsy-stage" in line], log)

    def test_check_unit_held_back_runs_the_reduced_set_and_says_so(self):
        proc, log = self.cxx(refuse="check-unit")
        self.assertOk(proc)
        last = proc.stdout.splitlines()[-1]
        self.assertIn("every suite passed, with the reduced unit set", last)
        self.assertIn("check-unit-0 ran in its place", last)
        self.assertEqual(self.guard_of(log, "-C nano/test/host check-unit-0"), "guard check-unit-0")
        self.assertFalse([line for line in log if " check-unit " in line and line.startswith("make")], log)

    def test_check_unit_held_back_fails_under_github_actions(self):
        proc, log = self.cxx(refuse="check-unit", github="true")
        self.assertFails(proc, "FAILED:", "nano-unit(refused)")
        self.assertNotIn("every suite passed", proc.stdout)
        self.assertFalse([line for line in log if line.startswith("make") and " check-unit" in line], log)
        # The rest still ran, so one log shows everything that is wrong.
        self.guard_of(log, "-C linux/src/thimsy-stage check")

    def test_github_actions_runs_the_whole_unit_set(self):
        proc, log = self.cxx(github="true")
        self.assertOk(proc)
        self.assertEqual(proc.stdout.splitlines()[-1], "tests/run.sh cxx: every suite passed")
        self.guard_of(log, "-C nano/test/host check-unit")
