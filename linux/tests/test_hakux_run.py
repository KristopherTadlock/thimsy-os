# SPDX-License-Identifier: MIT
"""hakuX's launch wrapper (linux/package/hakux/hakux-run, DECISIONS.md CU-HAKUX-LINUX-2) under a POSIX shell on a
temporary root (THIMSY_ROOT): the games folders it gives, where the cache goes, the display's card, PanVK's opt-in and its shortcuts.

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
CACHE = "storage/.local/share/hakux/cache"
CARD_FILES = "/storage/9602-C755/emulator_config/hakux"
MOUNTS = ("/dev/mmcblk0p7 /storage/9602-C755 exfat rw,nosuid 0 0\n"
          "/dev/sda1 /storage/1A2B-3C4D exfat rw 0 0\n"
          "tmpfs /storage/.config tmpfs rw 0 0\n"
          "/dev/loop0 /storage/ports ext4 rw 0 0\n"
          "/dev/mmcblk0p7 /storage/9602-C755 exfat rw,nosuid 0 0\n")   # a launch's view: the same place again


@unittest.skipUnless(SH, "no POSIX shell here")
class HakuxRun(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="thimsy-hakux-"))
        self.addCleanup(shutil.rmtree, str(self.root), True)
        for d in ("run/thimsy", "proc", "storage/emulated/0/ROMs", "storage/9602-C755/ROMs/xbox",
                  "storage/1A2B-3C4D/ROMs/xbox", "storage/ports/ROMs/xbox"):
            (self.root / d).mkdir(parents=True)
        self.put("proc/mounts", MOUNTS)
        self.put("run/thimsy/family", "rk3566\n")
        self.put("stub", '#!/bin/sh\necho "games=$HAKUX_GAMES"\necho "home=$HAKUX_HOME"\n'
                         'echo "panvk=${PAN_I_WANT_A_BROKEN_VULKAN_DRIVER:-}"\necho "caps=${HAKUX_HLE_CAPS:-}"\necho "debug=${PANVK_DEBUG:-}"\necho "card=${HAKUX_DRM_CARD:-}"\necho "args=$*"\nexit 3\n')
        os.chmod(self.root / "stub", 0o755)

    def put(self, name, text):
        (self.root / name).write_text(text, encoding="utf-8", newline="\n")

    def start(self, *args, card_files=None, caps=None, debug=None):
        env = dict(os.environ, THIMSY_ROOT=self.root.as_posix(), HAKUX_BIN=(self.root / "stub").as_posix(),
                   MSYS2_ARG_CONV_EXCL="*", MSYS2_ENV_CONV_EXCL="*")
        for name in ("HAKUX_HOME", "HAKUX_DRM_CARD", "THIMSY_CARD_FILES", "PAN_I_WANT_A_BROKEN_VULKAN_DRIVER",
                     "HAKUX_HLE_CAPS", "PANVK_DEBUG"):
            env.pop(name, None)
        if card_files:
            env["THIMSY_CARD_FILES"] = card_files
        if caps is not None:
            env["HAKUX_HLE_CAPS"] = caps
        if debug is not None:
            env["PANVK_DEBUG"] = debug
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

    def test_vulkan_1_1_on_rk3566_only(self):
        self.assertEqual(self.start()[0]["caps"], "-vk13")
        self.assertEqual(self.start(caps="")[0]["caps"], "")   # the trial without it (TODO.md, hakuX on Linux, 14)
        self.put("run/thimsy/family", "rk3588\n")
        self.assertEqual(self.start()[0]["caps"], "")

    def test_the_drivers_shortcuts_on_rk3566_only(self):
        # Each flag is one the image's Mesa patch knows.
        flags = self.start()[0]["debug"].split(",")
        patch, = (LINUX / "package" / "mesa3d").glob("*/0006-panvk-*.patch")
        for flag in flags:
            self.assertIn('{"%s", PANVK_DEBUG_%s}' % (flag, flag.upper()), patch.read_text(encoding="utf-8"))
        self.assertEqual(len(flags), 6)
        self.assertEqual(self.start(debug="")[0]["debug"], "")
        self.assertEqual(self.start(debug="trace")[0]["debug"], "trace")
        self.put("run/thimsy/family", "rk3588\n")
        self.assertEqual(self.start()[0]["debug"], "")

    def test_the_displays_card(self):
        self.assertEqual(self.start()[0]["card"], "")            # nothing there to tell by
        (self.root / "sys/class/drm/card0").mkdir(parents=True)   # the GPU's, no output on it
        (self.root / "sys/class/drm/card1-DSI-1").mkdir()
        self.assertEqual(self.start()[0]["card"], "/dev/dri/card1")
        (self.root / "sys/class/drm/card0-DSI-1").mkdir()
        self.assertEqual(self.start()[0]["card"], "")            # hakuX's own choice

    @unittest.skipIf(os.name == "nt", "links need a POSIX file system")
    def test_the_cache_is_on_the_card(self):
        cache = self.root / CACHE
        card = self.root / CARD_FILES[1:] / "cache"
        self.start(card_files=CARD_FILES)
        self.assertEqual(os.readlink(cache), CARD_FILES + "/cache")
        self.assertTrue(card.is_dir())
        (card / "classes-prepare-1.jsa").write_text("made on the first start")
        (card / "run").mkdir()
        (card / "run/changes").write_text("this device's, made by the last game's menu")
        self.start(card_files=CARD_FILES)                         # again: nothing is touched
        self.assertTrue((card / "classes-prepare-1.jsa").is_file())
        self.assertTrue((card / "run/changes").is_file())
        shutil.rmtree(card)                                       # deleted on a PC
        self.start(card_files=CARD_FILES)
        self.assertTrue(card.is_dir())
        self.start()                                              # no card in: hakuX makes its own folder
        self.assertFalse(os.path.lexists(cache))

    @unittest.skipIf(os.name == "nt", "links need a POSIX file system")
    def test_a_cache_already_inside_makes_way(self):
        """Its archives go; the changes a game's menu left for the next start are kept, and another device's,
        which came with the card, are not taken for this one's."""
        cache = self.root / CACHE
        card = self.root / CARD_FILES[1:] / "cache"
        (cache / "run").mkdir(parents=True)
        (cache / "classes-prepare-1.jsa").write_text("x" * 1000)
        (cache / "run/changes").write_text("mine")
        (card / "run").mkdir(parents=True)
        (card / "run/changes").write_text("another's")
        (card / "run/changes.game").write_text("another's")
        self.start(card_files=CARD_FILES)
        self.assertTrue(cache.is_symlink())
        self.assertEqual((card / "run/changes").read_text(), "mine")
        self.assertFalse((card / "run/changes.game").exists())

    @unittest.skipIf(os.name == "nt", "links need a POSIX file system")
    def test_only_the_cards_own_folder_is_taken(self):
        for other in ("/etc/hakux", "/storage/9602-C755/emulator_config/joey64", "relative"):
            self.start(card_files=other)
            self.assertFalse(os.path.lexists(self.root / CACHE), other)


if __name__ == "__main__":
    unittest.main()
