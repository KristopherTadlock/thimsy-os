# SPDX-License-Identifier: MIT
"""parity-03: every pack-in game whose system a shipped definition lists has an
installed default emulator on every tier, so no pack-in ends in "The game did
not start" on a fresh Linux home.

The effective default is Emulators.cpp's imageDefaultsFor modelled over the
shipped definitions with "installed" read from the tier's build-time
defconfig (features fragments merged): a core default counts when
BR2_PACKAGE_LIBRETRO_<CORE> is selected, a standalone default when its
package is. Ordering: device-specific, then RetroArch's definition, then
file order (no pack-in system has a device-specific default today).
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
sys.path.insert(0, str(LINUX / "tools"))

import defconfig  # noqa: E402

# A standalone definition's Buildroot package, where it is not BR2_PACKAGE_<ID>.
PACKAGE_OF = {"portmaster": "BR2_PACKAGE_THIMSY_PORTMASTER"}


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


def effective_defaults(defs, merge):
    """system -> ("core:<name>" | definition id) for the defaults installed in MERGE."""
    picks = {}
    for name in sorted(defs):
        d = defs[name]
        for e in d.get("defaults", []):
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
            rank = ("devices" in e, d["id"] == "retroarch")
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
        # GameCube, Wii and 3DS pack-ins have no Linux emulator definition: they
        # are not listed, so no default is owed for them (FEATURE-GAPS Q-21).
        self.assertEqual(packin_systems() - self.listed, {"gc", "wii", "n3ds"})
        self.assertGreaterEqual(len(want), 20)
        for name, target in self.tree.targets.items():
            if target.kind != "tier":
                continue
            defaults = effective_defaults(self.defs, self.tree.merge(name, features=True))
            with self.subTest(target=name):
                for system in sorted(want):
                    self.assertIn(system, defaults,
                                  "%s has a pack-in game but no installed default" % system)

    def test_the_standalones_are_the_effective_defaults(self):
        # parity-03: the duplicate cores are not shipped, so N64 and Dreamcast
        # default to the standalones; DS to the interim melonDS DS core.
        for name, target in self.tree.targets.items():
            if target.kind != "tier":
                continue
            defaults = effective_defaults(self.defs, self.tree.merge(name, features=True))
            with self.subTest(target=name):
                self.assertEqual(defaults["n64"], "mupen64plus")
                self.assertEqual(defaults["dreamcast"], "flycast")
                self.assertEqual(defaults["nds"], "core:melondsds")
                self.assertEqual(defaults["psp"], "ppsspp")
                self.assertEqual(defaults["scummvm"], "scummvm")


if __name__ == "__main__":
    unittest.main()
