# SPDX-License-Identifier: MIT
"""parity-03: every pack-in game whose system a shipped definition lists has an
installed default emulator on every tier, so no pack-in ends in "The game did
not start" on a fresh Linux home.

The effective default is Emulators.cpp's imageDefaultsFor modelled over the
shipped definitions with "installed" read from the tier's build-time
defconfig (features fragments merged): a core default counts when
BR2_PACKAGE_LIBRETRO_<CORE> is selected, a standalone default when its
package is. Ordering: RetroArch's definition, then file order.

A pack-in's default must hold on every device a tier serves. The tiers do
not say which families they serve, so a default counts here only when it
holds on every Linux family (test_emulator_defs.FAMILIES): an entry with
its own devices block, a definition hidden on some family (visibleOn), and
a core some definition hides on some family (coreHiddenOn) are left out.

That a selected package puts its program where the definition looks is checked on
each card's root (post-image.d/lib/emulators_check.py); RootCheckTest tests that check.
"""
from __future__ import annotations

import io
import json
import re
import shutil
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
REPO = LINUX.parent
sys.path.insert(0, str(LINUX / "tools"))
sys.path.insert(0, str(LINUX / "board" / "common" / "post-image.d" / "lib"))

import defconfig  # noqa: E402
import emulators_check  # noqa: E402


def _load_rules():
    # test_emulator_defs' models of NanoEmuDefs' visibleOn and Emulators.cpp's coreHiddenOn, loaded
    # under a private name so its test cases are not collected twice.
    import importlib.util
    spec = importlib.util.spec_from_file_location("_emulator_def_rules", str(HERE / "test_emulator_defs.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


RULES = _load_rules()

# A standalone definition's Buildroot package, where it is not BR2_PACKAGE_<ID>.
PACKAGE_OF = {"portmaster": "BR2_PACKAGE_THIMSY_PORTMASTER", "portmaster-gui": "BR2_PACKAGE_THIMSY_PORTMASTER",
              "cog": "BR2_PACKAGE_THIMSY_COG"}


def packin_systems():
    """Systems with a pack-in game in mods/bundled-roms.txt (not folder-only)."""
    out = set()
    for line in (REPO / "mods" / "bundled-roms.txt").read_text(encoding="utf-8").splitlines():
        m = re.match(r"^(?:add|upstream|tree|local)\s+([^/\s]+)/", line)
        if m:
            out.add(m.group(1))
    return out


def definitions():
    out = {}
    for p in sorted((REPO / "mods" / "emulators").glob("*.json")):
        d = json.loads(p.read_text(encoding="utf-8"))
        out[d["id"]] = d
    return out


def everywhere(defs, d, entry):
    """The default ENTRY of definition D holds on every Linux family: no devices block of its
    own, D shown on every family, and its core (if any) hidden on none."""
    if "devices" in entry:
        return False
    for family, ram in RULES.FAMILIES.items():
        if not RULES.visible(d.get("devices"), family, ram):
            return False
        if "core" in entry and RULES.core_hidden(defs, entry["core"], family, ram):
            return False
    return True


def effective_defaults(defs, merge):
    """system -> ("core:<name>" | definition id) for the defaults installed in MERGE that hold on
    every Linux family (everywhere)."""
    picks = {}
    for name in sorted(defs):
        d = defs[name]
        for e in d.get("defaults", []):
            if not everywhere(defs, d, e):
                continue
            if "core" in e:
                if not merge.is_y("BR2_PACKAGE_LIBRETRO_" + e["core"].upper()):
                    continue
                value = "core:" + e["core"]
            else:
                symbol = PACKAGE_OF.get(d["id"],
                                        "BR2_PACKAGE_" + d["id"].upper().replace("-", "_"))
                if not merge.is_y(symbol):
                    continue
                value = d["id"]
            rank = d["id"] == "retroarch"
            system = e["system"].lower()
            if system not in picks or rank > picks[system][1]:
                picks[system] = (value, rank)
    return {s: v for s, (v, _) in picks.items()}


class DefaultsInstalledTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tree = defconfig.Tree(LINUX)
        cls.defs = definitions()
        cls.listed = set()
        for d in cls.defs.values():
            cls.listed.update(d.get("systems", []))

    def test_every_packin_system_has_an_installed_default_on_every_tier(self):
        want = packin_systems() & self.listed
        # GameCube and Wii pack-ins have no Linux emulator definition: they
        # are not listed, so no default is owed for them (FEATURE-GAPS Q-21).
        self.assertEqual(packin_systems() - self.listed, {"gc", "wii"})
        # 3DS has its default on RK3566 alone (Pocket Native, CU-POCKET-NATIVE-3), so none on every family.
        want.discard("n3ds")
        self.assertGreaterEqual(len(want), 20)
        for name, target in self.tree.targets.items():
            if target.kind != "tier":
                continue
            defaults = effective_defaults(self.defs, self.tree.merge(name, features=True))
            with self.subTest(target=name):
                for system in sorted(want):
                    self.assertIn(system, defaults,
                                  "%s has a pack-in game but no installed default" % system)

    def test_the_shipped_table_is_the_image(self):
        # fixtures/shipped-emulators.json says which cores the image has, and the tests that read it
        # (test_emulator_defs.py, Nano's emulators_test.cpp) take every definition's program as installed.
        for name, target in self.tree.targets.items():
            if target.kind != "tier":
                continue
            merge = self.tree.merge(name, features=True)
            cores = {core for package, core in RULES.packaged_cores().items()
                     if merge.is_y("BR2_PACKAGE_" + package.upper().replace("-", "_"))}
            with self.subTest(target=name):
                self.assertEqual(cores, set(RULES.SHIPPED["cores"]))
                for d in self.defs.values():
                    if d["kind"] != "retroarch" or d["id"] == "retroarch":
                        self.assertTrue(merge.is_y(PACKAGE_OF.get(
                            d["id"], "BR2_PACKAGE_" + d["id"].upper().replace("-", "_"))), d["id"])

    def test_a_device_specific_default_does_not_count(self):
        # A default that holds only on some families is no default for a tier's other devices:
        # an entry's own devices block, a definition hidden on some family, a core hidden there.
        merge = _AllSelected()
        defs = {"retroarch": {"id": "retroarch", "launch": {"linux": [{"core": "x"}]}, "defaults": [
                    {"system": "saturn", "core": "mednafen_saturn", "devices": {"families": ["rk3588"]}},
                    {"system": "psx", "core": "mednafen_psx_hw"},
                    {"system": "nes", "core": "fceumm"}]},
                "mednafen-psx-hw": {"id": "mednafen-psx-hw", "devices": {"not_families": ["rk3566"]},
                                    "launch": {"linux": [{"core": "mednafen_psx_hw"}]}},
                "ppsspp": {"id": "ppsspp", "devices": {"not_families": ["rk3326"]},
                           "defaults": [{"system": "psp"}]}}
        self.assertEqual(effective_defaults(defs, merge), {"nes": "core:fceumm"})

    def test_the_standalones_are_the_effective_defaults(self):
        # parity-03: the duplicate cores are not shipped, so Dreamcast defaults to
        # the standalone; DS to SeedlessDS (parity-17), N64 and 64DD to Joey64
        # (CU-JOEY64-LINUX-2).
        for name, target in self.tree.targets.items():
            if target.kind != "tier":
                continue
            defaults = effective_defaults(self.defs, self.tree.merge(name, features=True))
            with self.subTest(target=name):
                self.assertEqual(defaults["n64"], "joey64")
                self.assertEqual(defaults["n64dd"], "joey64")
                self.assertEqual(defaults["dreamcast"], "flycast")
                self.assertEqual(defaults["nds"], "seedlessds")
                self.assertEqual(defaults["psp"], "ppsspp")
                self.assertEqual(defaults["scummvm"], "scummvm")


class RootCheckTest(unittest.TestCase):
    """emulators_check.py on a root with the shipped definitions and everything they start."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="emulators-check-")
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.defs = self.root / "usr/share/thimsy/emulators"
        shutil.copytree(REPO / "mods" / "emulators", self.defs)
        for d in definitions().values():
            for e in d["launch"]["linux"]:
                self.put(e["argv"][0])
        for core in RULES.SHIPPED["cores"]:
            self.put("/usr/lib/libretro/%s_libretro.so" % core.lower())   # DoubleCherryGB's link (CU-CORES-13)

    def put(self, path):
        p = self.root / path.lstrip("/")
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(b"program\n")
        p.chmod(0o755)

    def check(self, *args):
        out = io.StringIO()
        with redirect_stdout(out), redirect_stderr(out):
            rc = emulators_check.main(["emulators_check.py", str(self.root), *args])
        return rc, [line.replace("emulators_check: ", "", 1) for line in out.getvalue().splitlines()]

    def test_the_shipped_set_is_complete(self):
        # Also without the cores RetroArch's definition names for Dreamcast, Naomi and Atomiswave: Flycast
        # is there for them.
        self.assertFalse((self.root / "usr/lib/libretro/flycast_libretro.so").exists())
        self.assertEqual(self.check(), (0, ["every definition's emulator is there"]))

    def test_a_program_under_another_name(self):
        (self.root / "usr/bin/ppsspp").rename(self.root / "usr/bin/PPSSPPSDL")
        self.assertEqual(self.check(), (1, ["missing: /usr/bin/ppsspp (ppsspp.json's program)"]))

    def test_a_default_with_nothing_in_its_place(self):
        (self.root / "usr/lib/libretro/fceumm_libretro.so").unlink()
        (self.root / "usr/bin/flycast").unlink()
        rc, said = self.check()
        self.assertEqual(rc, 1)
        self.assertIn("missing: /usr/lib/libretro/fceumm_libretro.so (the default core of nes)", said)
        self.assertIn("missing: /usr/bin/flycast (flycast.json's program)", said)
        self.assertIn("missing: /usr/lib/libretro/flycast_libretro.so (the default core of dreamcast)", said)

    def test_a_core_with_a_definition_of_its_own(self):
        (self.root / "usr/lib/libretro/swanstation_libretro.so").unlink()
        self.assertEqual(self.check(), (1, [
            "missing: /usr/lib/libretro/swanstation_libretro.so (swanstation.json's core)"]))

    def test_programs_on_the_games_drive(self):
        """linux/docs/programs.md 3.2: a program or core is in the system or in one entry of the list."""
        away = ["/usr/bin/ppsspp", "/usr/bin/flycast", "/usr/lib/libretro/fceumm_libretro.so",
                "/usr/lib/libretro/swanstation_libretro.so"]
        for path in away:
            (self.root / path.lstrip("/")).unlink()
        listed = Path(self.tmp.name) / "programs.json"

        def with_list(*provides):
            listed.write_text(json.dumps({"format": 1, "programs": [
                {"id": "p%d" % i, "provides": list(p)} for i, p in enumerate(provides)]}), encoding="utf-8")
            return self.check("--programs", str(listed))

        self.assertEqual(with_list(away[:1], away[1:], []), (0, ["every definition's emulator is there"]))
        self.assertEqual(with_list(away[1:]), (1, ["missing: /usr/bin/ppsspp (ppsspp.json's program)"]))
        self.assertEqual(with_list(away[:3]), (1, [
            "missing: /usr/lib/libretro/swanstation_libretro.so (swanstation.json's core)"]))
        self.assertEqual(with_list(away, away[:1]), (1, ["missing: /usr/bin/ppsspp (in 2 programs of the list)"]))
        self.put("/usr/bin/flycast")
        self.assertEqual(with_list(away), (1, ["missing: /usr/bin/flycast (in the list and in the root)"]))
        self.assertEqual(self.check("--other", str(listed))[0], 2)

    def test_a_root_without_definitions(self):
        shutil.rmtree(self.defs)
        self.assertEqual(self.check()[0], 0)


class _AllSelected:
    """A merge with every package selected."""

    @staticmethod
    def is_y(symbol):
        return True


if __name__ == "__main__":
    unittest.main()
