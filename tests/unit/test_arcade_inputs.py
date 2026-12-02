"""tools/arcade-inputs: the generators of the arcade tables (arcade_controls_plan.md §7.1, §9) on small
excerpts in the upstream files' shapes, and the tables committed in mods/buttonmap-arcade."""
import hashlib
import importlib.util
import os
import re
import sys

from tests import util

TOOLS = os.path.join(util.ROOT, "tools", "arcade-inputs")
FIX = os.path.join(util.TESTS, "fixtures", "arcade_inputs")
TABLES = os.path.join(util.MODS, "buttonmap-arcade")
LOCK = os.path.join(util.MODS, "retroarch-cores.lock")


def load(name):
    if TOOLS not in sys.path:
        sys.path.insert(0, TOOLS)
    spec = importlib.util.spec_from_file_location("arcade_" + name, os.path.join(TOOLS, name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


lx = load("mame_listxml")
prof = load("mame_profiles")
m2003 = load("mame2003p")
merge = load("merge")


def fixture(name):
    with open(os.path.join(FIX, name), encoding="utf-8") as f:
        return f.read()


def parse_table(text):
    """(headers, layouts, rows) of a table, checking its shape as Nano's reader does."""
    headers, layouts, rows = {}, {}, {}
    last = None
    for line in text.split("\n")[:-1]:
        if line.startswith("#"):
            assert last is None, "a header line after a game line: %r" % line
            parts = line[1:].split("\t")
            if parts[0] == "layout":
                layouts[parts[1]] = parts[2].split(",")
            else:
                headers[parts[0]] = parts[1:]
            continue
        parts = line.split("\t")
        assert re.fullmatch(r"[a-z0-9_]{1,64}", parts[0]), line
        assert last is None or last.encode() < parts[0].encode(), "not sorted at %r" % line
        last = parts[0]
        rows[parts[0]] = parts[1:]
    return headers, layouts, rows


class ListXml(util.TestCase):
    def setUp(self):
        super().setUp()
        self.games, self.build = lx.scan(os.path.join(FIX, "listxml.xml"), fixture("arcade.flt"))

    def test_kept_machines(self):
        """arcade.flt's sources only, a -set line drops one, and devices, BIOSes, mechanical
        machines and machines without coin slots are left out."""
        self.assertEqual({"sf2", "sf2ua", "sf2odd", "kof98", "samsho2", "arkanoid", "outrun", "robotron", "puckman",
                          "pacman", "mjgame"}, set(self.games))
        self.assertEqual("0.289 (mame0289)", self.build)

    def test_joy_buttons_are_a_highest_index_others_a_count(self):
        self.assertEqual(("stick", 8, "6"), tuple(self.games["sf2"][k] for k in ("class", "ways", "buttons")))
        self.assertEqual(("dial", 0, "~1"), tuple(self.games["arkanoid"][k] for k in ("class", "ways", "buttons")))
        self.assertEqual("~26", self.games["mjgame"]["buttons"])
        self.assertEqual(("stick", 4, "0"), tuple(self.games["puckman"][k] for k in ("class", "ways", "buttons")))

    def test_classes_in_order(self):
        """Pedal beats paddle (driving), two sticks are a twin stick, Neo Geo by the source file's base
        name, mahjong needs a keyboard."""
        self.assertEqual("driving", self.games["outrun"]["class"])
        self.assertEqual("twinstick", self.games["robotron"]["class"])
        self.assertEqual("neogeo", self.games["kof98"]["class"])
        self.assertEqual("mahjong", self.games["mjgame"]["class"])
        self.assertEqual(lx.classify([{"type": "lightgun", "buttons": "2"}, {"type": "pedal"}], "x/y.cpp")[0], "lightgun")
        self.assertEqual(lx.classify([{"type": "joy", "buttons": "4", "ways": "8"}], "snk/neopcb.cpp")[0], "neogeo")

    def test_parents(self):
        """parent is cloneof; a BIOS (romof) is only the profile test's parent."""
        self.assertEqual(("sf2", "sf2"), (self.games["sf2ua"]["parent"], self.games["sf2ua"]["profileParent"]))
        self.assertEqual(("", "neogeo"), (self.games["kof98"]["parent"], self.games["kof98"]["profileParent"]))

    def test_flt_grammar(self):
        sources, excluded = lx.parse_flt(fixture("arcade.flt"))
        self.assertIn("snk/neogeo.cpp", sources)
        self.assertNotIn("misc/notarcade.cpp", sources)
        self.assertEqual({"dropped", "aes"}, excluded)
        self.assertEqual("neogeo", lx.source_base("snk/neogeo.cpp"))


class Profiles(util.TestCase):
    def setUp(self):
        super().setUp()
        self.p = prof.parse(fixture("input_retro.cpp"))

    def test_chain_in_source_order(self):
        self.assertEqual(["b", "a", "y", "x", "l", "r"], self.p["default"])
        self.assertEqual(4, len(self.p["branches"]))
        self.assertEqual(["neogeo", "neopcb"], self.p["branches"][2]["sources"])
        # A branch that sets only buttons 1-4 keeps the reset's L and R.
        self.assertEqual(["y", "x", "b", "a", "l", "r"], self.p["branches"][0]["map"])
        self.assertEqual(["b", "y", "a", "r", "l", "r2"], self.p["branches"][3]["map"])

    def test_first_match_wins(self):
        """samsho2 is a Neo Geo game, but its name list comes first: layout B, not the Neo Geo profile."""
        self.assertEqual(["y", "x", "b", "a", "l", "r"], prof.profile_for(self.p, "samsho2", "neogeo", "neogeo"))
        self.assertEqual(["y", "b", "x", "a", "l", "r"], prof.profile_for(self.p, "kof98", "neogeo", "neogeo"))
        self.assertEqual(["y", "x", "l", "b", "a", "r"], prof.profile_for(self.p, "sf2ua", "sf2", "cps1"))
        self.assertEqual(["b", "a", "y", "x", "l", "r"], prof.profile_for(self.p, "puckman", "", "pacman"))

    def test_unknown_test_is_refused(self):
        text = fixture("input_retro.cpp").replace('== "neopcb"', '== "neopcb" || machine.system().year > 1990')
        with self.assertRaises(prof.ProfileError):
            prof.parse(text)

    def test_shipped_source(self):
        """The commit pinned for the shipped core, when fetch_sources.sh has fetched it."""
        path = os.path.join(util.ROOT, "work", "arcade-inputs", "mame", "input_retro.cpp")
        if not os.path.isfile(path):
            self.skipTest("work/arcade-inputs not fetched (tools/arcade-inputs/fetch_sources.sh)")
        with open(path, encoding="utf-8", errors="replace") as f:
            p = prof.parse(f.read())
        self.assertEqual(["y", "x", "l", "b", "a", "r"], prof.profile_for(p, "sf2", "", "cps1"))
        self.assertEqual(["y", "x", "b", "a", "l", "r"], prof.profile_for(p, "samsho2", "neogeo", "neogeo"))
        self.assertEqual(["y", "x", "a", "b", "l", "r"], prof.profile_for(p, "samsho4", "neogeo", "neogeo"))
        self.assertEqual(["y", "b", "x", "a", "l", "r"], prof.profile_for(p, "kof98", "neogeo", "neogeo"))
        self.assertEqual(["y", "l", "x", "b", "a", "r"], prof.profile_for(p, "mk2", "", "midtunit"))


class Mame2003(util.TestCase):
    def test_device_tables(self):
        tables = m2003.device_tables(fixture("mame2003.c"))
        self.assertEqual({1: ["b", "a", "y", "x"], 257: ["y", "x", "r", "b"], 513: ["y", "x", "l", "b"],
                          769: ["y", "x", "l", "b"]}, tables)

    def test_counts_only_never_names(self):
        tables, games = m2003.scan(fixture("controls.c"), fixture("mame2003.c"), os.path.join(FIX, "mame2003-plus.xml"))
        self.assertEqual("6", games["sf2"]["buttons"])        # the highest IPT_BUTTONn, not the count of cases
        self.assertEqual("6", games["sf2ua"]["buttons"])      # the clone parent's labeller
        self.assertEqual("4", games["kof98"]["buttons"])      # romof neogeo's labeller
        self.assertEqual("2", games["1942"]["buttons"])       # a1942_ctrl
        self.assertFalse(games["arkanoid"]["fromControls"])   # no labeller: the XML's count
        self.assertNotIn("nocoin", games)
        rows, layouts, version = merge.mame2003_rows(fixture("controls.c"), fixture("mame2003.c"),
                                                    os.path.join(FIX, "mame2003-plus.xml"))
        text = merge.render("mame2003_plus", rows, layouts, header())
        self.assertNotIn("Placeholder", text)
        self.assertIn("arkanoid\t-\tdial\t2\t0\t~1\tdev\n", text)
        self.assertIn("sf2ua\t=sf2\n", text)


def header(**kw):
    h = {"core": "mamearcade", "lockSha256": "0" * 64, "soSize": "1", "soSha256": "-", "upstream": "r c",
         "mame": "0.289", "generator": "g", "licence": "l"}
    h.update(kw)
    return h


class Merge(util.TestCase):
    def test_mame_table_from_the_excerpts(self):
        rows, layouts, version = merge.mame_rows(os.path.join(FIX, "listxml.xml"), fixture("arcade.flt"),
                                                 fixture("input_retro.cpp"))
        self.assertEqual("0.289", version)
        text = merge.render("mamearcade", rows, layouts, header())
        headers, lay, games = parse_table(text)
        self.assertEqual(["y", "x", "l", "b", "a", "r", "l3", "r3"], lay["sf6"])
        self.assertEqual(["b", "a", "y", "x", "l", "r", "l3", "r3"], lay["std"])
        self.assertEqual(["-", "stick", "2", "8", "6", "on:sf6;off:std"], games["sf2"])
        self.assertEqual(["=sf2"], games["sf2ua"])                 # equal to its parent
        self.assertEqual("sf2", games["sf2odd"][0])                # differs: its own line
        self.assertEqual("on:neo;off:std", games["kof98"][5])
        self.assertEqual("on:fourb;off:std", games["samsho2"][5])
        self.assertEqual(["=puckman"], games["pacman"])
        for key in ("core", "lockSha256", "soSize", "soSha256", "upstream", "mame", "generator", "licence", "columns"):
            self.assertIn(key, headers)

    def test_sorted_by_bytes_and_headers_first(self):
        rows = {"b_2": {"class": "stick"}, "a10": {"class": "stick"}, "a1": {"class": "stick"}, "_x": {"class": "stick"}}
        text = merge.render("mamearcade", rows, [("std", "b,a")], header())
        names = [line.split("\t")[0] for line in text.splitlines() if not line.startswith("#")]
        self.assertEqual(["_x", "a1", "a10", "b_2"], names)
        self.assertTrue(text.startswith("#core\tmamearcade\n#lockSha256\t"))

    def test_parent_compaction_one_step_only(self):
        """A clone of a clone is never written as =clone: the reader follows one step."""
        rows = {"p": {"class": "stick", "buttons": "2"}, "c": {"parent": "p", "class": "stick", "buttons": "2"},
                "cc": {"parent": "c", "class": "stick", "buttons": "2"}}
        text = merge.render("mamearcade", rows, [], header())
        self.assertIn("c\t=p\n", text)
        self.assertIn("cc\tc\tstick\t\t\t2\n", text)

    def test_bad_input_is_refused(self):
        with self.assertRaises(merge.MergeError):
            merge.render("mamearcade", {"Bad Name": {}}, [], header())
        with self.assertRaises(merge.MergeError):
            merge.render("mamearcade", {}, [], header(soSize=""))


class Committed(util.TestCase):
    """The tables mods/51-buttonmap-arcade.sh installs."""

    def table(self, name):
        with open(os.path.join(TABLES, name), "rb") as f:
            data = f.read()
        self.assertNotIn(b"\r", data)
        return parse_table(data.decode("utf-8"))

    def test_sorted_parse_and_locked(self):
        lock = {}
        with open(LOCK, encoding="utf-8") as f:
            for line in f:
                parts = line.split()
                if len(parts) >= 2 and not parts[0].startswith("#"):
                    lock[parts[0]] = parts[1]
        for name, core in (("mame.tsv", "mamearcade"), ("mame2003_plus.tsv", "mame2003_plus")):
            with self.subTest(name):
                headers, layouts, rows = self.table(name)
                self.assertEqual([core], headers["core"])
                self.assertEqual([lock[core + "_libretro_android.so.zip"]], headers["lockSha256"])
                self.assertGreater(len(rows), 5000)
                for set_, fields in rows.items():
                    if fields[0].startswith("="):
                        parent = fields[0][1:]
                        self.assertIn(parent, rows, set_)
                        self.assertFalse(rows[parent][0].startswith("="), set_)
                        continue
                    self.assertGreaterEqual(len(fields), 6, set_)
                    self.assertRegex(fields[4], r"^~?\d+$", set_)
                    if core == "mamearcade":
                        on, off = re.fullmatch(r"on:(\w+);off:(\w+)", fields[5]).groups()
                        self.assertIn(on, layouts)
                        self.assertIn(off, layouts)
                    else:
                        self.assertEqual("dev", fields[5])
                    self.assertTrue(len(fields) < 7 or fields[6] == "", "phase 1 has no labels: " + set_)

    def test_known_games(self):
        _, layouts, rows = self.table("mame.tsv")
        on = lambda s: layouts[re.match(r"on:(\w+)", rows[s][5]).group(1)][:6]
        self.assertEqual(["y", "x", "l", "b", "a", "r"], on("sf2"))
        self.assertEqual(["y", "b", "x", "a", "l", "r"], on("kof98"))
        self.assertEqual(["y", "x", "b", "a", "l", "r"], on("samsho2"))
        self.assertEqual(["y", "x", "a", "b", "l", "r"], on("samsho4"))
        self.assertEqual(["y", "l", "x", "b", "a", "r"], on("mk2"))
        self.assertEqual(["y", "x", "b", "a", "l", "r"], on("tekken3"))
        self.assertEqual(["=puckman"], rows["pacman"])
        self.assertEqual("4", rows["puckman"][3])
        self.assertEqual("neogeo", rows["kof98"][1])

    def test_only_allowed_files_from_allowed_sources(self):
        """D4-D6: nothing from controls.ini / controls.xml / colors.ini, ArcadeDB, ScreenScraper,
        LaunchBox or Batocera, and no MAME 2003-Plus names or prose."""
        self.assertEqual({"mame.tsv", "mame2003_plus.tsv"}, set(os.listdir(TABLES)))
        forbidden = re.compile(r"controls\.(ini|xml|json|dat)|colors\.ini|arcadeitalia|arcadedb|screenscraper|"
                               r"launchbox|batocera|roms\.toml", re.I)
        for name in os.listdir(TABLES):
            with open(os.path.join(TABLES, name), encoding="utf-8") as f:
                text = f.read()
            self.assertIsNone(forbidden.search(text.replace("controls.c", "")), name)
        with open(os.path.join(TABLES, "mame2003_plus.tsv"), encoding="utf-8") as f:
            text = f.read()
        self.assertNotRegex(text, r"Punch|Kick|B1: ")

    def test_generator_pins_match_the_headers(self):
        pins = merge.read_pins(os.path.join(TOOLS, "pins.txt"))
        for name, core in (("mame.tsv", "mamearcade"), ("mame2003_plus.tsv", "mame2003_plus")):
            headers, _, _ = self.table(name)
            self.assertEqual(["%s %s" % (pins[core]["repo"], pins[core]["commit"])], headers["upstream"])
            self.assertEqual([pins[core]["soSize"]], headers["soSize"])
        text = util.slurp(os.path.join(TOOLS, "fetch_sources.sh"), text=True)
        self.assertEqual(8, len(re.findall(r"\|[0-9a-f]{64}\"$", text, re.M)))

    @util.slow
    def test_regenerated_tables_match(self):
        """With work/arcade-inputs fetched, the generators rebuild the committed tables exactly."""
        src = os.path.join(util.ROOT, "work", "arcade-inputs")
        if not os.path.isfile(os.path.join(src, "mame", "mame0289lx.zip")):
            self.skipTest("work/arcade-inputs not fetched (tools/arcade-inputs/fetch_sources.sh)")
        for core, name in (("mamearcade", "mame.tsv"), ("mame2003_plus", "mame2003_plus.tsv")):
            out = self.path(name)
            merge.main([core, src, out, "--lock", LOCK])
            self.assertEqual(hashlib.sha256(util.slurp(out)).hexdigest(),
                             hashlib.sha256(util.slurp(os.path.join(TABLES, name))).hexdigest(), name)
