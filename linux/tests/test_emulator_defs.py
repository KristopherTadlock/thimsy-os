# SPDX-License-Identifier: MIT
"""The shipped emulator definitions (mods/emulators/*.json, CU-EMU-DEFS) against their schema
(linux/schema/emulator-def.schema.json) and the rules nano/NanoEmuDefs.cpp adds, and the
image's packaging of them and of DraStic.

The schema is checked with thimsy-import's draft-07 subset validator (devicejson.py), as the card
contract's schemas are. The rules a schema cannot say are restated here from NanoEmuDefs.h, so a
shipped file that Nano would refuse fails before any build: one libretro frontend, argv[0] absolute
with no placeholder, known placeholders only, absolute paths with no '.' or '..' part, an id that
matches the file name, no package claimed twice, and systems for every definition Linux runs.

Standard library only. Nothing here builds or runs a program.

    py -3.12 -B -I -m unittest discover -s tests -t . -p test_emulator_defs.py   (from linux/)
"""
from __future__ import annotations

import json
import re
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
REPO = LINUX.parent
DEFS = REPO / "mods" / "emulators"
SCHEMA = LINUX / "schema" / "emulator-def.schema.json"
EMULATORS_CPP = REPO / "nano" / "platform" / "linux" / "Emulators.cpp"
DRASTIC = LINUX / "package" / "drastic"
FEATURES = LINUX / "configs" / "fragments" / "features"

sys.path.insert(0, str(LINUX / "tools" / "thimsy-import"))
from thimsy_import import devicejson  # noqa: E402

PLACEHOLDERS = {"file.path", "file.dir", "file.name", "file.stem", "file.content", "core.path", "home", "config",
                "append", "card"}
PLACEHOLDER = re.compile(r"\{([^{}]*)\}")


def load(path: Path):
    return json.loads(path.read_text(encoding="utf-8"))


def definitions():
    return {p.stem: load(p) for p in sorted(DEFS.glob("*.json"))}


def good_path(p: str) -> bool:
    """NanoEmuDefs' validPath: absolute (or led by a placeholder), no '.', '..' or empty part."""
    if not p or not (p.startswith("/") or p.startswith("{")):
        return False
    parts = p[1:].split("/") if p.startswith("/") else p.split("/")
    for i, part in enumerate(parts):
        if part in (".", ".."):
            return False
        if part == "" and i != len(parts) - 1:
            return False
    return True


class SchemaTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.schema = load(SCHEMA)
        cls.defs = definitions()

    def test_the_package_ships_its_five(self):
        self.assertEqual(sorted(self.defs), ["drastic", "portmaster", "ppsspp", "retroarch", "scummvm"])

    def test_each_matches_the_schema(self):
        for name, d in self.defs.items():
            with self.subTest(definition=name):
                self.assertEqual(devicejson.validate(d, self.schema), [])

    def test_the_schema_refuses(self):
        base = self.defs["ppsspp"]

        def bad(change, why):
            d = json.loads(json.dumps(base))
            change(d)
            with self.subTest(why=why):
                self.assertTrue(devicejson.validate(d, self.schema), "accepted: " + why)

        bad(lambda d: d.update(schema=2), "a newer schema")
        bad(lambda d: d.update(kind="emulator"), "an unknown kind")
        bad(lambda d: d.update(id="PPSSPP"), "an id in capitals")
        bad(lambda d: d["launch"]["linux"][0].update(shell=True), "an unknown entry key")
        bad(lambda d: d["launch"]["linux"][0].update(hook="inject"), "an unknown hook")
        bad(lambda d: d["launch"]["linux"][0].update(first_frame_timeout_s=0), "no wait for the first frame")
        bad(lambda d: d["launch"]["linux"][0].update(close={"step": "key", "key": "ESC"}), "a key not named KEY_")
        bad(lambda d: d["bios"].append({"slot": "dolphin", "dir": "/storage/x"}), "a slot the installer lacks")
        bad(lambda d: d.update(extensions="core_list"), "extensions neither a list nor core_info")


class RulesTest(unittest.TestCase):
    """The rules NanoEmuDefs.cpp checks that the schema cannot."""

    @classmethod
    def setUpClass(cls):
        cls.defs = definitions()

    def test_ids_match_their_files(self):
        for name, d in self.defs.items():
            self.assertEqual(d["id"], name)

    def test_one_libretro_frontend(self):
        fronts = [n for n, d in self.defs.items() for e in d.get("launch", {}).get("linux", [])
                  if e.get("frontend") == "libretro"]
        self.assertEqual(fronts, ["retroarch"])
        self.assertEqual(self.defs["retroarch"]["kind"], "retroarch")
        self.assertIn("{core}", self.defs["retroarch"]["launch"]["linux"][0]["core_file"])

    def test_no_package_twice(self):
        seen = {}
        for name, d in self.defs.items():
            for p in d.get("packages", []):
                self.assertNotIn(p, seen, "%s and %s both claim %s" % (seen.get(p), name, p))
                seen[p] = name

    def test_argv_and_placeholders(self):
        for name, d in self.defs.items():
            for e in d.get("launch", {}).get("linux", []):
                with self.subTest(definition=name, entry=e["id"]):
                    argv0 = e["argv"][0]
                    self.assertTrue(argv0.startswith("/") and "{" not in argv0 and good_path(argv0), argv0)
                    texts = list(e["argv"]) + list(e.get("env", {}).values()) + [e.get("cwd", "")]
                    for t in texts:
                        for m in PLACEHOLDER.finditer(t):
                            self.assertIn(m.group(1), PLACEHOLDERS, t)
                        self.assertEqual(t.count("{"), t.count("}"), t)
                    if e.get("cwd"):
                        self.assertTrue(good_path(e["cwd"]), e["cwd"])

    def test_paths(self):
        for name, d in self.defs.items():
            paths = list(d.get("config", {}).values()) + list(d.get("cores", {}).values())
            paths += list(d.get("folders", {}).values())
            for b in d.get("bios", []):
                paths += [b["dir"]] + ([b["no_card_dir"]] if "no_card_dir" in b else [])
            for p in paths:
                with self.subTest(definition=name, path=p):
                    self.assertTrue(good_path(p))
                    for m in PLACEHOLDER.finditer(p):
                        self.assertIn(m.group(1), PLACEHOLDERS)

    def test_what_linux_runs_opens_something(self):
        for name, d in self.defs.items():
            if d.get("launch", {}).get("linux") and d["kind"] != "app":
                self.assertTrue(d.get("systems") or any(e.get("systems") for e in d["launch"]["linux"]), name)

    def test_scummvm_lists_its_games_from_its_settings(self):
        s = self.defs["scummvm"]
        self.assertEqual(s["game_list"], "scummvm_ini")
        self.assertEqual(s["config"]["main"], "/storage/.config/scummvm/scummvm.ini")   # LIBRARY-FORMAT.md 4.19
        self.assertIn("org.scummvm.scummvm", s["packages"])
        self.assertIn("{file.content}", s["launch"]["linux"][0]["argv"])

    def test_drastic_has_its_folders_and_package(self):
        d = self.defs["drastic"]
        self.assertIn("com.dsemu.drastic", d["packages"])   # the DraStic rows and the BIOS slot name it
        self.assertEqual(set(d["folders"]), {"data", "cheats"})
        self.assertEqual([b["slot"] for b in d["bios"]], ["drastic"])

    def test_retroarchs_systems_are_linuxs_default_table(self):
        """CORES moves the default table into the definitions; until then they list the same systems."""
        table = re.findall(r'core\("([a-z0-9]+)", "[a-z0-9_]+"\)', EMULATORS_CPP.read_text(encoding="utf-8"))
        self.assertTrue(table)
        self.assertEqual(sorted(self.defs["retroarch"]["systems"]), sorted(table))

    def test_ports_are_set_aside_in_safe_mode(self):
        self.assertEqual(self.defs["portmaster"]["kind"], "port")   # NanoEmuDefs' safe mode skips kind port


class PackagingTest(unittest.TestCase):
    def test_drastic_package(self):
        mk = (DRASTIC / "drastic.mk").read_text(encoding="utf-8")
        self.assertIn("DRASTIC_LICENSE = Proprietary", mk)
        self.assertIn("DRASTIC_REDISTRIBUTE = NO", mk)
        for installed in ("/usr/share/drastic/drastic;", "/usr/share/drastic/thimsy-drastic.cfg",
                          "/usr/share/drastic/drastic-run"):
            self.assertIn(installed, mk)
        cfg = (DRASTIC / "drastic.cfg").read_text(encoding="utf-8")
        for line in cfg.splitlines():   # drastic-run applies it key by key: "key = value"
            self.assertRegex(line, r"^[a-z0-9_.]+ = \S+$")
        self.assertRegex(cfg, r"(?m)^screen_orientation = \d+$")
        run = (DRASTIC / "drastic-run").read_text(encoding="utf-8")
        self.assertTrue(run.startswith("#!/bin/sh\n"))
        for key in ("persist.gammaos.drastic.data_dir", "persist.gammaos.drastic.cheats_dir"):
            self.assertIn(key, run)   # the DraStic Data and Cheats Folder rows (S-1/drastic)
        self.assertEqual(definitions()["drastic"]["launch"]["linux"][0]["argv"][0], "/usr/share/drastic/drastic-run")
        self.assertTrue((DRASTIC / "Config.in").is_file())
        self.assertTrue((DRASTIC / "drastic.hash").is_file())

    def test_drastic_runs_defaults_are_the_definitions_folders(self):
        """drastic-run keeps its own copy of the definition's default folders (CU-EMU-DEFS-7): the data
        folder is its HOME_DIR, and with no choice the cheats folder is the one inside the data folder."""
        run = (DRASTIC / "drastic-run").read_text(encoding="utf-8")
        folders = definitions()["drastic"]["folders"]
        self.assertRegex(run, r"(?m)^HOME_DIR=" + re.escape(folders["data"]) + "$")
        self.assertEqual(folders["cheats"], folders["data"] + "/cheats")
        self.assertIn("cheats=${data:-$HOME_DIR}/cheats", run)

    def test_drastic_names_no_missing_licence_file(self):
        """legal-info (build.sh --publish) copies each LICENSE_FILES entry and stops on a missing one;
        the archive's licence text is named once it has been looked at (TODO.md, Phase 0)."""
        mk = (DRASTIC / "drastic.mk").read_text(encoding="utf-8")
        self.assertNotRegex(mk, r"(?m)^DRASTIC_LICENSE_FILES = TODO$")

    def test_features_fragments(self):
        drastic = (FEATURES / "drastic.fragment").read_text(encoding="utf-8")
        self.assertIn("BR2_PACKAGE_DRASTIC=y", drastic)
        defs = (FEATURES / "emu-defs.fragment").read_text(encoding="utf-8")
        self.assertIn("BR2_PACKAGE_THIMSY_EMULATORS=y", defs)

    def test_definitions_package_installs_every_file(self):
        mk = (LINUX / "package" / "thimsy-emulators" / "thimsy-emulators.mk").read_text(encoding="utf-8")
        self.assertIn("/usr/share/thimsy/emulators", mk)
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        self.assertRegex(build, r"(?m)^archive thimsy-emulators emulators mods/emulators$")


if __name__ == "__main__":
    unittest.main()
