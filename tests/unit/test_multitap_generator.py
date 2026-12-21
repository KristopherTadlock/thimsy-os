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


    def test_shipped_adapters_are_filled(self):
        # Moved from tools/retroarch-multitap/test_generate_multitap.py
        # (review thread 23: it duplicated this file and no suite ran it).
        # Every shipped system has adapter variants or an explicit
        # exclusion, never an empty guess.
        systems = json.loads(
            (ROOT / "tools/retroarch-multitap/adapters.json").read_text())["systems"]
        for name, spec in systems.items():
            if spec.get("adapter") is None and "adapters" not in spec:
                self.assertTrue(spec.get("excluded"), name)
            else:
                for v in spec["adapters"]:
                    self.assertTrue(v["remap"] or v["options"], name)

    def test_deny_alternating(self):
        # Review thread 20: alternating/hotseat titles (base title, any
        # region/revision) get no row; coverage counts the denied.
        (self.db / "snes.dat").write_text(
            'game (\n comment "Pinball Dreams (USA) (Beta 1)"\n users 8\n)\n'
            'game (\n comment "Party Game (USA)"\n users 4\n)\n')
        rows, coverage = gen.generate_with_coverage(
            str(self.db), adapters(), deny_alternating=["Pinball Dreams"])
        self.assertEqual([r["game"] for r in rows if r["system"] == "snes"],
                         ["Party Game (USA)"])
        self.assertEqual(coverage["snes"]["denied_alternating"], 1)
        self.assertEqual(gen.base_title("Pinball Dreams (USA) (Beta 1)"),
                         "Pinball Dreams")

    def test_per_system_deny_and_override(self):
        # Audit 2026-12-21: deny is per system (a title alternating on
        # one system may be simultaneous on another) and an override
        # writes the adapter that game supports, not the system default.
        (self.db / "snes.dat").write_text(
            'game (\n comment "Shared Title (USA)"\n users 4\n)\n'
            'game (\n comment "EA Game (USA)"\n users 4\n)\n')
        rows, coverage = gen.generate_with_coverage(
            str(self.db), adapters(),
            deny_alternating={"genesis": ["Shared Title"]},
            overrides={"snes": {"EA Game": {
                "remap": {"input_libretro_device_p1": "1281"},
                "options": {}}}})
        snes = {r["game"]: r for r in rows if r["system"] == "snes"}
        self.assertIn("Shared Title (USA)", snes)
        self.assertEqual(snes["EA Game (USA)"]["remap"],
                         {"input_libretro_device_p1": "1281"})
        self.assertEqual(coverage["snes"]["denied_alternating"], 0)

    def test_database_commit_recorded(self):
        # Not a git checkout: null, never guessed. A checkout: its HEAD.
        self.assertIsNone(gen.database_commit(str(self.db)))
        import shutil
        import subprocess
        if not shutil.which("git"):
            self.skipTest("git isn't on PATH")
        subprocess.run(["git", "-C", str(self.db), "init", "-q"], check=True)
        subprocess.run(["git", "-C", str(self.db), "-c", "user.email=t@t",
                        "-c", "user.name=t", "commit", "-q", "--allow-empty",
                        "-m", "x"], check=True)
        head = subprocess.run(["git", "-C", str(self.db), "rev-parse", "HEAD"],
                              capture_output=True, text=True, check=True).stdout.strip()
        self.assertEqual(gen.database_commit(str(self.db)), head)


if __name__ == "__main__":
    unittest.main()
