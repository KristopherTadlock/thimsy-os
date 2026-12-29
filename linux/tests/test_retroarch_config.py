#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""RetroArch's first settings file (CU-FIRST-IMAGE-3): linux/package/retroarch/retroarch-default.cfg, its
values, its copy in the hotkey profile that makes a missing file before a game, and S00base, which puts it in
/storage/.config/retroarch only when there is none.

What RetroArch and Nano's readers do with these values: nano/test/unit/NanoDiscs_test.cpp
(SaveFolderAsRetroArchRedirectsIt, StateFolderAndPaths). Not shown on a device yet."""

from __future__ import annotations

import json
import os
import re
import sys
import unittest
from pathlib import Path
from typing import Dict

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
REPO = LINUX.parent
sys.path.insert(0, str(HERE))

from test_rcs import INITD, WorldCase, needs_links, needs_sh  # noqa: E402

SHIPPED = LINUX / "package/retroarch/retroarch-default.cfg"
CFG = "storage/.config/retroarch/retroarch.cfg"
IMAGE = "usr/share/thimsy/retroarch.cfg"


def values(text: str) -> Dict[str, str]:
    """key = "value" lines, as RetroArch reads them; a key twice is an error here."""
    out: Dict[str, str] = {}
    for line in text.splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        m = re.fullmatch(r'([a-z0-9_]+) = "([^"]*)"', line)
        assert m is not None, line
        assert m.group(1) not in out, line
        out[m.group(1)] = m.group(2)
    return out


class TestShippedFile(unittest.TestCase):
    def setUp(self) -> None:
        self.text = SHIPPED.read_text(encoding="utf-8")
        self.v = values(self.text)

    def test_saves_and_states_are_beside_the_game(self) -> None:
        # LIBRARY-FORMAT.md 4.17. The sort keys too: RetroArch 1.22.2 has sort_savefiles_enable and
        # sort_savestates_enable on by default and adds the core's name to the game's folder as well.
        for key, want in (("savefiles_in_content_dir", "true"), ("savestates_in_content_dir", "true"),
                          ("sort_savefiles_enable", "false"), ("sort_savestates_enable", "false"),
                          ("sort_savefiles_by_content_enable", "false"),
                          ("sort_savestates_by_content_enable", "false")):
            self.assertEqual(self.v.get(key), want, key)

    def test_in_game_saves_are_written_every_ten_seconds(self) -> None:
        self.assertEqual(self.v["autosave_interval"], "10")

    def test_one_press_quits_as_on_android(self) -> None:
        # CU-AUTOSAVE-OFF-3: RetroArch's own default (true) asks for a second press of the quit hotkey.
        self.assertEqual(self.v["quit_press_twice"], "false")

    def test_the_menu_opens_with_l1_r1_start_select(self) -> None:
        # CU-ARCD-RA-MENU: RetroArch's combo 3; its own default is none (0).
        self.assertEqual(self.v["input_menu_toggle_gamepad_combo"], "3")

    def test_the_right_button_confirms_in_the_menu(self) -> None:
        # CU-ARCD-RA-MENU: true, RetroArch's own default, confirms with RetroPad B (menu_driver.c
        # menu_ok_btn), which padd's autoconfig puts on the bottom button; RetroPad A is the right one.
        self.assertEqual(self.v["menu_swap_ok_cancel_buttons"], "false")
        mappings = (REPO / "linux/src/thimsy-padd/src/core/Mappings.cpp").read_text(encoding="utf-8")
        self.assertIn('btn("input_b_btn", BTN_SOUTH);', mappings)
        self.assertIn('btn("input_a_btn", BTN_EAST);', mappings)

    def test_auto_save_and_auto_load_stay_retroarch_s_defaults(self) -> None:
        # CU-AUTOSAVE-OFF-1: both off, which is RetroArch's own default; the launch passes the user's own.
        self.assertNotIn("savestate_auto_save", self.v)
        self.assertNotIn("savestate_auto_load", self.v)

    def test_the_resampler_is_android_s(self) -> None:
        self.assertEqual(self.v["audio_resampler_quality"], "2")   # RESAMPLER_QUALITY_LOWER

    def test_the_core_folders_are_the_definition_s(self) -> None:
        cores = json.loads((REPO / "mods/emulators/retroarch.json").read_text(encoding="utf-8"))["cores"]
        self.assertEqual(self.v["libretro_directory"], cores["dir"])
        self.assertEqual(self.v["libretro_info_path"], cores["info_dir"])

    def test_screenshots_are_beside_the_game_as_on_android(self) -> None:
        # CU-CARD-FILES-11, which replaces W7-INTEROP-10; RetroArch's own default is off.
        self.assertEqual(self.v["screenshots_in_content_dir"], "true")
        shipped = (REPO / "nano/test/fixtures/retroarch/retroarch_shipped.cfg").read_text(encoding="utf-8")
        self.assertIn('screenshots_in_content_dir = "true"', shipped)
        # Once in a file that an earlier image made.
        profile = json.loads((REPO / "mods/hotkeys/linux/retroarch.json").read_text(encoding="utf-8"))
        rule, = [r for r in profile["provision"] if "screenshots_in_content_dir" in r.get("values", {})]
        self.assertEqual((rule["file"], rule["mode"], rule["always"]), ("/" + CFG, "once", True))

    def test_no_key_a_launch_writes(self) -> None:
        """Nano's per-launch file wins over these; a value here would only mislead."""
        launcher = (REPO / "nano/platform/linux/Launcher.cpp").read_text(encoding="utf-8")
        body = launcher[launcher.index("std::string retroarchAppend("):launcher.index("int launchRotation(")]
        self.assertEqual(sorted(set(re.findall(r'cfgLine\(&out, "([a-z_]+)"', body)) & set(self.v)), [])

    def test_the_hotkey_profile_makes_the_same_file(self) -> None:
        """A file the user deletes since the boot is made by the hotkeys' rule at the next launch."""
        profile = json.loads((REPO / "mods/hotkeys/linux/retroarch.json").read_text(encoding="utf-8"))
        rule, = [r for r in profile["provision"] if r.get("mode") == "add"]
        self.assertEqual("/" + CFG, rule["file"])
        self.assertEqual(rule["template"], self.text)

    def test_the_package_installs_it(self) -> None:
        mk = (LINUX / "package/retroarch/retroarch.mk").read_text(encoding="utf-8")
        self.assertIn("$(RETROARCH_PKGDIR)/retroarch-default.cfg \\\n\t\t$(TARGET_DIR)/" + IMAGE + "\n", mk)


@needs_sh
@needs_links
class TestS00base(WorldCase):
    def setUp(self) -> None:
        super().setUp()
        self.w.standard()
        self.w.mounted_root("179:19")
        self.w.write(IMAGE, SHIPPED.read_text(encoding="utf-8"))

    def boot(self) -> None:
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")

    def test_made_at_the_first_boot_as_nano_s(self) -> None:
        self.boot()
        self.assertEqual(self.w.read(CFG), SHIPPED.read_text(encoding="utf-8"))
        self.assertFalse((self.w.root / (CFG.rpartition("/")[0] + "/.retroarch.cfg.new")).exists())
        self.assertIn(["-h", "1000:1000", "/storage/.config/retroarch/.retroarch.cfg.new"],
                      [c["args"] for c in self.w.calls() if c["tool"] == "chown"])

    def test_its_data_is_on_the_disk_before_its_name(self) -> None:
        """A power cut within ext4's half minute left an empty file under the name, which every later
        boot took for the user's. So: the data synced under the other name, and no name without it."""
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start", env={"THIMSY_FAKE_FAIL": "fsync"})
        self.assertFalse((self.w.root / CFG).exists())
        self.assertIn("RetroArch's first settings file is not made", self.w.boot_log())
        self.w.clear_calls()
        self.boot()
        self.assertEqual(self.w.read(CFG), SHIPPED.read_text(encoding="utf-8"))
        synced = [["/storage/.config/retroarch/.retroarch.cfg.new"]]
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "fsync"], synced)
        self.boot()   # there now: no boot waits for the disk again
        self.assertEqual([c["args"] for c in self.w.calls() if c["tool"] == "fsync"], synced)

    def test_the_user_s_file_is_never_changed(self) -> None:
        self.boot()
        for text in ("video_driver = \"gl\"\n", "savefiles_in_content_dir = \"false\"\n", ""):
            with self.subTest(text=text):
                self.w.write(CFG, text)
                self.boot()
                self.assertEqual(self.w.read(CFG), text)

    def test_a_link_is_the_user_s_too(self) -> None:
        self.boot()
        (self.w.root / CFG).unlink()
        os.symlink("nowhere.cfg", str(self.w.root / CFG))   # even one that names nothing
        self.boot()
        self.assertEqual(os.readlink(str(self.w.root / CFG)), "nowhere.cfg")

    def test_a_folder_that_is_a_link_is_not_followed(self) -> None:
        self.boot()
        folder = self.w.root / "storage/.config/retroarch"
        (self.w.root / CFG).unlink()
        folder.rename(self.w.root / "storage/.config/elsewhere")
        os.symlink("elsewhere", str(folder))
        self.boot()
        self.assertFalse((self.w.root / "storage/.config/elsewhere/retroarch.cfg").exists())

    def test_made_again_after_the_user_deleted_it(self) -> None:
        self.boot()
        (self.w.root / CFG).unlink()
        self.w.write("storage/.config/retroarch/.retroarch.cfg.new", "half")   # a power cut's
        self.boot()
        self.assertEqual(self.w.read(CFG), SHIPPED.read_text(encoding="utf-8"))
        self.assertFalse((self.w.root / "storage/.config/retroarch/.retroarch.cfg.new").exists())

    def test_made_again_after_restore_default_settings(self) -> None:
        self.boot()
        self.w.write(CFG, "savefiles_in_content_dir = \"false\"\n")
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n/dev/mmcblk1p4 /storage ext4 rw 0 0\n")
        self.w.write("storage/.factory-reset", "erase-2\n")
        self.boot()
        self.assertEqual(self.w.read(CFG), SHIPPED.read_text(encoding="utf-8"))

    def test_an_image_without_retroarch_makes_none(self) -> None:
        (self.w.root / IMAGE).unlink()
        self.boot()
        self.assertFalse((self.w.root / CFG).exists())


if __name__ == "__main__":
    unittest.main()
