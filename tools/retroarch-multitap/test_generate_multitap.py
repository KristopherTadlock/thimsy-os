#!/usr/bin/env python3
"""Unit tests for generate_multitap.py (design T-N19, generator half).

Run: python3 -m unittest test_generate_multitap (from this folder).
The adapter values here are fixture values, not a core's real device ids.
"""

import json
import os
import tempfile
import unittest

import generate_multitap as gm

DAT = """
clrmamepro (
    name "Fixture - System"
)

game (
    name "Two Player Game (USA)"
    users 2
)

game (
    name "Four Player Game (USA)"
    users "4"
)

game (
    users 3
    name "Three Player \\"Quoted\\" Game"
)

game (
    name "No Users Field"
)
"""


class GenerateTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        with open(os.path.join(self.dir, "Fixture.dat"), "w") as f:
            f.write(DAT)
        self.adapters = {
            "snes": {
                "dat": "Fixture.dat",
                "core": "Fixture Core",
                "adapter": {"remap": {"input_libretro_device_p2": "257"},
                            "options": {}},
            },
            "psx": {
                "dat": "Fixture.dat",
                "core": "Fixture PSX",
                "adapter": {"remap": {},
                            "options": {"fixture_multitap": "enabled"}},
            },
        }

    def test_users_3_and_up_only(self):
        rows = gm.generate(self.dir, self.adapters)
        games = [(r["system"], r["game"], r["users"]) for r in rows]
        self.assertEqual(games, [
            ("psx", "Four Player Game (USA)", 4),
            ("psx", 'Three Player "Quoted" Game', 3),
            ("snes", "Four Player Game (USA)", 4),
            ("snes", 'Three Player "Quoted" Game', 3),
        ])

    def test_remap_and_options_rows(self):
        rows = gm.generate(self.dir, self.adapters)
        snes = [r for r in rows if r["system"] == "snes"][0]
        psx = [r for r in rows if r["system"] == "psx"][0]
        self.assertEqual(snes["remap"], {"input_libretro_device_p2": "257"})
        self.assertEqual(snes["options"], {})
        self.assertEqual(psx["options"], {"fixture_multitap": "enabled"})

    def test_unfilled_adapter_fails_closed(self):
        adapters = {"snes": {"dat": "Fixture.dat", "core": "C",
                             "adapter": {"remap": {}, "options": {}}}}
        with self.assertRaises(SystemExit):
            gm.generate(self.dir, adapters)

    def test_missing_dat_fails(self):
        adapters = {"snes": {"dat": "Nope.dat", "core": "C",
                             "adapter": {"remap": {"k": "v"}, "options": {}}}}
        with self.assertRaises(SystemExit):
            gm.generate(self.dir, adapters)

    def test_shipped_adapters_are_filled(self):
        # Phase 7 read each core (2026-12-20): every system has adapter
        # variants or an explicit exclusion, never an empty guess.
        here = os.path.dirname(os.path.abspath(__file__))
        with open(os.path.join(here, "adapters.json")) as f:
            systems = json.load(f)["systems"]
        for name, spec in systems.items():
            if spec.get("adapter") is None and "adapters" not in spec:
                self.assertTrue(spec.get("excluded"), name)
            else:
                for v in spec["adapters"]:
                    self.assertTrue(v["remap"] or v["options"], name)


if __name__ == "__main__":
    unittest.main()
