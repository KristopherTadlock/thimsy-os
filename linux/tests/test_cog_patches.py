# SPDX-License-Identifier: MIT
"""The thimsy-cog patches: SPDX, the low-memory constant, and the host test
for the pure tab logic the patches add (CU-BROWSER, parity item 18)."""
import pathlib
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
PATCH_DIR = ROOT / "linux/gpl/patches/thimsy-cog/0.18.5"
TEST_C = ROOT / "linux/gpl/patches/thimsy-cog/tests/tabs_test.c"


def added_file(patch_text, path):
    """The added-file body for path from a unified diff, or None."""
    lines = patch_text.splitlines()
    out = []
    capturing = False
    for line in lines:
        if line.startswith("+++ b/"):
            capturing = line[6:] == path
            continue
        if capturing:
            if line.startswith("+") and not line.startswith("+++"):
                out.append(line[1:])
            elif line.startswith("diff --git"):
                break
    return "\n".join(out) + "\n" if out else None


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

    def test_tabs_host_test(self):
        cc = shutil.which("cc") or shutil.which("gcc")
        pkg = shutil.which("pkg-config")
        if not cc or not pkg:
            self.skipTest("no C compiler/pkg-config")
        cflags = subprocess.run([pkg, "--cflags", "glib-2.0"], capture_output=True, text=True)
        libs = subprocess.run([pkg, "--libs", "glib-2.0"], capture_output=True, text=True)
        if cflags.returncode or libs.returncode:
            self.skipTest("no glib-2.0")
        text = "\n".join(p.read_text() for p in self.patches())
        with tempfile.TemporaryDirectory() as tmp:
            tmp = pathlib.Path(tmp)
            for name in ("cog-browser.h", "cog-browser.c", "cog-tabs.h", "cog-tabs.c"):
                body = added_file(text, f"core/{name}")
                self.assertIsNotNone(body, name)
                (tmp / name).write_text(body)
            exe = tmp / "tabs_test"
            build = subprocess.run(
                [cc, "-std=c11", "-Wall", "-Wextra", "-Werror", *cflags.stdout.split(),
                 f"-I{tmp}", str(TEST_C), str(tmp / "cog-browser.c"), str(tmp / "cog-tabs.c"),
                 "-o", str(exe), *libs.stdout.split()],
                capture_output=True, text=True, timeout=120)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
            self.assertEqual(run.returncode, 0, run.stderr)


if __name__ == "__main__":
    unittest.main()
