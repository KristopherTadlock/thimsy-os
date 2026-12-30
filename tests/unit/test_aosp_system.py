# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""scripts/aosp/system.sh up to the compile, run for real on a small git repository in place of GammaOS's, with a
stand-in for the build tool: which folders it refuses, that one run at a time uses the tree, and when a stopped
compile can be resumed (THIMSY_AOSP_NINJA_ONLY=1). Nothing is fetched or compiled."""
import os
import re
import shutil
import subprocess
import sys
import time
import unittest

from tests import util

BASH = util.find_bash()
SCRIPT = os.path.join(util.SCRIPTS, "aosp", "system.sh")
PLAN = "out/combined-lineage_arm64_bgN.ninja"
STAMP = "out/.thimsy-build-started"
PLAN_MARK = ".thimsy-plan.sha256"
NO_PLAN = "the last build's plan isn't from the tree as it is now"
RESUMES = "running ninja on the existing build plan"

# lineage_build_unified/buildbot_unified.sh: the analysis (which writes the plan, newer than the start), then what
# BUILD says of the compile.
BUILDBOT = """#!/bin/bash
echo "buildbot $BUILD" >>"$RAN"
[ "$BUILD" = no-analysis ] || { sleep 1.1; mkdir -p out/soong; echo plan >out/combined-lineage_arm64_bgN.ninja; }
case $BUILD in
  killed|no-analysis) kill -9 $PPID ;;
  waits) while [ ! -e "$RAN.go" ]; do sleep 0.1; done ;;
esac
exit 7
"""
# rust/nano-ffi.sh: the library is what RUST says.
RUST = """#!/bin/bash
[ "$1" = aarch64-linux-android ] && [ -n "$RUST" ] || exit 3
mkdir -p "$2" && printf '%s\\n' "$RUST" >"$2/libnano_ffi.a"
"""
# rust/build.sh: the one for the PC says so.
RUST_PC = """#!/bin/bash
[ "$1" = x86_64-unknown-linux-gnu ] && [ "$3" = libnano_ffi_host.a ] || exit 4
printf '%s for the PC\\n' "$RUST" >"$2/$3"
"""
LIB = "frameworks/base/cmds/gammaos-nano/prebuilt/libnano_ffi.a"
PATCH = """diff --git a/a.txt b/a.txt
--- a/a.txt
+++ b/a.txt
@@ -1 +1 @@
-a
+%s
"""


@unittest.skipUnless(BASH and shutil.which("git"), "needs bash and git")
class System(util.TestCase):
    def setUp(self):
        super().setUp()
        self.write("upstream/a.txt", "a\n")
        self.write("upstream/lineage_build_unified/buildbot_unified.sh", BUILDBOT, 0o755)
        up = self.path("upstream")
        self.git(up, "init", "-q")
        self.git(up, "config", "core.autocrlf", "false")
        self.git(up, "config", "uploadpack.allowAnySHA1InWant", "true")
        self.git(up, "add", "-A")
        self.git(up, "commit", "-q", "-m", "base")
        base = self.git(up, "rev-parse", "HEAD").strip()
        text = util.slurp(SCRIPT, text=True)
        text, n = re.subn(r"(?m)^BASE=[0-9a-f]{40}$", "BASE=" + base, text)
        text, m = re.subn(r"(?m)^REPO=\S+$", "REPO=" + self.sh("upstream"), text)
        self.assertEqual((n, m), (1, 1))
        if os.name == "nt":   # its disk is what the script refuses: the other cases can still run there
            text = text.replace("/.THIMSY-CASE-PROBE", "/.thimsy-other-probe")
        self.write("repo/scripts/aosp/system.sh", text)
        shutil.copy(os.path.join(util.SCRIPTS, "aosp", "sync_patch.py"), self.path("repo/scripts/aosp"))
        self.write("repo/tools/nano-tree/patch_series.sh",
                   util.slurp(os.path.join(util.ROOT, "tools", "nano-tree", "patch_series.sh")))
        shutil.copytree(os.path.join(util.ROOT, "tools", "nano-tree", "nanotree"),
                        self.path("repo/tools/nano-tree/nanotree"), ignore=shutil.ignore_patterns("__pycache__"))
        self.patch("one")
        self.write("repo/rust/nano-ffi.sh", RUST)
        self.write("repo/rust/build.sh", RUST_PC)
        for name in util.android_rust_files():
            if name not in ("nano-ffi.sh", "build.sh"):
                self.write("repo/rust/" + name, "")
        self.rust = "library one"
        self.write("bin/git-lfs", "#!/bin/sh\nexit 0\n", 0o755)
        self.write("bin/id", "#!/bin/sh\necho 1000\n", 0o755)   # root in the build's container
        if os.name == "nt":
            self.write("bin/python3", '#!/bin/sh\nexec "%s" "$@"\n' % sys.executable.replace(os.sep, "/"), 0o755)
            self.write("bin/flock", "#!/bin/sh\nexit 0\n", 0o755)

    def git(self, repo, *args):
        return subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@example.invalid", "-C", repo, *args],
                              check=True, capture_output=True, text=True).stdout

    def sh(self, *parts):
        return self.path(*parts).replace(os.sep, "/")

    def patch(self, word):
        self.write("repo/patches/thimsy/0001-thimsy.patch", PATCH % word)

    def env(self, build, ninja_only):
        return {"PATH": self.path("bin") + os.pathsep + os.environ["PATH"], "RAN": self.sh("ran"), "BUILD": build,
                "RUST": self.rust,
                "THIMSY_AOSP_NINJA_ONLY": "1" if ninja_only else "", "THIMSY_AOSP_JOBS": ""}

    def cmd(self, tree):
        return [BASH, self.sh("repo/scripts/aosp/system.sh"), self.sh(tree), self.sh("export")]

    def system(self, build="fails", ninja_only=False, tree="tree"):
        return util.run(self.cmd(tree), env=self.env(build, ninja_only))

    def ran(self):
        return util.slurp(self.path("ran"), text=True).splitlines() if os.path.exists(self.path("ran")) else []

    def test_a_folder_with_other_files_is_refused_and_untouched(self):
        self.write("tree/a.txt", "mine\n")
        self.write("tree/project/notes.txt", "mine too\n")
        before = util.manifest(self.path("tree"))
        self.assertFails(self.system(), "isn't empty", "nothing was changed")
        self.assertEqual(util.manifest(self.path("tree")), before)
        self.assertEqual(self.ran(), [])

    def test_a_new_or_empty_folder_is_fetched_into(self):
        os.makedirs(self.path("disk/lost+found"))   # a disk of its own
        os.makedirs(self.path("empty"))
        for tree in ("new", "empty", "disk"):
            with self.subTest(tree):
                self.assertFails(self.system(tree=tree), "the build failed (exit 7)")
                self.assertEqual(util.slurp(self.path(tree, "a.txt")), b"one\n")

    def test_an_existing_checkout_is_used(self):
        """A clone at another commit, with a change in it, as the README says: reset to the base with the patch."""
        self.git(self.tmp, "clone", "-q", "-c", "core.autocrlf=false", self.path("upstream"), self.path("tree"))
        self.write("tree/a.txt", "later\n")
        self.git(self.path("tree"), "commit", "-q", "-a", "-m", "later")
        self.write("tree/a.txt", "by hand\n")
        self.assertFails(self.system(), "the build failed (exit 7)")
        self.assertEqual(util.slurp(self.path("tree/a.txt")), b"one\n")

    def test_a_fetch_that_was_cut_short_goes_on(self):
        self.git(self.tmp, "init", "-q", self.path("tree"))
        self.git(self.path("tree"), "remote", "add", "origin", self.sh("upstream"))
        self.assertFails(self.system(), "the build failed (exit 7)")

    def test_nanos_rust_is_put_into_the_tree(self):
        """The library that Nano's Android.bp names, from this checkout; the sync, which removes what is not in the
        patch, leaves it, and one that is the same keeps its time (else Nano would be linked again every time)."""
        self.assertFails(self.system(), "the build failed (exit 7)")
        lib = self.path("tree", LIB)
        self.assertEqual(util.slurp(lib), b"library one\n")
        pc = lib.replace("libnano_ffi.a", "libnano_ffi_host.a")
        self.assertEqual(util.slurp(pc), b"library one for the PC\n")
        os.utime(lib, (1000, 1000))
        os.utime(pc, (1000, 1000))
        proc = self.system()
        self.assertIn("wrote 0 file(s), removed 0", proc.stdout)
        self.assertEqual([os.stat(lib).st_mtime, os.stat(pc).st_mtime], [1000, 1000])
        self.rust = "library two"
        self.assertIn("wrote 0 file(s), removed 0", self.system().stdout)
        self.assertEqual(util.slurp(lib), b"library two\n")
        self.assertEqual(util.slurp(pc), b"library two for the PC\n")
        # Rust that does not compile stops the build before Android's.
        ran = self.ran()
        self.rust = ""
        self.assertEqual(self.system().returncode, 3)
        self.assertEqual(self.ran(), ran)

    def test_a_killed_compile_resumes_when_its_analysis_had_finished(self):
        """The PC restarts while ninja runs: the script never came to write PLAN_MARK."""
        self.assertNotEqual(self.system("killed").returncode, 0)
        self.assertTrue(os.path.exists(self.path("tree", PLAN)))
        self.assertFalse(os.path.exists(self.path("tree", PLAN_MARK)))
        for name in ("out/soong/build.lineage_arm64_bgN.ninja", "out/soong/ninja.environment"):
            self.write("tree/" + name, "x")
        for _again in range(2):   # and once more when the resumed one stops too
            proc = self.system(ninja_only=True)
            self.assertIn(RESUMES, proc.stdout)
            self.assertNotIn(NO_PLAN, proc.stderr)
        self.assertEqual(self.ran(), ["buildbot killed"])

    def test_a_compile_that_failed_resumes_as_before(self):
        self.assertFails(self.system("fails"), "the build failed (exit 7)")
        self.assertNotIn(NO_PLAN, self.system(ninja_only=True).stderr)

    def test_no_resume_without_a_finished_analysis_of_this_tree(self):
        def killed(what):
            util.rmtree(self.path("tree"))
            self.patch("one")
            self.system(what)
        killed("no-analysis")
        self.assertFails(self.system(ninja_only=True), NO_PLAN)
        # An older plan is not this start's.
        killed("killed")
        old = time.time() - 1000
        os.utime(self.path("tree", PLAN), (old, old))
        self.assertFails(self.system(ninja_only=True), NO_PLAN)
        # An edit in the tree, which the sync undoes.
        killed("killed")
        self.write("tree/a.txt", "by hand\n")
        self.assertFails(self.system(ninja_only=True), NO_PLAN)
        # Another patch; nor does going back to the first one bring its plan back.
        killed("killed")
        self.patch("two")
        self.assertFails(self.system(ninja_only=True), NO_PLAN)
        self.patch("one")
        self.assertFails(self.system(ninja_only=True), NO_PLAN)
        self.assertFails(self.system(ninja_only=True), NO_PLAN)

    @unittest.skipUnless(sys.platform.startswith("linux") and shutil.which("flock"), "needs Linux and flock")
    def test_a_second_run_stops_and_changes_nothing(self):
        env = dict(os.environ, **self.env("waits", False))
        with open(self.path("first.log"), "w") as log:
            first = subprocess.Popen(self.cmd("tree"), env=env, stdout=log, stderr=log)
        try:
            end = time.time() + 60
            while not self.ran() and first.poll() is None and time.time() < end:
                time.sleep(0.05)
            self.assertEqual(self.ran(), ["buildbot waits"], util.slurp(self.path("first.log"), text=True))
            self.patch("two")
            self.assertFails(self.system(), "another compile is using")
            self.assertEqual(util.slurp(self.path("tree/a.txt")), b"one\n")
        finally:
            self.write("ran.go", "")
            first.wait(60)
        self.assertIn("the build failed (exit 7)", util.slurp(self.path("first.log"), text=True))
        # Once it has ended the next one runs.
        self.assertFails(self.system(), "the build failed (exit 7)")
        self.assertEqual(util.slurp(self.path("tree/a.txt")), b"two\n")
