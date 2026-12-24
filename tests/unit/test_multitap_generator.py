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

    def test_a_name_with_its_files_extension_loses_it(self):
        # PROV-3: the database names a few games for their .cue. RetroArch looks for "<title>.opt" whatever
        # the content's extension, so a row must not keep it; two entries that then match merge into one.
        (self.db / "psx.dat").write_text(
            'game (\n name "Track (USA).cue"\n users 4\n)\n'
            'game (\n name "Track (USA)"\n users 3\n)\n'
            'game (\n name "Quiz (Japan).CUE"\n users 4\n)\n'
            'game (\n name "Mr. Bin (USA) (v1.1)"\n users 4\n)\n'
            'game (\n name "Relay (USA) (Disc 1).bin"\n users 4\n)\n')
        rows = gen.generate(str(self.db), adapters(("psx",)))
        self.assertEqual([(r["game"], r["users"]) for r in rows],
                         [("Mr. Bin (USA) (v1.1)", 4), ("Quiz (Japan)", 4), ("Relay (USA)", 4),
                          ("Relay (USA) (Disc 1)", 4), ("Track (USA)", 4)])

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


    def test_unaudited_title_stops_the_generator(self):
        # Review RM3: a deny list alone is fail-open. A title with users
        # >= 3 that is neither audited simultaneous nor denied (a newer
        # database than the audit) must stop the build and be named; it
        # never gets an adapter by default.
        (self.db / "snes.dat").write_text(
            'game (\n comment "Audited Party (USA)"\n users 4\n)\n'
            'game (\n comment "Hotseat Board (USA)"\n users 4\n)\n'
            'game (\n comment "Brand New Party (USA)"\n users 4\n)\n')
        allow = {"snes": ["Audited Party"]}
        deny = {"snes": ["Hotseat Board"]}
        with self.assertRaises(SystemExit) as caught:
            gen.generate(str(self.db), adapters(("snes",)), deny,
                         allow_simultaneous=allow)
        self.assertIn("Brand New Party", str(caught.exception))
        self.assertNotIn("Audited Party", str(caught.exception))
        self.assertNotIn("Hotseat Board", str(caught.exception))
        allow["snes"].append("Brand New Party")
        rows = gen.generate(str(self.db), adapters(("snes",)), deny,
                            allow_simultaneous=allow)
        self.assertEqual(sorted(r["game"] for r in rows),
                         ["Audited Party (USA)", "Brand New Party (USA)"])

    def test_main_requires_the_allow_list(self):
        import subprocess
        import sys
        doc = {"systems": adapters(("snes",)), "deny_alternating": {},
               "overrides": {}}
        path = self.db / "adapters.json"
        path.write_text(json.dumps(doc))
        ran = subprocess.run(
            [sys.executable, "-I", str(ROOT / "tools/retroarch-multitap/generate_multitap.py"),
             str(self.db), str(path), str(self.db / "out.json")],
            capture_output=True, text=True)
        self.assertNotEqual(ran.returncode, 0)
        self.assertIn("allow_simultaneous", ran.stderr)
        self.assertFalse((self.db / "out.json").exists())

    def test_shipped_table_is_audited_and_agrees_with_adapters(self):
        # The shipped table, the adapters file and the audit's lists agree:
        # every row's base title is audited simultaneous for its system, no
        # title is both allowed and denied, rows are the allow list exactly
        # (plus overrides' titles), and each row writes its variant/override.
        adapters_doc = json.loads(
            (ROOT / "tools/retroarch-multitap/adapters.json").read_text(encoding="utf-8"))
        table = json.loads(
            (ROOT / "mods/retroarch-multitap/games.json").read_text(encoding="utf-8"))
        allow = adapters_doc["allow_simultaneous"]
        deny = adapters_doc["deny_alternating"]
        systems = adapters_doc["systems"]
        for system in set(allow) | set(deny):
            self.assertIn(system, systems)
            self.assertFalse(set(allow.get(system, [])) & set(deny.get(system, [])),
                             system)
        seen = {}
        for row in table["games"]:
            base = gen.base_title(row["game"])
            seen.setdefault(row["system"], set()).add(base)
            self.assertIn(base, allow[row["system"]], row)
            self.assertNotIn(base, deny.get(row["system"], []), row)
            self.assertGreaterEqual(row["users"], 3, row)
        for system, titles in allow.items():
            self.assertEqual(set(titles), seen.get(system, set()), system)
        # Saturn, Sega CD and the PC Engine have no audited title, so no row.
        for system in ("saturn", "segacd", "pce", "pcecd"):
            self.assertNotIn(system, seen)
        self.assertEqual(table["overrides"], adapters_doc["overrides"])
        self.assertEqual(table["deny_alternating"], deny)

    def test_famicom_expansion_titles_use_each_cores_own_adapter(self):
        # Review RM3: the nine Famicom expansion-port (Hori protocol) titles
        # are not Four Score titles. Mesen takes its Four Player Adapter on
        # port 5 (768); FCEUmm's is RETRO_DEVICE_FC_4PLAYERS =
        # SUBCLASS(JOYPAD, 2) = 769 (libretro-fceumm libretro.c) with Gamepad
        # (513) on p3/p4. Before, FCEUmm rows wrote the Four Score for them.
        table = json.loads(
            (ROOT / "mods/retroarch-multitap/games.json").read_text(encoding="utf-8"))
        mesen = {r["game"]: r for r in table["games"] if r["system"] == "nes"}
        fceumm = {r["game"]: r for r in table["games"] if r["system"] == "nes-fceumm"}
        hori = [g for g, r in mesen.items()
                if r["remap"].get("input_libretro_device_p5") == "768"]
        self.assertEqual(len(hori), 9)
        for game in hori:
            self.assertEqual(fceumm[game]["remap"], {
                "input_libretro_device_p3": "513",
                "input_libretro_device_p4": "513",
                "input_libretro_device_p5": "769"}, game)
        for game, row in fceumm.items():   # every other FCEUmm row: the Four Score
            if game not in hori:
                self.assertEqual(row["remap"], {"input_libretro_device_p3": "513",
                                                "input_libretro_device_p4": "513"}, game)

    def test_a_multi_disc_game_also_gets_its_playlist_title(self):
        # NR-9: RetroArch names a per-game file after the launched content's file name; a multi-disc game
        # is launched through its .m3u, named without the disc tag, which the database never lists.
        self.assertEqual(gen.playlist_title("Tales of Destiny II (USA) (Disc 3 of 3)"),
                         "Tales of Destiny II (USA)")
        self.assertEqual(gen.playlist_title("Action 53 Vol. 4 - Actually 54 (World) (Disk 2) (Aftermarket) (Unl)"),
                         "Action 53 Vol. 4 - Actually 54 (World) (Aftermarket) (Unl)")
        self.assertEqual(gen.playlist_title("Tales of Eternia (Premium Box) (Japan) (Disc 1 of 3)"),
                         "Tales of Eternia (Premium Box) (Japan)")   # the other parentheticals stay
        self.assertIsNone(gen.playlist_title("Micro Machines V3 (USA)"))
        row = lambda game, core="PCSX": {"system": "psx", "core": core, "game": game, "users": 4,
                                         "remap": {}, "options": {"multitap": "port 1"}}
        rows = [row("All Star Action (Europe) (Disc %d of 2)" % n) for n in (1, 2)] + [
            row("All Star Action (Europe) (Disc 1 of 2)", "Beetle"), row("Solo (USA)")]
        out = gen.add_playlist_rows(rows)
        games = sorted((r["core"], r["game"]) for r in out)
        self.assertIn(("PCSX", "All Star Action (Europe)"), games)      # one row for both discs
        self.assertIn(("Beetle", "All Star Action (Europe)"), games)    # per core
        self.assertEqual(1, games.count(("PCSX", "All Star Action (Europe)")))
        self.assertEqual(4 + 2, len(out))                               # the disc rows stay (single discs)
        extra = [r for r in out if r["game"] == "All Star Action (Europe)"][0]
        self.assertEqual({"multitap": "port 1"}, extra["options"])
        # A title the database already has a row for is left as it is.
        have = rows + [dict(row("All Star Action (Europe)"), users=8),
                       dict(row("All Star Action (Europe)", "Beetle"), users=8)]
        kept = gen.add_playlist_rows(have)
        self.assertEqual(len(have), len(kept))
        self.assertEqual({8}, {r["users"] for r in kept if r["game"] == "All Star Action (Europe)"})

    def test_the_generated_table_carries_the_playlist_rows(self):
        gen_rows = gen.generate(str(self.db), adapters())
        self.assertTrue(all(gen.playlist_title(r["game"]) is None for r in gen_rows))   # no discs in this data
        (self.db / "disc.dat").write_text(
            'game (\n name "Quad (USA) (Disc 1 of 2)"\n users 4\n)\n'
            'game (\n name "Quad (USA) (Disc 2 of 2)"\n users 4\n)\n')
        psx = {"psx": {"dat": "disc.dat", "core": "pcsx",
                       "adapter": {"remap": {}, "options": {"multitap": "enabled"}}}}
        rows = gen.generate(str(self.db), psx)
        self.assertEqual(["Quad (USA)", "Quad (USA) (Disc 1 of 2)", "Quad (USA) (Disc 2 of 2)"],
                         sorted(r["game"] for r in rows))

    def test_regenerates_from_the_pinned_database(self):
        # Reproducible: the shipped table is exactly what the generator makes
        # from the database commit it records. Needs a checkout of
        # libretro-database at that commit in THIMSY_LIBRETRO_DATABASE.
        import os
        import subprocess
        import sys
        checkout = os.environ.get("THIMSY_LIBRETRO_DATABASE")
        if not checkout:
            self.skipTest("THIMSY_LIBRETRO_DATABASE (a libretro-database checkout) isn't set")
        table_path = ROOT / "mods/retroarch-multitap/games.json"
        shipped = table_path.read_bytes()
        pinned = json.loads(shipped)["libretro_database_commit"]
        self.assertEqual(gen.database_commit(checkout), pinned)
        out = pathlib.Path(self.tmp.name) / "regen.json"
        subprocess.run([sys.executable, "-I", str(ROOT / "tools/retroarch-multitap/generate_multitap.py"),
                        checkout, str(ROOT / "tools/retroarch-multitap/adapters.json"), str(out)],
                       check=True, capture_output=True)
        self.assertEqual(out.read_bytes().replace(b"\r\n", b"\n"), shipped)


if __name__ == "__main__":
    unittest.main()
