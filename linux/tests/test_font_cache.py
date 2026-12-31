# SPDX-License-Identifier: MIT
"""board/common/post-build.d/45-font-cache.sh (DECISIONS.md CU-FONTCACHE) against a temporary TARGET_DIR with a
fake fc-cache. The real one's part, a cache that is current only while the folder has the time it records, is
fontconfig's own.

    py -3.12 -I -m unittest discover -s tests -t . -p test_font_cache.py   (from linux/)
"""
from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
sys.path.insert(0, str(LINUX / "tools"))

import check_rcs  # noqa: E402

SHELLS = check_rcs.find_shells()
SH = SHELLS[0] if SHELLS else None
SCRIPT = LINUX / "board/common/post-build.d/45-font-cache.sh"
CACHE = "usr/share/thimsy/fontconfig-cache"
EPOCH = 1800000123
FAKE = """#!/bin/sh
# fc-cache -y ROOT -s -f
[ "$1" = -y ] || exit 2
echo "epoch=${SOURCE_DATE_EPOCH-none} conf=$FONTCONFIG_FILE $*" > "$2/call"
[ -n "${FAKE_NOTHING:-}" ] || echo cache > "$2/usr/share/thimsy/fontconfig-cache/0123-le64.cache-9"
"""


@unittest.skipIf(SH is None, "no POSIX shell found")
class FontCacheTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="font-cache-"))
        self.addCleanup(shutil.rmtree, str(self.tmp), True)
        self.target = self.tmp / "target"
        self.write("etc/fonts/fonts.conf", "<fontconfig/>\n")
        self.write("usr/share/fonts/thimsy/a.ttf", "font\n")
        self.write("usr/share/thimsy/build.props", "ro.thimsy.build.date.utc=%d\n" % EPOCH)
        self.fc = self.tmp / "fc-cache"
        self.fc.write_bytes(FAKE.encode())
        os.chmod(str(self.fc), 0o755)

    def write(self, rel: str, text: str) -> None:
        p = self.target / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(text.encode())

    def run_script(self, **env: str) -> "subprocess.CompletedProcess[str]":
        e = dict(os.environ, THIMSY_FC_CACHE=self.fc.as_posix(), SOURCE_DATE_EPOCH="1", **env)
        return subprocess.run(SH + [SCRIPT.as_posix(), self.target.as_posix()], env=e,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)

    def test_the_fonts_folders_get_the_builds_time_and_a_cache(self) -> None:
        self.write(CACHE + "/old-le64.cache-9", "an earlier build's\n")
        r = self.run_script()
        self.assertEqual(r.returncode, 0, r.stdout)
        for d in ("usr/share/fonts", "usr/share/fonts/thimsy"):
            self.assertEqual(int((self.target / d).stat().st_mtime), EPOCH, d)
        # fontconfig would record SOURCE_DATE_EPOCH in place of the folder's time.
        call = (self.target / "call").read_text()
        self.assertIn("epoch=none ", call)
        self.assertIn(" -s -f", call)
        self.assertEqual(sorted(p.name for p in (self.target / CACHE).iterdir()), ["0123-le64.cache-9"])

    def test_no_cache_written_stops_the_build(self) -> None:
        r = self.run_script(FAKE_NOTHING="1")
        self.assertNotEqual(r.returncode, 0, r.stdout)

    def test_no_build_date_stops_the_build(self) -> None:
        self.write("usr/share/thimsy/build.props", "ro.thimsy.build.type=dev\n")
        self.assertNotEqual(self.run_script().returncode, 0)

    def test_an_image_without_fontconfig_is_left_alone(self) -> None:
        (self.target / "etc/fonts/fonts.conf").unlink()
        r = self.run_script()
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertFalse((self.target / CACHE).exists())

    def test_the_configuration_names_the_cache_and_the_tool_is_built(self) -> None:
        conf = (LINUX / "board/common/rootfs-overlay/etc/fonts/local.conf").read_text(encoding="utf-8")
        self.assertIn("<cachedir>/%s</cachedir>" % CACHE, conf)
        mk = (LINUX / "package/thimsy-fonts/thimsy-fonts.mk").read_text(encoding="utf-8")
        self.assertTrue(re.search(r"(?m)^THIMSY_FONTS_DEPENDENCIES \+= host-fontconfig$", mk))


if __name__ == "__main__":
    unittest.main()
