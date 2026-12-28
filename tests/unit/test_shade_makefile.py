# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""linux/src/libthimsy-shade/Makefile builds again what an edit or another GRID_BASE_REV changes. The real make, with a
compiler that only writes down what it was asked for."""
import os
import subprocess

from tests import util

SHADE = os.path.join(os.path.realpath(util.ROOT), "linux", "src", "libthimsy-shade")
BORDER_FRAME = {"test/core_test", "test/grid_gl_test", "bench/grid_gl_bench"}
GTEST = {"test/pixel_grid_parity", "test/grid_border_test", "test/border_grid_test", "test/border_steps_test",
         "test/dump_reference", "bench/grid_bench_new"}
PROGRAMS = BORDER_FRAME | GTEST | {"test/android_crop_test"}
COMPILER = """#!/bin/sh
for a; do [ "$last" != -o ] || out=$a; last=$a; done
echo "$out" >>"$COMPILED"
printf '#!/bin/sh\\n' >"$out"
chmod +x "$out"
"""


class ShadeMakefile(util.TestCase):
    def setUp(self):
        super().setUp()
        util.need(self, "make", "prlimit", "git")
        self.compiler = self.write("cc", COMPILER, 0o755)
        self.o = self.path("o")

    def make(self, *args):
        """Runs make; returns it and what it compiled, below O."""
        log = self.write("compiled", "")
        proc = util.run(["make", "-C", SHADE, "O=" + self.o, "CC=" + self.compiler, "CXX=" + self.compiler,
                         "MEM_FLOOR_KB=0", *args], env={"COMPILED": log, "MAKEFLAGS": ""})
        return proc, {os.path.relpath(line, self.o) for line in util.slurp(log, text=True).splitlines()}

    def git(self, *args):
        subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@example.invalid", "-C", self.path("repo"), *args],
                       check=True, capture_output=True, timeout=60)

    def commit(self, text):
        for name in ("PixelGrid.h", "PixelGrid.c"):
            self.write("repo/nano/shade/" + name, text)
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "detector " + text)

    def test_an_edited_test_header_builds_its_programs_again(self):
        programs = sorted(self.o + "/" + p for p in PROGRAMS)
        proc, compiled = self.make(*programs)
        self.assertOk(proc)
        self.assertLessEqual(PROGRAMS, compiled)
        proc, compiled = self.make(*programs)
        self.assertOk(proc)
        self.assertEqual(compiled, set())
        for header, users in ((SHADE + "/tests/border_frame.h", BORDER_FRAME),
                              (SHADE + "/tests/android_stub/android-base/properties.h", {"test/android_crop_test"}),
                              (os.path.realpath(util.ROOT) + "/tests/fixtures/nano_gtest/gtest/gtest.h", GTEST)):
            with self.subTest(header):
                self.assertTrue(os.path.isfile(header))
                proc, compiled = self.make("-W", header, *programs)   # as if it had just been edited
                self.assertOk(proc)
                self.assertEqual(compiled, users)

    def test_bench_grid_takes_the_revision_it_is_given(self):
        os.makedirs(self.path("repo"))
        self.git("init", "-q")
        self.commit("one")
        self.commit("two")

        def bench(rev, text):
            proc, compiled = self.make("REPO=" + self.path("repo"), "GRID_BASE_REV=" + rev, "bench-grid")
            self.assertOk(proc)
            self.assertIn("(detector %s)" % text, proc.stdout)
            self.assertLessEqual({"bench/old/PixelGrid.o", "bench/grid_bench_old"}, compiled)
            for name in ("PixelGrid.h", "PixelGrid.c"):
                self.assertEqual(util.slurp(os.path.join(self.o, "bench", "old", name), text=True), text)
        bench("HEAD~1", "one")
        bench("HEAD", "two")
        self.commit("three")   # the same name, another commit
        bench("HEAD", "three")
        proc, _ = self.make("REPO=" + self.path("repo"), "GRID_BASE_REV=no-such-commit", "bench-grid")
        self.assertFails(proc, "no-such-commit")
        self.assertNotIn("the detector of", proc.stdout)
