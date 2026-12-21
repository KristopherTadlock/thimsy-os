# SPDX-License-Identifier: MIT
"""Linux's hotkey profiles (DECISIONS.md CU-W40-D2-1): linux/tools/hotkey_profiles.py's merge of
mods/hotkeys/linux/<id>.json onto the shared mods/hotkeys/<id>.json, the profiles the image ships
(every Linux emulator definition has one, or the "*" fallback), and the packaging: build.sh archives
mods/hotkeys for the thimsy-hotkeys package, and Android's installer never reads the linux/ folder.

Standard library only. Nothing here builds or runs a program but the tool itself.

    python3 -B -I -m unittest discover -s tests -t . -p test_hotkey_profiles.py   (from linux/)
"""
from __future__ import annotations

import json
import os
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
REPO = LINUX.parent
sys.path.insert(0, str(LINUX / "tools"))

import hotkey_profiles as hp  # noqa: E402

BASE = REPO / "mods" / "hotkeys"
OVERLAY = BASE / "linux"
DEFS = REPO / "mods" / "emulators"


def _write(d: Path, name: str, obj) -> None:
    (d / name).write_text(json.dumps(obj), encoding="utf-8")


class ShippedProfiles(unittest.TestCase):
    def setUp(self):
        self.profiles = hp.build(str(BASE), str(OVERLAY))

    def test_every_linux_definition_has_a_profile(self):
        served = {d: n for n, p in self.profiles.items() for d in p.get("definitions", [])}
        fallback = [n for n, p in self.profiles.items() if "*" in p.get("packages", [])]
        self.assertEqual(fallback, ["fallback.json"])
        for f in sorted(DEFS.glob("*.json")):
            definition = json.loads(f.read_text(encoding="utf-8"))["id"]
            with self.subTest(definition=definition):
                # padd picks the profile by its id, else by its "definitions" list.
                self.assertTrue(definition in served or f"{definition}.json" in self.profiles,
                                f"{definition} would fall to the fallback profile")

    def test_only_profiles_with_a_linux_file_ship(self):
        self.assertEqual(sorted(self.profiles),
                         sorted(p.name for p in OVERLAY.glob("*.json")))

    def test_no_android_provision_ships(self):
        for name, p in self.profiles.items():
            for rule in p.get("provision", []):
                with self.subTest(profile=name, file=rule.get("file")):
                    self.assertTrue(rule.get("file", "").startswith("/storage/.config/"), rule.get("file"))

    def test_no_shared_provision_state_leaks(self):
        # SYNC54 slices 3-4: the shared rules' Android state must not reach Linux through an
        # overlay merge -- no ${sdcard}/${azahar} paths, no "always" rule (PPSSPP's
        # ExternalDisplay is Android's Dual Screen default; Linux routing is the session's),
        # and no stickClicks/freeKey binds (the DS/3DS apps have no Linux profile; padd's
        # L3 + R3 combo is Chords', and nothing on Linux binds the stick clicks in an emulator).
        for name, p in self.profiles.items():
            blob = json.dumps(p)
            for bad in ("${sdcard}", "${azahar}", "ExternalDisplay", "stickClicks", "freeKey",
                        "/data/data/", "/storage/emulated/"):
                with self.subTest(profile=name, bad=bad):
                    self.assertNotIn(bad, blob)
            for rule in p.get("provision", []):
                with self.subTest(profile=name, file=rule.get("file")):
                    self.assertNotIn("always", rule)
                    self.assertNotIn("requires", rule)

    def test_ppsspp_provision_is_controls_only(self):
        # Slice 4's non-leak pin: Linux PPSSPP gets the F-key binds in its own controls.ini,
        # never the shared ppsspp.ini ExternalDisplay rule.
        rules = self.profiles["ppsspp.json"]["provision"]
        self.assertEqual([r["file"] for r in rules],
                         ["/storage/.config/ppsspp/PSP/SYSTEM/controls.ini"])
        self.assertNotIn("template", rules[0])   # PPSSPP's own defaults until it writes the file

    def test_scummvm_quick_slot_9_reaches_linux(self):
        # m64hk53's ScummVM half: Alt+9 saves, Ctrl+9 loads (quick slot 9), with the note.
        # The Linux overlay only adds "menu", so these flow from the shared profile; padd's
        # router delivering them is hotkey_router_test's.
        p = self.profiles["scummvm.json"]
        self.assertEqual(p["actions"]["save_state"], {"driver": "key", "key": "9", "mods": ["ALT"]})
        self.assertEqual(p["actions"]["load_state"], {"driver": "key", "key": "9", "mods": ["CTRL"]})
        self.assertIn("quick save slot 9", p["note"])
        self.assertNotIn("provision", p)

    def test_retroarch_cfg_is_made_before_the_first_game(self):
        # Slice 3: the launch-time run (hotkeyLaunchRoot) can make retroarch.cfg with the
        # binds; a partial cfg is RetroArch's normal override form. Flycast's and PPSSPP's
        # files are deliberately not made (the shipped /etc mapping, PPSSPP's defaults).
        rule, = self.profiles["retroarch.json"]["provision"]
        self.assertIs(rule["mkdir"], True)
        self.assertTrue(rule["template"].startswith("#"))

    def test_no_shared_profile_has_menu_row(self):
        # Android's Quick Menu has no "<Emulator> Menu" row: Back opens an app's menu there. Only a
        # Linux file may ask for it (NanoQuickEmuMenu.h reads it from the merged profile).
        for f in sorted(BASE.glob("*.json")):
            with self.subTest(profile=f.name):
                self.assertNotIn("menu_row", json.loads(f.read_text(encoding="utf-8")))

    def test_every_menu_row_has_a_menu_action(self):
        for name, p in self.profiles.items():
            if "menu_row" in p:
                with self.subTest(profile=name):
                    self.assertIs(p["menu_row"], True)
                    self.assertIsInstance(p["actions"].get("menu"), dict)

    def test_every_action_has_a_driver(self):
        for name, p in self.profiles.items():
            for action, a in p["actions"].items():
                with self.subTest(profile=name, action=action):
                    self.assertIn("driver", a)

    def test_the_tool_checks_the_shipped_files(self):
        self.assertEqual(hp.main(["--base", str(BASE), "--linux", str(OVERLAY), "--check"]), 0)
        with tempfile.TemporaryDirectory() as out:
            self.assertEqual(hp.main(["--base", str(BASE), "--linux", str(OVERLAY), "--out", out]), 0)
            self.assertEqual(sorted(os.listdir(out)), sorted(self.profiles))


class MergeRules(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name) / "base"
        self.linux = self.base / "linux"
        self.linux.mkdir(parents=True)
        _write(self.base, "emu.json", {
            "id": "emu", "name": "Emu", "packages": ["com.emu"],
            "actions": {"quit": {"driver": "force_stop"}, "save_state": {"driver": "keyevent", "keys": ["F2"]}},
            "provision": [{"file": "/data/emu.ini", "format": "ini", "mode": "add"}],
        })

    def tearDown(self):
        self.tmp.cleanup()

    def test_actions_replace_or_add_and_android_provision_drops(self):
        _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu", "emu-core"],
                                        "actions": {"quit": {"driver": "exit"}, "menu": {"driver": "key", "key": "TAB"}}})
        p = hp.build(str(self.base), str(self.linux))["emu.json"]
        self.assertEqual(p["actions"]["quit"], {"driver": "exit"})
        self.assertEqual(p["actions"]["save_state"]["keys"], ["F2"])  # kept from the shared file
        self.assertIn("menu", p["actions"])
        self.assertNotIn("provision", p)
        self.assertEqual(p["definitions"], ["emu", "emu-core"])
        self.assertEqual(p["packages"], ["com.emu"])

    def test_linux_provision_replaces_the_shared(self):
        rule = {"file": "/storage/.config/emu.ini", "format": "ini", "mode": "add"}
        _write(self.linux, "emu.json", {"id": "emu", "provision": [rule]})
        self.assertEqual(hp.build(str(self.base), str(self.linux))["emu.json"]["provision"], [rule])

    def test_a_linux_only_profile_needs_a_name(self):
        _write(self.linux, "solo.json", {"id": "solo", "actions": {}})
        with self.assertRaises(hp.Error):
            hp.build(str(self.base), str(self.linux))
        _write(self.linux, "solo.json", {"id": "solo", "name": "Solo", "actions": {}})
        self.assertEqual(hp.build(str(self.base), str(self.linux))["solo.json"]["name"], "Solo")

    def test_bad_files_are_refused(self):
        for bad in ({"id": "emu", "packages": ["x"]},                    # an unknown member
                    {"id": "emu", "actions": {"quit": {"keys": []}}},    # an action with no driver
                    {"id": "emu", "definitions": "emu"},                 # not a list
                    {"id": "other"}):                                    # not named for its id
            with self.subTest(bad=bad):
                _write(self.linux, "emu.json", bad)
                with self.assertRaises(hp.Error):
                    hp.build(str(self.base), str(self.linux))

    # The Quick Menu's "<Emulator> Menu" row (parity item 21, nano/NanoQuickEmuMenu.h): menu_row is
    # Linux's, a boolean, and needs a menu action to run.
    def test_menu_row_with_a_menu_action_is_kept(self):
        _write(self.linux, "emu.json", {"id": "emu", "menu_row": True,
                                        "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}})
        p = hp.build(str(self.base), str(self.linux))["emu.json"]
        self.assertIs(p["menu_row"], True)
        self.assertEqual(p["actions"]["menu"], {"driver": "key", "key": "ESCAPE"})

    def test_menu_row_may_use_the_shared_menu_action(self):
        _write(self.base, "emu.json", {"id": "emu", "name": "Emu", "packages": ["com.emu"],
                                       "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}})
        _write(self.linux, "emu.json", {"id": "emu", "menu_row": True})
        self.assertIs(hp.build(str(self.base), str(self.linux))["emu.json"]["menu_row"], True)

    def test_menu_row_false_is_left_out(self):
        _write(self.linux, "emu.json", {"id": "emu", "menu_row": False})
        self.assertNotIn("menu_row", hp.build(str(self.base), str(self.linux))["emu.json"])

    def test_menu_row_without_a_menu_action_is_refused(self):
        _write(self.linux, "emu.json", {"id": "emu", "menu_row": True})
        with self.assertRaisesRegex(hp.Error, "menu_row"):
            hp.build(str(self.base), str(self.linux))
        _write(self.linux, "emu.json", {"id": "emu", "menu_row": True, "actions": {"quit": {"driver": "exit"}}})
        with self.assertRaisesRegex(hp.Error, "menu_row"):
            hp.build(str(self.base), str(self.linux))

    def test_menu_row_that_is_not_a_boolean_is_refused(self):
        for bad in ("true", 1, 0, [], {}):
            with self.subTest(bad=bad):
                _write(self.linux, "emu.json", {"id": "emu", "menu_row": bad,
                                                "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}})
                with self.assertRaisesRegex(hp.Error, "menu_row"):
                    hp.build(str(self.base), str(self.linux))

    def test_menu_row_in_a_shared_profile_is_refused(self):
        _write(self.base, "emu.json", {"id": "emu", "name": "Emu", "packages": ["com.emu"], "menu_row": True,
                                       "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}})
        _write(self.linux, "emu.json", {"id": "emu"})
        with self.assertRaisesRegex(hp.Error, "menu_row"):
            hp.build(str(self.base), str(self.linux))

    def test_a_definition_is_served_once(self):
        _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu"]})
        _write(self.linux, "solo.json", {"id": "solo", "name": "Solo", "definitions": ["emu"]})
        with self.assertRaises(hp.Error):
            hp.build(str(self.base), str(self.linux))


# SDL scancodes (USB HID usages) of the keys the standalones' profiles name.
SDL_SCANCODE = {f"F{n}": 57 + n for n in range(1, 13)} | {"TAB": 43, "SPACE": 44}


class Standalones(unittest.TestCase):
    """W40-D2c (DECISIONS.md CU-W40-D2-5): Flycast's shipped keyboard mapping and Mupen64Plus' own keys."""

    def setUp(self):
        self.profiles = hp.build(str(BASE), str(OVERLAY))

    def flycast_binds(self):
        text = (LINUX / "package" / "flycast" / "SDL_Keyboard.cfg").read_text(encoding="utf-8")
        binds = {}
        for line in text.splitlines():
            if line.startswith("bind"):
                code, option = line.split("=", 1)[1].strip().split(":")
                binds.setdefault(option, []).append(int(code))
        return text, binds

    def test_flycasts_shipped_mapping_binds_the_profiles_keys(self):
        text, binds = self.flycast_binds()
        self.assertIn("version = 4", text)
        p = self.profiles["flycast.json"]
        for action, option in (("save_state", "btn_quick_save"), ("load_state", "btn_jump_state"),
                               ("fast_forward", "btn_fforward"), ("menu", "btn_menu")):
            with self.subTest(action=action):
                self.assertEqual(binds.get(option), [SDL_SCANCODE[p["actions"][action]["key"]]])
        # Flycast keeps one key per action: each option once.
        self.assertTrue(all(len(codes) == 1 for codes in binds.values()), binds)

    def test_nano_adds_the_same_binds_to_a_users_own_mapping(self):
        _, binds = self.flycast_binds()
        rule, = self.profiles["flycast.json"]["provision"]
        self.assertEqual(rule["format"], "flycast_mapping")
        self.assertNotIn("template", rule)   # the user's own file only; the image's is /etc/flycast's
        for bind in rule["binds"]:
            code, option = bind.split(":")
            self.assertEqual(binds[option], [int(code)])
        mk = (LINUX / "package" / "flycast" / "flycast.mk").read_text(encoding="utf-8")
        self.assertIn("$(TARGET_DIR)/etc/flycast/mappings/SDL_Keyboard.cfg", mk)

    def test_mupen64plus_uses_its_own_default_keys(self):
        # mupen64plus-core 2.6.0's eventloop.c defaults: Save State F5, Load State F7, Fast Forward F
        # held (released on key up).
        a = self.profiles["mupen64plus-fz.json"]["actions"]
        self.assertEqual(a["save_state"], {"driver": "key", "key": "F5"})
        self.assertEqual(a["load_state"], {"driver": "key", "key": "F7"})
        self.assertEqual(a["fast_forward"], {"driver": "key_hold", "key": "F"})


class Packaging(unittest.TestCase):
    def test_build_sh_archives_the_profiles(self):
        text = (LINUX / "build.sh").read_text(encoding="utf-8")
        self.assertIn("archive thimsy-hotkeys hotkeys mods/hotkeys\n", text)

    def test_the_package_runs_the_tool(self):
        mk = (LINUX / "package" / "thimsy-hotkeys" / "thimsy-hotkeys.mk").read_text(encoding="utf-8")
        self.assertIn("tools/hotkey_profiles.py", mk)
        self.assertIn("/usr/share/thimsy/hotkeys", mk)
        frag = (LINUX / "configs" / "fragments" / "features" / "emu-defs.fragment").read_text(encoding="utf-8")
        self.assertIn("BR2_PACKAGE_THIMSY_HOTKEYS=y", frag)

    def test_android_never_reads_the_linux_folder(self):
        script = (REPO / "mods" / "55-hotkeys.sh").read_text(encoding="utf-8")
        self.assertIn('"$MODS"/hotkeys/*.json', script)
        self.assertNotIn("hotkeys/linux", script)
        self.assertNotIn("-r", [w for line in script.splitlines() if "hotkeys" in line for w in line.split()])


if __name__ == "__main__":
    unittest.main()
