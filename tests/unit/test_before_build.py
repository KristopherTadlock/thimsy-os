# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""A test that fails stops an image's build before it makes anything: tests/before_build.sh, and the build scripts
that start with it, each run for real in a clone up to there, with a stand-in for the tests themselves
(tests/run.sh image-*) and for Docker. No image is built and nothing is downloaded."""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

from tests import util

# Says which image's tests it was asked for, and fails those named in FAIL.
RUN = """#!/usr/bin/env bash
echo "$1" >>"$RAN"
echo "jobs $THIMSY_TEST_JOBS $THIMSY_CXX_JOBS lock ${THIMSY_GUARD_LOCK:-}" >>"$RAN.env"
[ -z "${EDIT:-}" ] || echo changed >>"$EDIT"
case " ${FAIL:-} " in *" $1 "*) echo "tests/run.sh $1: FAILED: a stand-in" >&2; exit 1 ;; esac
"""
# Docker: compose run's command, run here; anything else (the Linux build's container) is only written down.
DOCKER = """#!/usr/bin/env bash
echo "$*" >>"$DOCKERED"
[ "$1 ${2:-}" = "compose run" ] || exit 9
shift 2
while [ "$1" != build ]; do case "$1" in -e) shift; export "${1?}" 2>/dev/null || true ;; esac; shift; done
shift
exec "$@"
"""
STAND_IN = "#!/usr/bin/env bash\necho \"$(basename \"$0\") $*\" >>\"$DOCKERED\"\nexit 9\n"


@unittest.skipUnless(sys.platform.startswith("linux") and shutil.which("git") and shutil.which("flock"), "needs Linux, git and flock")
class Builds(util.TestCase):
    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.scratch = tempfile.mkdtemp(prefix="thimsy-builds-")
        os.chmod(cls.scratch, 0o755)   # for nobody, as whom root runs the Linux image's tests
        cls.addClassCleanup(util.rmtree, cls.scratch)
        cls.repo = os.path.join(cls.scratch, "repo")
        git = ["git", "-c", "safe.directory=*", "-C", util.ROOT]
        if subprocess.run([*git, "rev-parse", "HEAD"], capture_output=True).returncode:
            raise unittest.SkipTest("needs a git checkout")
        subprocess.run(["git", "-c", "safe.directory=*", "clone", "-q", "--shared", util.ROOT, cls.repo], check=True, capture_output=True)
        # The files as they are, committed or not.
        for name in subprocess.run([*git, "ls-files", "-z", "-m", "-o", "--exclude-standard"], check=True,
                                   capture_output=True, text=True).stdout.split("\0"):
            if name and os.path.isfile(os.path.join(util.ROOT, name)):
                os.makedirs(os.path.dirname(os.path.join(cls.repo, name)), exist_ok=True)
                shutil.copy(os.path.join(util.ROOT, name), os.path.join(cls.repo, name))
        cls.replace("tests/run.sh", RUN)
        # Compiling the system: hours, and the export that build_144.sh then finds in out/aosp.
        cls.replace("scripts/aosp/system.sh", 'echo compiled >>"$RAN"\n' + cls.EXPORT)
        cls.commit()
        cls.first = cls.git("rev-parse", "HEAD").strip()

    def setUp(self):
        super().setUp()
        os.chmod(self.tmp, 0o755)
        self.git("reset", "-q", "--hard", self.first)
        self.git("clean", "-q", "-f", "-d", "-x")
        for name in ("curl", "sudo", "wget"):
            self.write("bin/" + name, STAND_IN, 0o755)
        self.write("bin/docker", DOCKER, 0o755)
        self.write("version", "Linux version 6.8\n")
        self.write("meminfo", "MemAvailable: 20000000 kB\n")
        self.write("loadavg", "0.1 0.1 0.1 1/1 1\n")

    EXPORT = ('. tools/nano-tree/patch_series.sh\nmkdir -p out/aosp/bin\n'
              'touch out/aosp/system.img out/aosp/bin/nano-bootlogo out/aosp/thimsy.svg out/aosp/Roboto-Regular.ttf\n'
              'echo "patch $(thimsy_patch_sha "$PWD")" >out/aosp/manifest.txt\n')

    @classmethod
    def replace(cls, name, text):
        os.makedirs(os.path.dirname(os.path.join(cls.repo, name)), exist_ok=True)
        with open(os.path.join(cls.repo, name), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)

    @classmethod
    def git(cls, *args):
        return subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@example.invalid", "-C", cls.repo, *args],
                              check=True, capture_output=True, text=True).stdout

    @classmethod
    def commit(cls):
        cls.git("add", "-A")
        cls.git("commit", "-q", "--allow-empty", "-m", "under test")

    def build(self, *cmd, **env):
        """Runs CMD in the clone; returns what it was, and which images' tests ran (and "compiled")."""
        for name in ("ran", "ran.env", "dockered"):
            self.write(name, "", 0o666)
        base = {k: v for k, v in os.environ.items() if not k.startswith(("THIMSY_", "SKIP_TESTS", "AOSP"))}
        base.update({"PATH": self.path("bin") + os.pathsep + os.environ["PATH"], "HOME": self.path("home"),
                     "RAN": self.path("ran"), "DOCKERED": self.path("dockered"),
                     "THIMSY_BUILD_DIR": self.path("build"), "THIMSY_TESTS_COPY": self.path("copy"),
                     "THIMSY_GUARD_LOCK": self.path("lock"),
                     "THIMSY_GUARD_PROC_VERSION": self.path("version"), "THIMSY_GUARD_WSL": "no-wsl-here",
                     "THIMSY_GUARD_MEMINFO": self.path("meminfo"), "THIMSY_GUARD_LOADAVG": self.path("loadavg"), **env})
        os.makedirs(self.path("home"), exist_ok=True)
        proc = subprocess.run([util.find_bash(), *cmd], cwd=self.repo, env=base, stdin=subprocess.DEVNULL, capture_output=True,
                              text=True, timeout=120)
        return proc, util.slurp(self.path("ran"), text=True).split()

    def made(self):
        """Every file under out/, work/ and the Linux build's folder but the run's own lock and record."""
        return sorted(os.path.relpath(os.path.join(folder, name), self.scratch)
                      for top in (os.path.join(self.repo, "out"), os.path.join(self.repo, "work"), self.path("build"))
                      for folder, _dirs, names in os.walk(top) for name in names
                      if name not in ("tests-guard.lock", ".tests-passed"))

    ANDROID = ("scripts/build.sh",)
    LINUX = ("linux/build.sh", "thimsy_v8_2")
    BOTH = ("scripts/build_both.sh", "thimsy_v8_2")

    def test_a_failing_test_stops_each_build(self):
        # An earlier build's, which stay as they are.
        self.replace("out/RG_Cube_Thimsy_OS_v1.0.pac", "earlier")
        self.replace("work/linux/images/thimsy_v8_2/rootfs.squashfs", "earlier")
        before = self.made()
        for cmd, image, says in ((self.ANDROID, "image-android", "Android's tests failed: no firmware is built"),
                                 (("scripts/build_144.sh",), "image-android", "nothing is compiled or built"),
                                 (self.LINUX, "image-linux", "the tests failed: no image is made"),
                                 (self.BOTH, "image-both", "Android was not built")):
            with self.subTest(cmd):
                proc, ran = self.build(*cmd, FAIL=image, AOSP_DIR=self.path("aosp"))
                self.assertFails(proc, "%s: FAILED: a stand-in" % image, "STOPPED", says)
                self.assertEqual(ran, [image])
                self.assertEqual(self.made(), before)
                self.assertFalse(os.path.exists(os.path.join(self.repo, "out", ".tests-passed")))
                self.assertNotIn("curl", util.slurp(self.path("dockered"), text=True))
        self.assertEqual(util.slurp(os.path.join(self.repo, "work/linux/images/thimsy_v8_2/rootfs.squashfs")), b"earlier")
        self.assertEqual(util.slurp(os.path.join(self.repo, "out/RG_Cube_Thimsy_OS_v1.0.pac")), b"earlier")

    def test_a_build_goes_on_once_they_passed_and_runs_them_once(self):
        # Each gets past its tests and stops at its first download or tool, which are stand-ins.
        proc, ran = self.build(*self.LINUX)
        self.assertEqual(ran, ["image-linux"])
        self.assertIn("build.sh: buildroot:", proc.stderr)
        self.assertIn("curl", util.slurp(self.path("dockered"), text=True))
        # Its own lock is not another build's.
        self.assertIn("lock %s/work/linux/tests-guard.lock" % self.repo, util.slurp(self.path("ran.env"), text=True))
        # The same files again: nothing runs twice; the other image's still do.
        proc, ran = self.build(*self.LINUX)
        self.assertEqual(ran, [])
        self.assertIn("already passed on exactly these files", proc.stdout + proc.stderr)
        proc, ran = self.build(*self.ANDROID)
        self.assertEqual(ran, ["image-android"])
        self.assertNotIn("tests failed", proc.stderr)
        self.assertEqual(self.build("tests/before_build.sh", "both")[1], [])   # one after the other they are both's
        # Any change and they run again.
        self.replace("docs/new.md", "x")
        self.assertEqual(self.build(*self.ANDROID)[1], ["image-android"])
        # The commit of what was tested is not one; nor is it lost for going back.
        self.commit()
        self.assertEqual(self.build(*self.ANDROID)[1], [])
        os.unlink(os.path.join(self.repo, "docs/new.md"))
        self.assertEqual(self.build(*self.ANDROID)[1], [])
        os.chmod(os.path.join(self.repo, "README.md"), 0o755)
        self.assertEqual(self.build(*self.ANDROID)[1], ["image-android"])

    def test_android_in_one_command_tests_before_the_compile_and_once(self):
        proc, ran = self.build("scripts/build_144.sh", AOSP_DIR=self.path("aosp"))
        self.assertEqual(ran, ["image-android", "compiled"])
        self.assertIn("already passed", proc.stdout + proc.stderr)
        self.assertNotIn("tests failed", proc.stderr)

    def test_both_images_run_the_shared_tests_once(self):
        # linux/build.sh and system.sh as they are but for the build itself.
        text = util.slurp(os.path.join(self.repo, "linux", "build.sh"), text=True)
        work = 'DL="$WORK/dl"\n'
        self.assertIn("\n" + work, text)
        self.replace("linux/build.sh", text.replace("\n" + work, '\necho "linux $TARGET" >>"$RAN"; exit 0\n' + work))
        self.commit()
        proc, ran = self.build("scripts/build_both.sh", "thimsy_v8_2", "thimsy_v8_0", AOSP_DIR=self.path("aosp"))
        self.assertEqual(ran, ["image-both", "linux", "thimsy_v8_2", "linux", "thimsy_v8_0", "compiled"], proc.stderr)
        self.assertIn("STOPPED at Android", proc.stderr)   # at its first download
        # What it cannot build it says before the tests.
        for cmd in ((), ("--pac",), ("--pac-only", "x"), ("thimsy_v8_2",)):
            shutil.rmtree(os.path.join(self.repo, "out"), True)
            proc, ran = self.build("scripts/build_both.sh", *cmd)
            self.assertEqual((proc.returncode != 0, ran), (True, []), cmd)

    def test_files_that_changed_meanwhile(self):
        proc, _ = self.build(*self.ANDROID, EDIT="README.md")
        self.assertFails(proc, "files of the checkout changed while the tests ran", "no firmware is built")
        self.assertFalse(os.path.exists(os.path.join(self.repo, "out", ".tests-passed")))

    def test_the_linux_image_is_made_of_the_commit_it_tested(self):
        self.replace("nano/new.cpp", "x")
        proc, ran = self.build(*self.LINUX)
        self.assertEqual((proc.returncode, ran), (4, []))
        self.assertIn("uncommitted changes", proc.stderr)

    def test_what_makes_no_linux_image_runs_none(self):
        for args in (("--fetch", "thimsy_v8_0"), ("thimsy_v8_2", "thimsy-nano-dirclean", "source")):
            self.assertEqual(self.build("linux/build.sh", *args)[1], [], args)
        for args in (("thimsy_v8_2", "thimsy-nano-dirclean", "all"), ("thimsy_v8_2", "BR2_JLEVEL=4")):
            proc, ran = self.build("linux/build.sh", *args, FAIL="image-linux")
            self.assertEqual(ran, ["image-linux"], args)

    def test_skip_tests_is_androids_as_before(self):
        for cmd in (self.ANDROID, ("scripts/build_144.sh",)):
            proc, ran = self.build(*cmd, SKIP_TESTS="1", AOSP_DIR=self.path("aosp"))
            self.assertNotIn("image-android", ran, cmd)
        self.assertEqual(self.build(*self.LINUX, SKIP_TESTS="1")[1], ["image-linux"])


class Libraries(util.TestCase):
    SCRIPT = os.path.join(util.SCRIPTS, "ci_host_libraries.sh")

    def test_the_container_has_every_library(self):
        """What the tests need and the build's container lacks would stop each build in Docker."""
        table = re.search(r"\nlist='\n(.*?)\n'\n", util.slurp(self.SCRIPT, text=True), re.S).group(1).splitlines()
        self.assertGreater(len(table), 40)
        image = util.slurp(os.path.join(util.ROOT, ".devcontainer", "Dockerfile"), text=True)
        for line in table:
            package = line.split()[0].removeprefix("github:")
            self.assertRegex(image, r"(?m)^ +%s \\$" % re.escape(package))
        self.assertIn("locale-gen de_DE.UTF-8", image)

    @unittest.skipUnless(sys.platform.startswith("linux"), "needs Linux")
    def test_a_missing_library_stops_the_run_and_is_named(self):
        """No test runs, and none is skipped unseen."""
        for name in ("tests/image.sh", "scripts/ci_host_libraries.sh"):
            self.write("repo/" + name, util.slurp(os.path.join(util.ROOT, name)))
        self.write("repo/tests/run.sh", 'echo ran >"%s"\n' % self.path("ran"), 0o755)
        fake = self.write("bin/pkg-config", '#!/bin/sh\n[ "$2" != libarchive ]\n', 0o755)
        proc = util.run([util.find_bash(), self.path("repo/tests/image.sh"), "android"], path_prepend=(os.path.dirname(fake),))
        self.assertFails(proc, "\n  libarchive-dev\n", "FAILED: no test ran",
                         "docker compose build" if os.path.exists("/.dockerenv") else "scripts/ci_host_libraries.sh installs all of it")
        self.assertNotIn("libdrm-dev", proc.stderr)
        self.assertFalse(os.path.exists(self.path("ran")))
