# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""tests/images.txt, which test is only one image's, and the three runs that read it (tests/run.sh image-android,
image-linux, image-both): the list names only what exists, no test is lost between the two images, and GitHub's
jobs run what the runs do."""
import glob
import os
import re
import shutil
import sys
import unittest
from unittest import mock

from tests import parallel, util

FOLDERS = ("tests", "tools/nano-tree/tests", "linux/tests")
WORKFLOW = os.path.join(util.ROOT, ".github", "workflows", "host-tests.yml")


def text(*rel):
    return util.slurp(os.path.join(util.ROOT, *rel), text=True)


def chosen(image, part=""):
    found = set()
    with mock.patch.dict(os.environ, {"THIMSY_IMAGE": image, "THIMSY_TEST_PART": part}):
        for folder in FOLDERS:
            found |= set(parallel.wanted(parallel.files(os.path.join(util.ROOT, *folder.split("/")))))
    return found


class Images(util.TestCase):
    def test_the_list_names_what_there_is(self):
        suites = set(re.findall(r"^ +suite ([\w-]+) ", text("tests", "run.sh"), re.M)) | {"shade-gl", "cmake"}
        programs = set(re.findall(r"^(\w+)\t", text("nano", "build", "unit-closure.txt"), re.M))
        table = parallel.images()
        for what in table:
            with self.subTest(what):
                kind, _, name = what.partition(":")
                if name:
                    self.assertIn(name, {"suite": suites, "program": programs}[kind])
                elif what.endswith("/"):
                    self.assertTrue(os.path.isdir(os.path.join(util.ROOT, what)))
                else:
                    self.assertTrue(os.path.isfile(os.path.join(util.ROOT, what)))
        # shared is said only of a file in a folder that is one image's.
        for what, image in table.items():
            if image == "shared":
                self.assertIn(what.rsplit("/", 1)[0] + "/", table)

    def test_every_test_runs_for_its_image_and_for_both(self):
        android, linux, both = chosen("android"), chosen("linux"), chosen("both")
        self.assertEqual(android | linux, both)
        table = parallel.images()
        for path in both:
            image = parallel.image_of(path, table)
            self.assertEqual((path in android, path in linux), (image != "linux", image != "android"), path)
        # Most of tests/ is shared; the list is of exceptions.
        self.assertGreater(len(android & linux), 100)
        self.assertEqual(chosen("both", "nano-units") | chosen("both", "rest"), both)
        self.assertFalse(chosen("both", "nano-units") & chosen("both", "rest"))

    def test_an_android_only_test_reads_nothing_of_the_linux_image(self):
        """nano/, libthimsy/ and linux/ are in the Linux image: a test that opens them is not Android's alone."""
        opens = re.compile(r"""ROOT,\s*["'](nano|linux|libthimsy)["'/]|join\([^)]*["'](?:nano|libthimsy|linux)/""")
        for path in sorted(chosen("both") - chosen("linux")):
            rel = os.path.relpath(path, util.ROOT)
            if rel.startswith("tools") or rel in ("tests/e2e/test_nano_patch.py", "tests/unit/test_nano_patch_consistent.py"):
                continue   # about the patch: that its Nano is nano/'s
            with self.subTest(rel):
                self.assertNotRegex(util.slurp(path, text=True), opens)

    def test_the_files_that_read_nano_units_results(self):
        """Those that build Nano's unit programs through test_nano_units.py, which takes the results where there are."""
        found = {os.path.basename(p) for p in glob.glob(os.path.join(util.TESTS, "unit", "test_*.py"))
                 if p != __file__ and re.search(r"HostTests\.build_and_run\w*(\(|$)|\bran_in_cxx\(", util.slurp(p, text=True), re.M)}
        self.assertEqual(found, parallel.NANO_UNITS)

    def test_github_runs_what_the_combined_run_does(self):
        script = os.path.join(util.TESTS, "image.sh")
        runs = {}
        for image in ("android", "linux", "both"):
            proc = util.run([util.find_bash(), script, image, "--list"])
            self.assertOk(proc)
            runs[image] = {re.sub(r"^(THIMSY_\w+=\S+ )*", "", line.removeprefix("##### "))
                           for line in proc.stdout.splitlines()}
        runs = {image: {c for c in cmds if not re.search(r"nano_tree\.py|ci_fonts\.sh", c)} for image, cmds in runs.items()}
        self.assertEqual(runs["android"] | runs["linux"], runs["both"])
        workflow = text(".github", "workflows", "host-tests.yml")
        did = set(re.findall(r"^        run: ((?:tests/|make -C linux/src/libthimsy-shade).*)$", workflow, re.M))
        parts = {c for c in did if c.startswith("tests/cmake.sh ")}
        self.assertEqual({c.split()[1] for c in parts} | {"all"},
                         set(re.search(r"Usage: tests/cmake\.sh \[(.*)\]", text("tests", "cmake.sh")).group(1).split("|")))

        def plain(cmds):
            return {re.sub(r" -j\S+| O=\S+", "", c) for c in cmds}
        self.assertEqual(plain(did - parts) | {"tests/cmake.sh all"}, plain(runs["both"]))
        # By hand GitHub runs one image's; else both's.
        self.assertIn("  THIMSY_IMAGE: ${{ inputs.image || 'both' }}", workflow)
        self.assertEqual(sorted(re.findall(r"^          THIMSY_TEST_PART: ([\w-]+)", workflow, re.M)), ["nano-units", "rest"])

    @unittest.skipUnless(sys.platform.startswith("linux"), "needs Linux")   # elsewhere image.sh starts itself in WSL
    def test_a_part_left_in_the_shell_leaves_no_test_out(self):
        """An image build rests on this run: a setting that repeats one GitHub job, or one scenario, must not narrow it."""
        shutil.copy(os.path.join(util.TESTS, "image.sh"), self.write("repo/tests/image.sh", ""))
        self.write("repo/tests/run.sh", '#!/bin/sh\necho "$1 $THIMSY_CXX_PART$THIMSY_TEST_PART$THIMSY_SCENARIO" >>"%s"\n'
                   % self.path("ran"), 0o755)
        self.write("repo/tests/archives.sh", "#!/bin/sh\n", 0o755)
        self.write("repo/linux/package/thimsy-fonts/thimsy-fonts.hash", "")
        self.write("repo/scripts/ci_host_libraries.sh", "")
        self.write("repo/scripts/ci_fonts.sh", 'mkdir -p "$1"\n')
        fake = self.write("bin/python3", "#!/bin/sh\n", 0o755)
        self.write("bin/id", "#!/bin/sh\necho 1000\n", 0o755)   # as root it would make a home in /var/tmp
        proc = util.run([util.find_bash(), self.path("repo/tests/image.sh"), "android"], path_prepend=(os.path.dirname(fake),),
                        env={"THIMSY_CXX_PART": "nano", "THIMSY_TEST_PART": "rest", "THIMSY_SCENARIO": "launch_game.jsonl"})
        self.assertOk(proc)
        self.assertIn("image-android: every test passed", proc.stdout)
        self.assertEqual(util.slurp(self.path("ran"), text=True).splitlines(),
                         [mode + " " for mode in ("cxx", "rust", "quick", "slow", "nano", "linux", "scenarios")])

    def test_each_checkout_builds_in_its_own_folders(self):
        """make goes by time alone: in a folder that two checkouts share, one's tests would run the other's programs."""
        make = self.write("bin/make", '#!/bin/sh\necho "$*"\n', 0o755)
        self.write("bin/nice", '#!/bin/sh\nshift 2\nexec "$@"\n', 0o755)
        built = {"image.sh": set(), "archives.sh": set()}
        for checkout in ("one", "two"):
            for script in built:
                shutil.copy(os.path.join(util.TESTS, script), self.write("%s/tests/%s" % (checkout, script), ""))
            self.write(checkout + "/linux/package/thimsy-fonts/thimsy-fonts.hash", "")
            self.write(checkout + "/scripts/ci_fonts.sh", "")
            self.write(checkout + "/scripts/ci_archive_sources.sh", "")
            for script, folders in built.items():
                for _ in range(2):   # the same one each time
                    proc = util.run([util.find_bash(), self.path(checkout, "tests", script), "linux", "--list"],
                                    path_prepend=(os.path.dirname(make),))
                    self.assertOk(proc)
                    folders |= {(checkout, o) for o in re.findall(r" O=(\S+)", proc.stdout)}
        for script, folders in built.items():
            with self.subTest(script):
                self.assertEqual(len(folders), 2, folders)
                self.assertEqual(len({o for _, o in folders}), 2, folders)

    def test_parallel_leaves_the_other_images_files_out(self):
        case = "import unittest\nclass A(unittest.TestCase):\n    def test_one(self): pass\n"
        self.write("tests/__init__.py", "")
        for name in ("a", "l", "s"):
            self.write("tests/test_%s.py" % name, case)
        self.write("tests/images.txt", "android tests/test_a.py # why\nlinux tests/test_l.py\n")
        shutil.copy(os.path.join(util.TESTS, "parallel.py"), self.path("tests", "parallel.py"))

        def run(image):
            return util.run([sys.executable, "-I", self.path("tests", "parallel.py"), "1", self.path("tests"), self.tmp],
                            env={"THIMSY_IMAGE": image, "THIMSY_TEST_PART": "", "THIMSY_NEED_ALL": ""})
        for image, out in (("android", "test_l.py"), ("linux", "test_a.py")):
            proc = run(image)
            self.assertOk(proc)
            self.assertIn("ran 2 tests", proc.stdout)
            self.assertIn("left out 1 of 3 files", proc.stdout)
            self.assertNotIn("== tests/" + out, proc.stdout)
        proc = run("both")
        self.assertOk(proc)
        self.assertIn("ran 3 tests", proc.stdout)
        self.assertNotEqual(run("windows").returncode, 0)
