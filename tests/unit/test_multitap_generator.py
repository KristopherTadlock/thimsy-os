"""padmerge56 M8: the RetroArch multitap table generator is deterministic -
byte-identical output whatever order the filesystem or adapters file lists
things in, duplicate games merged, ambiguous .dat basenames refused.
(Q12 landed 2026-12-20: adapters filled from core sources, coverage in
the generated table; see the shipped-table checks in test_padmerge56.)"""
import importlib.util
import json
import pathlib
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location(
    "generate_multitap", ROOT / "tools/retroarch-multitap/generate_multitap.py")
gen = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gen)

DAT = """game (
    name "Zeta Party"
    users 4
)
game (
    name "Alpha Duo"
    users 2
)
game (
    name "Zeta Party"
    users 3
)
game (
    name "Mid Quartet"
    users "4"
)
"""


def adapters(order=("snes", "psx")):
    all_adapters = {
        "snes": {"dat": "snes.dat", "core": "snes9x",
                 "adapter": {"remap": {"input_libretro_device_p2": "257",
                                       "input_libretro_device_p1": "257"},
                             "options": {}}},
        "psx": {"dat": "psx.dat", "core": "pcsx",
                "adapter": {"remap": {}, "options": {"multitap": "enabled"}}},
    }
    return {k: all_adapters[k] for k in order}


class MultitapGenerator(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.db = pathlib.Path(self.tmp.name)
        (self.db / "snes.dat").write_text(DAT)
        (self.db / "psx.dat").write_text(DAT)

    def tearDown(self):
        self.tmp.cleanup()

    def test_deterministic_and_merged(self):
        a = gen.generate(str(self.db), adapters())
        b = gen.generate(str(self.db), adapters(("psx", "snes")))
        self.assertEqual(json.dumps(a, sort_keys=True), json.dumps(b, sort_keys=True))
        zeta = [r for r in a if r["game"] == "Zeta Party" and r["system"] == "snes"]
        self.assertEqual(len(zeta), 1)          # duplicate entries merged
        self.assertEqual(zeta[0]["users"], 4)   # at the highest count
        self.assertFalse(any(r["game"] == "Alpha Duo" for r in a))  # users < 3
        self.assertEqual([(r["system"], r["game"]) for r in a],
                         sorted((r["system"], r["game"]) for r in a))

    def test_ambiguous_dat_refused(self):
        sub = self.db / "elsewhere"
        sub.mkdir()
        (sub / "snes.dat").write_text(DAT)
        with self.assertRaises(SystemExit):
            gen.generate(str(self.db), adapters())

    def test_comment_name_and_relative_dat_and_variants(self):
        # metadat/maxusers shape: name in comment, dat as a relative path,
        # adapter variant chosen by users.
        sub = self.db / "metadat" / "maxusers"
        sub.mkdir(parents=True)
        (sub / "sys.dat").write_text(
            'game (\n comment "Four Game"\n users 4\n)\n'
            'game (\n comment "Eight Game"\n users 8\n)\n')
        adapters = {"snes": {"dat": "metadat/maxusers/sys.dat", "core": "Snes9x",
                             "adapters": [
                                 {"min_users": 3, "remap": {"input_libretro_device_p2": "257"}, "options": {}},
                                 {"min_users": 6, "remap": {"input_libretro_device_p1": "257", "input_libretro_device_p2": "257"}, "options": {}}]}}
        rows, coverage = gen.generate_with_coverage(str(self.db), adapters)
        by_game = {r["game"]: r for r in rows}
        self.assertEqual(set(by_game["Four Game"]["remap"]), {"input_libretro_device_p2"})
        self.assertEqual(set(by_game["Eight Game"]["remap"]),
                         {"input_libretro_device_p1", "input_libretro_device_p2"})
        self.assertEqual(coverage["snes"]["rows"], 2)
        self.assertEqual(coverage["snes"]["entries_with_users"], 2)

    def test_excluded_system_is_explicit_zero(self):
        adapters = {"pce": {"dat": "snes.dat", "core": "Beetle PCE Fast",
                            "adapter": None, "excluded": "multitap always on"}}
        rows, coverage = gen.generate_with_coverage(str(self.db), adapters)
        self.assertEqual(rows, [])
        self.assertEqual(coverage["pce"]["excluded"], "multitap always on")

    def test_no_applicable_variant_refused(self):
        # Round-1 review: a 3-user game with only a min_users 6 variant
        # must not silently take that variant.
        bad = {"snes": {"dat": "snes.dat", "core": "snes9x",
                        "adapters": [{"min_users": 6,
                                      "remap": {"input_libretro_device_p2": "257"},
                                      "options": {}}]}}
        with self.assertRaises(SystemExit):
            gen.generate(str(self.db), bad)

    def test_duplicate_min_users_refused(self):
        bad = {"snes": {"dat": "snes.dat", "core": "snes9x",
                        "adapters": [
                            {"min_users": 3, "remap": {"a": "1"}, "options": {}},
                            {"min_users": 3, "remap": {"b": "2"}, "options": {}}]}}
        with self.assertRaises(SystemExit):
            gen.generate(str(self.db), bad)

    def test_description_fields_and_escapes(self):
        # name/users inside a description string are not the entry's
        # fields; \\ and \\" in a name unescape.
        games = gen.dat_games(
            'game (\n name "A\\\\B \\"C\\""\n users 4\n'
            ' description "users 9 and name \\"Nope\\""\n)\n')
        self.assertEqual(games, [('A\\B "C"', 4)])

    def test_unfilled_adapter_refused(self):
        bad = {"snes": {"dat": "snes.dat", "core": "snes9x", "adapter": {}}}
        with self.assertRaises(SystemExit):
            gen.generate(str(self.db), bad)


if __name__ == "__main__":
    unittest.main()
