# SPDX-License-Identifier: MIT
"""The ES-DE startup sound on both builds (W40-D9a; FEATURE-GAPS E-19).

scripts/boot_sound.sh holds the file's pin and its download for both builds:
Android's mods/57-boot-sound.sh sources it, and linux/build.sh runs it at HEAD
into the asset export's nano_xmb/audio/esde_boot.mp3 before assets.list filters
it, so thimsy-data ships the same file Android does. The download itself is
never run here: a stand-in curl on PATH answers instead.

    py -3.12 -I -m unittest discover -s linux/tests -t linux -p test_boot_sound.py
"""
from __future__ import annotations

import os
import re
import shutil
import stat
import subprocess
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
REPO = LINUX.parent
SCRIPT = REPO / "scripts" / "boot_sound.sh"
MOD = REPO / "mods" / "57-boot-sound.sh"
BUILD = LINUX / "build.sh"
MK = LINUX / "package" / "thimsy-data" / "thimsy-data.mk"
LIST = LINUX / "package" / "thimsy-data" / "assets.list"
ASSETS = REPO / "ASSETS.md"
BASH = shutil.which("bash") if os.name != "nt" else None
SHA = "52d6b9545aa131150457845dd8ccbf585ba6e7c5c5e13a5ec5bf84812b416f5e"


def script_var(name: str) -> str:
    m = re.search(r'^%s="([^"]+)"' % name, SCRIPT.read_text(encoding="utf-8"), re.M)
    assert m, name
    return m.group(1)


class TheSharedScript(unittest.TestCase):
    def test_one_pin_for_both_builds(self):
        self.assertEqual(script_var("BOOT_SOUND_SHA256"), SHA)
        self.assertEqual(script_var("BOOT_SOUND_PATH"), "nano_xmb/audio/esde_boot.mp3")
        self.assertTrue(script_var("BOOT_SOUND_URL").startswith("https://cdn.pixabay.com/"))
        mod = MOD.read_text(encoding="utf-8")
        self.assertIn('source "$MODS/../scripts/boot_sound.sh"', mod)
        self.assertIn('boot_sound_fetch "$2/boot-sound"', mod)
        # The mod keeps no pin or URL of its own.
        self.assertNotIn("SHA256=", mod)
        self.assertNotIn("pixabay.com", mod)

    def test_the_linux_build_ships_it(self):
        text = BUILD.read_text(encoding="utf-8")
        self.assertIn("scripts/colorful_theme.sh mods/console-pictures scripts/boot_sound.sh", text)
        self.assertIn('bash "$assets/theme-src/scripts/boot_sound.sh" fetch "$DL/boot-sound"', text)
        self.assertIn('cp "$sound" "$assets/export/nano_xmb/audio/esde_boot.mp3"', text)
        self.assertIn("step sound ", text)
        # Into the export before the filter, so assets.list decides as for every other file.
        self.assertLess(text.index('cp "$sound"'), text.index('assets_allowlist.py" filter'))
        self.assertIn("keep\tnano_xmb/audio/esde_boot.mp3\t", LIST.read_text(encoding="utf-8"))
        self.assertIn("esde_boot.mp3", MK.read_text(encoding="utf-8").split("THIMSY_DATA_LICENSE =", 1)[1]
                      .split("\n", 1)[0])
        self.assertIn("Pixabay Content License", ASSETS.read_text(encoding="utf-8")
                      .split("esde_boot.mp3", 1)[1].split("\n", 1)[0])


@unittest.skipUnless(BASH and SCRIPT.is_file(), "needs bash")
class TheFetch(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp())
        self.bin = self.dir / "bin"
        self.bin.mkdir()
        self.cache = self.dir / "cache"

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def curl(self, body: str):
        """A stand-in curl: writes `body` to its -o file, or fails with 22 for "FAIL"."""
        f = self.bin / "curl"
        f.write_text("#!/bin/sh\n"
                     "while [ $# -gt 0 ]; do [ \"$1\" = -o ] && out=\"$2\"; shift; done\n"
                     + ("exit 22\n" if body == "FAIL" else "printf '%%s' '%s' > \"$out\"\n" % body))
        f.chmod(f.stat().st_mode | stat.S_IXUSR)

    def run_script(self, *args):
        env = dict(os.environ, PATH="%s:%s" % (self.bin, os.environ.get("PATH", "")))
        return subprocess.run([BASH, str(SCRIPT)] + list(args), env=env, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, universal_newlines=True, timeout=60)

    def test_usage(self):
        self.assertEqual(self.run_script().returncode, 2)
        self.assertEqual(self.run_script("fetch").returncode, 2)
        self.assertEqual(self.run_script("prepare", str(self.cache)).returncode, 2)

    def test_a_failed_download_leaves_nothing(self):
        self.curl("FAIL")
        r = self.run_script("fetch", str(self.cache))
        self.assertEqual(r.returncode, 1)
        self.assertIn("could not be downloaded", r.stderr)
        self.assertEqual(list(self.cache.iterdir()), [])

    def test_a_file_that_does_not_match_the_pin_is_refused(self):
        self.curl("not the sound")
        r = self.run_script("fetch", str(self.cache))
        self.assertEqual(r.returncode, 1)
        self.assertIn("does not match its checksum", r.stderr)
        self.assertEqual(list(self.cache.iterdir()), [])
        self.assertEqual(r.stdout, "")

    def test_a_bad_file_in_the_cache_is_deleted(self):
        self.curl("FAIL")
        self.cache.mkdir()
        bad = self.cache / ("%s.mp3" % SHA)
        bad.write_text("changed")
        r = self.run_script("fetch", str(self.cache))
        self.assertEqual(r.returncode, 1)
        self.assertIn("checksum mismatch", r.stderr)
        self.assertFalse(bad.exists())


if __name__ == "__main__":
    unittest.main()
