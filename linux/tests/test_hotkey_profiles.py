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

    def test_a_definition_is_served_once(self):
        _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu"]})
        _write(self.linux, "solo.json", {"id": "solo", "name": "Solo", "definitions": ["emu"]})
        with self.assertRaises(hp.Error):
            hp.build(str(self.base), str(self.linux))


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
