# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""tests/run.sh and tests/image.sh from a checkout on a Windows drive: the copy they make in WSL has every file the
C++ tests read (tests/cxx-data.txt), and the settings those tests read cross to WSL. Read from the sources; nothing
is started."""
import os
import re

from tests import util

# Where the suites of tests/run.sh cxx have their sources. linux/tools: those with a C++ suite.
SOURCES = ("nano/test", "nano/platform", "nano/compat", "nano/shaderc", "libthimsy", "linux/src",
           "linux/tools/overlay-z", "linux/tools/gpu-lock-test", "linux/tools/boot-clock")
# A path of the repository's own mods/ or tests/fixtures/, not of linux/tests/ or a component's tests/.
PATH = re.compile(r"(?<![\w-])(?<!linux/)(?:mods|tests/fixtures)/[\w.-]+(?:/[\w.-]+)*")
SETTING = re.compile(r"\bTHIMSY_(?:NEED_\w+|TEST_TMP)\b")


def text(rel):
    return util.slurp(os.path.join(util.ROOT, *rel.split("/")), text=True)


def forwarded(script):
    """The variables that SCRIPT's WSLENV names, with their flags."""
    lines = re.findall(r"^ +settings=(?:\$settings:)?(\S+)$", text(script), re.M)
    return [name for line in lines for name in line.split(":")]


class FromWindows(util.TestCase):
    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.paths, cls.settings = {}, {}
        for top in SOURCES:
            for folder, folders, files in os.walk(os.path.join(util.ROOT, *top.split("/"))):
                folders[:] = [f for f in folders if f != "fixtures"]
                for name in files:
                    if not (name.endswith((".c", ".cpp", ".h", ".mk", ".py")) or name == "Makefile"):
                        continue
                    path = os.path.join(folder, name)
                    with open(path, encoding="utf-8", errors="replace") as f:
                        for line in f:
                            if "mods/" not in line and "fixtures/" not in line and "THIMSY_" not in line:
                                continue
                            line = re.sub(r"(^|\s)(//|#|\*).*", "", line)
                            where = os.path.relpath(path, util.ROOT)
                            for found in PATH.findall(line):
                                # A component's own tests/fixtures/ is not there, and is copied with it.
                                if os.path.exists(os.path.join(util.ROOT, found)):
                                    cls.paths.setdefault(found, where)
                            for found in SETTING.findall(line):
                                cls.settings.setdefault(found, where)

    def test_the_copy_has_what_the_cxx_tests_read(self):
        listed = [line for line in text("tests/cxx-data.txt").splitlines() if not line.startswith("#")]
        for path in listed:   # tar fails on one that is gone
            self.assertTrue(path and os.path.exists(os.path.join(util.ROOT, path)), path)
        # Three it missed, as they are named in a C++ test, in a table beside it and in a Makefile.
        for path in ("mods/gammapad/players.txt", "mods/device-keys.json", "tests/fixtures/nano_gtest"):
            self.assertIn(path, self.paths)
        missing = {path: where for path, where in self.paths.items()
                   if not any(path == have or path.startswith(have + "/") for have in listed)}
        self.assertEqual(missing, {}, "add to tests/cxx-data.txt")

    def test_both_copies_take_the_list(self):
        for script, variable in (("tests/run.sh", "data"), ("tools/nano-tree/tests/test_nano_host.py", "files")):
            body = text(script)
            self.assertRegex(body, variable + r'="?\$\(grep -v \'\^#\' "\$(ROOT|root)/tests/cxx-data\.txt"\)"?\n')
            self.assertRegex(body, r"tar -C [^|]* \$%s \|" % variable)

    def test_the_settings_cross_to_wsl(self):
        script = text("tests/run.sh")
        body = script[script.index("\n  cxx | scenarios)\n"):script.index("\n# Tests that read an AOSP tree")]
        read = set(re.findall(r"\$\{(THIMSY_\w+)", body)) - {"THIMSY_WSL_DISTRO"} | {"THIMSY_IMAGE"} | set(self.settings)
        self.assertIn("THIMSY_NEED_SHARE_SERVERS", read)
        self.assertIn("THIMSY_CXX_PART", read)
        names = {name.partition("/")[0] for name in forwarded("tests/run.sh")}
        self.assertEqual(read - names, set(), "add to WSLENV in tests/run.sh")
        self.assertLessEqual({"THIMSY_TEST_JOBS", "THIMSY_CXX_JOBS", "THIMSY_TEST_TMP", "THIMSY_NEED_VENDOR_MODULES",
                              "THIMSY_TEST_AOSP", "THIMSY_REQUIRE_AOSP"}, set(forwarded("tests/image.sh")))

    def test_a_linux_folder_crosses_as_it_is(self):
        """THIMSY_TEST_TMP=/dev/shm/thimsy: neither Git Bash nor WSL (/p) makes another path of it."""
        for script in ("tests/run.sh", "tests/image.sh"):
            self.assertIn("THIMSY_TEST_TMP", forwarded(script))   # with no flag
            hop = re.search(r'^ +WSLENV="\$\{WSLENV:\+\$WSLENV:\}\$settings" (?:\\\n +)?MSYS_NO_PATHCONV=1 (?:\\\n +)?exec wsl\.exe ',
                            text(script), re.M)
            self.assertTrue(hop, script)
