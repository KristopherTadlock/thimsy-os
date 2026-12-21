# SPDX-License-Identifier: MIT
"""The thimsy-cog patches: SPDX, the low-memory constant, and the host test
for the pure tab logic the patches add (CU-BROWSER, parity item 18)."""
import os
import pathlib
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
PATCH_DIR = ROOT / "linux/gpl/patches/thimsy-cog/0.18.5"
TEST_C = ROOT / "linux/gpl/patches/thimsy-cog/tests/tabs_test.c"


SOURCES = ("cog-browser.h", "cog-browser.c", "cog-tabs.h", "cog-tabs.c")


def patched_sources(patches, into):
    """Apply the patches in order, as Buildroot does, to the files they add under core/ (the
    browser and tab sources), in the directory into. None and git's message when one does not
    apply. Only those files: the rest of each patch changes Cog's own sources, not here."""
    git = shutil.which("git")
    if not git:
        return None, "no git"
    for patch in patches:
        run = subprocess.run(
            [git, "apply", "--include=core/cog-browser.*", "--include=core/cog-tabs.*", str(patch)],
            cwd=str(into), capture_output=True, text=True, timeout=60)
        if run.returncode:
            return None, "%s: %s" % (patch.name, run.stderr)
    return [into / "core" / name for name in SOURCES], ""


class CogPatches(unittest.TestCase):
    def patches(self):
        return sorted(PATCH_DIR.glob("*.patch"))

    def test_four_patches_with_spdx(self):
        patches = self.patches()
        self.assertEqual([p.name[:4] for p in patches], ["0001", "0002", "0003", "0004"])
        for patch in patches:
            self.assertIn("SPDX-License-Identifier: MIT", patch.read_text())

    def test_lowmem_constant_agrees(self):
        header = (ROOT / "nano/NanoLowMem.h").read_text()
        script = (ROOT / "mods/15-update-apps.sh").read_text()
        patch = (PATCH_DIR / "0001-keys.patch").read_text()
        self.assertIn("kLowMemKb = 1300000", header)
        self.assertIn("LOW_MEM_KB=1300000", script)
        self.assertIn("COG_BROWSER_LOW_MEM_KB 1300000L", patch)

    def test_patches_build_the_tab_sources_in_order(self):
        # 0001 adds cog-browser.c/h, 0004 changes them and adds cog-tabs.c/h: applied in order.
        with tempfile.TemporaryDirectory() as tmp:
            files, why = patched_sources(self.patches(), pathlib.Path(tmp))
            if files is None and why == "no git":
                self.skipTest(why)
            self.assertIsNotNone(files, why)
            for f in files:
                self.assertTrue(f.is_file(), f.name)
            self.assertIn("cog_browser_tab_bar_visible", (pathlib.Path(tmp) / "core/cog-browser.h").read_text())

    def test_tabs_host_test(self):
        # The only test of the tab logic: on CI (host-tests.yml installs libglib2.0-dev) a missing
        # compiler or glib fails rather than skips.
        def missing(why):
            if os.environ.get("CI"):
                self.fail(why)
            self.skipTest(why)
        cc = shutil.which("cc") or shutil.which("gcc")
        pkg = shutil.which("pkg-config")
        if not cc or not pkg:
            missing("no C compiler/pkg-config")
        cflags = subprocess.run([pkg, "--cflags", "glib-2.0"], capture_output=True, text=True)
        libs = subprocess.run([pkg, "--libs", "glib-2.0"], capture_output=True, text=True)
        if cflags.returncode or libs.returncode:
            missing("no glib-2.0")
        with tempfile.TemporaryDirectory() as tmp:
            tmp = pathlib.Path(tmp)
            files, why = patched_sources(self.patches(), tmp)
            self.assertIsNotNone(files, why)
            core = tmp / "core"
            exe = tmp / "tabs_test"
            build = subprocess.run(
                [cc, "-std=c11", "-Wall", "-Wextra", "-Werror", *cflags.stdout.split(),
                 f"-I{core}", str(TEST_C), str(core / "cog-browser.c"), str(core / "cog-tabs.c"),
                 "-o", str(exe), *libs.stdout.split()],
                capture_output=True, text=True, timeout=120)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
            self.assertEqual(run.returncode, 0, run.stderr)


if __name__ == "__main__":
    unittest.main()
