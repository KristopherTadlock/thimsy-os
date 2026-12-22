# SPDX-License-Identifier: MIT
"""hakuX's launch wrapper (linux/package/hakux/hakux-run, DECISIONS.md CU-HAKUX-LINUX-2) under a POSIX shell on a
temporary root (THIMSY_ROOT): the games folders it gives, where the savestates go, and PanVK's opt-in.

Standard library only; skipped without a shell (check_rcs.find_shells()).

    python3 -B -I -m unittest discover -s tests -t . -p test_hakux_run.py   (from linux/)
"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(LINUX / "tools"))

import check_rcs  # noqa: E402

RUN = LINUX / "package" / "hakux" / "hakux-run"
SHELLS = check_rcs.find_shells()
SH = SHELLS[0] if SHELLS else None
STATES = "storage/.local/share/hakux/files/native/states"
CARD_STATES = "/storage/9602-C755/emulator_config/hakux/native/states"
MOUNTS = ("/dev/mmcblk0p7 /storage/9602-C755 exfat rw,nosuid 0 0\n"
          "/dev/sda1 /storage/1A2B-3C4D exfat rw 0 0\n"
          "tmpfs /storage/.config tmpfs rw 0 0\n")


@unittest.skipUnless(SH, "no POSIX shell here")
class HakuxRun(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="thimsy-hakux-"))
        self.addCleanup(shutil.rmtree, str(self.root), True)
        for d in ("run/thimsy", "proc", "storage/emulated/0/ROMs", "storage/9602-C755/ROMs/xbox",
                  "storage/1A2B-3C4D/ROMs/xbox"):
            (self.root / d).mkdir(parents=True)
        self.put("proc/mounts", MOUNTS)
        self.put("run/thimsy/bootdisk", "BOOT_DISK=mmcblk0\n")
        self.put("run/thimsy/family", "rk3566\n")
        self.put("stub", '#!/bin/sh\necho "games=$HAKUX_GAMES"\necho "home=$HAKUX_HOME"\n'
                         'echo "panvk=${PAN_I_WANT_A_BROKEN_VULKAN_DRIVER:-}"\necho "args=$*"\nexit 3\n')
        os.chmod(self.root / "stub", 0o755)

    def put(self, name, text):
        (self.root / name).write_text(text, encoding="utf-8", newline="\n")

    def start(self, *args):
        env = dict(os.environ, THIMSY_ROOT=self.root.as_posix(), HAKUX_BIN=(self.root / "stub").as_posix(),
                   MSYS2_ARG_CONV_EXCL="*", MSYS2_ENV_CONV_EXCL="*")
        env.pop("HAKUX_HOME", None)
        shell = SH if isinstance(SH, (list, tuple)) else [SH]
        p = subprocess.run([*map(str, shell), RUN.as_posix(), *args], capture_output=True, text=True, env=env,
                           timeout=60)
        self.assertEqual(p.returncode, 3, p.stderr)   # hakuX's own
        return dict(line.split("=", 1) for line in p.stdout.splitlines()), p.stderr

    def test_games_folders_home_and_the_game(self):
        out, _ = self.start("/storage/9602-C755/ROMs/xbox/A game.iso")
        self.assertEqual(out["games"], "/storage/1A2B-3C4D/ROMs/xbox:/storage/9602-C755/ROMs/xbox")
        self.assertEqual(out["home"], "/storage/.local/share/hakux")
        self.assertEqual(out["args"], "/storage/9602-C755/ROMs/xbox/A game.iso")
        (self.root / "storage/emulated/0/ROMs/xbox").mkdir()
        self.assertTrue(self.start()[0]["games"].startswith("/storage/emulated/0/ROMs/xbox:"))

    def test_panvk_on_rk3566_only(self):
        self.assertEqual(self.start()[0]["panvk"], "1")
        self.put("run/thimsy/family", "rk3588\n")
        self.assertEqual(self.start()[0]["panvk"], "")

    @unittest.skipIf(os.name == "nt", "links need a POSIX file system")
    def test_savestates_on_the_games_drive(self):
        states = self.root / STATES
        self.start()
        self.assertEqual(os.readlink(states), CARD_STATES)
        self.assertTrue((self.root / CARD_STATES[1:]).is_dir())
        self.start()                                   # again: the same
        self.assertEqual(os.readlink(states), CARD_STATES)
        self.put("run/thimsy/bootdisk", "BOOT_DISK=mmcblk1\n")   # an eMMC boot: no games drive
        self.start()
        self.assertFalse(os.path.lexists(states))

    def test_savestates_already_inside_stay(self):
        (self.root / STATES / "4D530004.1").mkdir(parents=True)
        _, err = self.start()
        self.assertTrue((self.root / STATES / "4D530004.1").is_dir())
        self.assertFalse((self.root / STATES).is_symlink())
        self.assertIn("stay on internal storage", err)


if __name__ == "__main__":
    unittest.main()
