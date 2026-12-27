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
ports = load("mame_portnames")
merge = load("merge")


def fixture(name):
    with open(os.path.join(FIX, name), encoding="utf-8") as f:
        return f.read()


def parse_table(text):
    """(headers, layouts, rows) of a table, sorted and with no header twice (the reader would take the last).
    Whether Nano's reader takes every line is checked by the reader itself: ArcadeTable.EveryShippedLineIsRead
    in nano/test/unit/NanoButtonMapArcade_test.cpp."""
    headers, layouts, rows = {}, {}, {}
    last = None
    for line in text.split("\n")[:-1]:
        if line.startswith("#"):
            assert last is None, "a header line after a game line: %r" % line
            parts = line[1:].split("\t")
            assert parts[0] not in headers and (parts[0] != "layout" or parts[1] not in layouts), "twice: %r" % line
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


TABLE_CORES = (("mame.tsv", "mamearcade"), ("mame2003_plus.tsv", "mame2003_plus"), ("fbneo.tsv", "fbneo"))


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
        for name, core in TABLE_CORES:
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
                    elif core == "fbneo":
                        for lay in re.fullmatch(r"c:(\w+);m:(\w+);6:(\w+)", fields[5]).groups():
                            self.assertIn(lay, layouts)
                    else:
                        self.assertEqual("dev", fields[5])
                    if len(fields) > 6 and fields[6]:
                        # Names only for buttons the line has, each fit for Nano's panel.
                        labels = fields[6].split("|")
                        self.assertEqual(int(fields[4].lstrip("~")), len(labels), set_)
                        self.assertFalse(fields[4].startswith("~"), set_)
                        for label in labels:
                            self.assertLessEqual(len(label), 40, set_)
                            self.assertNotRegex(label, r"^(P1 |B\d+: )|[\t;|]", set_)

    def test_known_games(self):
        _, layouts, rows = self.table("mame.tsv")
        on = lambda s: layouts[re.match(r"on:(\w+)", rows[s][5]).group(1)][:6]
        self.assertEqual(["y", "x", "l", "b", "a", "r"], on("sf2"))
        self.assertEqual(["y", "b", "x", "a", "l", "r"], on("kof98"))
        self.assertEqual(["y", "x", "b", "a", "l", "r"], on("samsho2"))
        self.assertEqual(["y", "x", "a", "b", "l", "r"], on("samsho4"))
        self.assertEqual(["y", "l", "x", "b", "a", "r"], on("mk2"))
        self.assertEqual(["y", "x", "b", "a", "l", "r"], on("tekken3"))
        self.assertEqual(["b", "a", "y", "x", "l", "r"], on("tmnt"))   # no profile of its own, as most games
        self.assertEqual(["=puckman"], rows["pacman"])
        self.assertEqual("4", rows["puckman"][3])
        self.assertEqual("neogeo", rows["kof98"][1])

    # The popular games (survey/popular.txt) a core's table gives no button names. One that joins them has
    # lost its names; one that leaves is a gain (take it off the list).
    NAMELESS = {
        "mamearcade": {"rbff2", "ddragon", "asteroid"},
        "fbneo": {"kinst", "rbff2", "simpsons", "ddragon", "ddragon2", "nbajam"},
        # Its RetroArch names use Capcom's punch and kick words otherwise, so FinalBurn Neo's stay out.
        "mame2003_plus": {"ssf2t", "sfa", "sfa2", "sfa3", "xmcota", "msh", "xmvsf", "mshvsf", "mvsc", "vsav", "dstlk",
                          "rbff2", "simpsons", "ddragon", "ddragon2", "goldnaxe", "snowbros", "rtype", "asteroid",
                          "outrun"},
    }

    def test_popular_games_are_there_with_their_names(self):
        """A regenerated table that lost a game people play, or its names, shows "Button 1" on the map."""
        cov = load(os.path.join("survey", "names_coverage"))
        games = re.sub(r"#.*", "", util.slurp(os.path.join(TOOLS, "survey", "popular.txt"), text=True)).split()
        found = cov.popular(TABLES, games)
        for core, known in self.NAMELESS.items():
            with self.subTest(core):
                self.assertEqual([], [g for g in games if found[(core, g)] == "-"], "not in the table")
                self.assertEqual(set(), {g for g in games if found[(core, g)] in ("generic", "count only")} - known)

    # The games MAME 2003-Plus numbers otherwise than MAME 0.289, with the names on its own buttons
    # (OWNER_DECISIONS_44.md rr2-4; hiryuken is shangkid's set and sformula tail2nos's). A game that joins
    # them gets its line here once its order was looked at.
    RENUMBERED = {
        **dict.fromkeys(("mk", "mk2"), "Low Punch|Low Kick|High Punch|High Kick|Block|Block 2"),
        "mk3": "Low Punch|Low Kick|High Punch|High Kick|Block|Run",
        **dict.fromkeys(("blitz", "blitz2k", "blitz99"), "Turbo|A|B"),
        "shangkid": "Kick|Punch",
        "tail2nos": "Accelerate (standard BD)|Brake (standard BD)",
        "wrally": "Gear Shift|",
    }

    def test_only_allowed_files_from_allowed_sources(self):
        """D4-D6: nothing from controls.ini / controls.xml / colors.ini, ArcadeDB, ScreenScraper,
        LaunchBox or Batocera, and no MAME 2003-Plus names or prose: its names are MAME 0.289's for the
        same set (D5), so they equal mame.tsv's wherever both tables name a set's buttons (once the
        CANON groups MAME 2003-Plus's table leaves out are applied), put on MAME 2003-Plus's own button
        numbers where it numbers them differently (rr2-4)."""
        self.assertEqual({"mame.tsv", "mame2003_plus.tsv", "fbneo.tsv", "LICENSE.fbneo.txt"}, set(os.listdir(TABLES)))
        # FinalBurn Neo's names reach the MAME tables only as a mark naming fbneo.tsv's set (plan §15.6).
        for name in ("mame.tsv", "mame2003_plus.tsv"):
            for set_, f in self.table(name)[2].items():
                if len(f) > 7 and "names=fbneo:" in f[7]:
                    self.assertFalse(any(f[6].split("|")), set_)
        forbidden = re.compile(r"controls\.(ini|xml|json|dat)|colors\.ini|arcadeitalia|arcadedb|screenscraper|"
                               r"launchbox|batocera|roms\.toml", re.I)
        for name in os.listdir(TABLES):
            if not name.endswith(".tsv"):
                continue
            with open(os.path.join(TABLES, name), encoding="utf-8") as f:
                text = f.read()
            self.assertIsNone(forbidden.search(text.replace("controls.c", "")), name)
        with open(os.path.join(TABLES, "mame2003_plus.tsv"), encoding="utf-8") as f:
            text = f.read()
        self.assertNotIn("B1: ", text)
        _, _, m2003_rows = self.table("mame2003_plus.tsv")
        _, _, mame_rows = self.table("mame.tsv")
        both, renumbered = 0, {}
        thimsy = lambda f: len(f) > 7 and "names=thimsy" in f[7].split(";")  # noqa: E731
        for set_, fields in m2003_rows.items():
            if thimsy(fields) or thimsy(mame_rows.get(set_, [])):
                continue   # Thimsy's own names (thimsy_names.tsv), in each core's numbering
            if len(fields) > 6 and fields[6] and set_ in mame_rows and len(mame_rows[set_]) > 6 and mame_rows[set_][6]:
                mine = merge.labels_field(merge.canon_labels(fields[6].split("|")))
                if mine != mame_rows[set_][6]:
                    # Put on MAME 2003-Plus's own button numbers where it numbers them differently, proven
                    # by position (review44 round 2, rr2-4: mk, mk2, mk3 ...): the same names.
                    self.assertEqual(sorted(mame_rows[set_][6].split("|")), sorted(mine.split("|")), set_)
                    renumbered[set_] = fields[6]
                both += 1
        self.assertGreater(both, 200)
        self.assertEqual(self.RENUMBERED, renumbered)

    def test_generator_pins_match_the_headers(self):
        pins = merge.read_pins(os.path.join(TOOLS, "pins.txt"))
        for name, core in TABLE_CORES:
            headers, _, _ = self.table(name)
            self.assertEqual(["%s %s" % (pins[core]["repo"], pins[core]["commit"])], headers["upstream"])
            self.assertEqual([pins[core]["soSize"]], headers["soSize"])
        text = util.slurp(os.path.join(TOOLS, "fetch_sources.sh"), text=True)
        files = re.search(r"^FILES=\(\n(.*?)^\)$", text, re.M | re.S).group(1).splitlines()
        for line in files:   # each with the hash it is checked by
            self.assertRegex(line, r"^  \"[^|]+\|https://[^|]+\|[0-9a-f]{64}\"$")

    @util.slow
    def test_regenerated_tables_match(self):
        """With work/arcade-inputs fetched, the generators rebuild the committed tables exactly."""
        src = os.path.join(util.ROOT, "work", "arcade-inputs")
        if not os.path.isfile(os.path.join(src, "mame", "mame0289lx.zip")):
            self.skipTest("work/arcade-inputs not fetched (tools/arcade-inputs/fetch_sources.sh)")
        if not os.path.isdir(os.path.join(src, "mamesrc", "src", "mame")):
            self.skipTest("work/arcade-inputs/mamesrc not fetched (tools/arcade-inputs/fetch_sources.sh)")
        # Where FinalBurn Neo and MAME 2003-Plus read each button (plan §15.6): FinalBurn Neo's clone
        # from tools/arcade-inputs/fbneo/build_fbneo_dump.sh, MAME 2003-Plus's drivers from
        # fetch_sources.sh.
        if not os.path.isdir(os.path.join(src, "fbneo", "src", "burn", "drv")):
            self.skipTest("work/arcade-inputs/fbneo not cloned (tools/arcade-inputs/fbneo/build_fbneo_dump.sh)")
        if not os.path.isdir(os.path.join(src, "m2003src", "src", "drivers")):
            self.skipTest("work/arcade-inputs/m2003src not fetched (tools/arcade-inputs/fetch_sources.sh)")
        cores = [("mamearcade", "mame.tsv"), ("mame2003_plus", "mame2003_plus.tsv")]
        if os.path.isfile(os.path.join(src, "fbneo_dump.txt")):
            cores.insert(0, ("fbneo", "fbneo.tsv"))   # tools/arcade-inputs/fbneo/build_fbneo_dump.sh, by hand
        for core, name in cores:
            out = self.path(name)
            merge.main([core, src, out, "--lock", LOCK, "--fbneo-table", os.path.join(TABLES, "fbneo.tsv")])
            self.assertEqual(hashlib.sha256(util.slurp(out)).hexdigest(),
                             hashlib.sha256(util.slurp(os.path.join(TABLES, name))).hexdigest(), name)
        if len(cores) < len(TABLE_CORES):
            self.skipTest("the MAME tables match; fbneo.tsv was not compared: no work/arcade-inputs/fbneo_dump.txt "
                          "(tools/arcade-inputs/fbneo/build_fbneo_dump.sh)")


def fb_layouts():
    """(layouts, rows) of the committed fbneo.tsv, and a function giving a set's entries per device."""
    _, layouts, rows = parse_table(util.slurp(os.path.join(TABLES, "fbneo.tsv"), text=True))

    def lay(set_, dev):
        fields = rows[set_]
        if fields[0].startswith("="):
            fields = rows[fields[0][1:]]
        names = dict(p.split(":") for p in fields[5].split(";"))
        return layouts[names[dev]]
    return layouts, rows, lay


def labels_of(rows, set_):
    fields = rows[set_]
    if fields[0].startswith("="):
        fields = rows[fields[0][1:]]
    return fields[6].split("|") if len(fields) > 6 and fields[6] else []


class FbneoTable(util.TestCase):
    """Phase 2: the committed fbneo.tsv (FinalBurn Neo 85c8923's own input code, through
    tools/arcade-inputs/fbneo/fbneo_dump.cpp) against hand-checked games (arcade_controls_plan.md §2.1)."""

    def setUp(self):
        super().setUp()
        self.layouts, self.rows, self.lay = fb_layouts()

    def test_street_fighter(self):
        for set_ in ("sf2", "ssf2t", "taotaidoa"):
            with self.subTest(set_):
                c = self.lay(set_, "c")
                self.assertEqual(["y", "x", "l", "b", "a", "r", "l2=3x Punch", "r2=3x Kick"], c)
                m = self.lay(set_, "m")
                self.assertEqual("r", m[2])       # Modern: HP R1
                self.assertEqual("r2", m[5])      # HK R2
                self.assertIn("l=3x Punch", m)
                self.assertEqual(c, self.lay(set_, "6"))   # the 6-Button Panel keeps the SF layout
                self.assertEqual(["Weak Punch", "Medium Punch", "Strong Punch", "Weak Kick", "Medium Kick",
                                  "Strong Kick"], labels_of(self.rows, set_))
        # Tao Taido's 2-button set (the parent) is not a 6-button game; the 6-button set is taotaidoa.
        self.assertEqual("3", self.rows["taotaido"][4])

    def test_neo_geo(self):
        for set_ in ("kof98", "mslug"):
            with self.subTest(set_):
                self.assertEqual("neogeo", self.rows[set_][1])
                self.assertEqual(["b", "a", "y", "x", "l=CD", "r=AB", "l2=BCD", "r2=ABC", "l3=Select"],
                                 self.lay(set_, "c"))
                self.assertEqual(["y", "b", "x", "a"], self.lay(set_, "m")[:4])     # the NEOGEO mini pad
                six = self.lay(set_, "6")
                self.assertEqual(["y", "x", "l", "b"], six[:4])
                self.assertIn("a=AB", six)
                # FinalBurn Neo names none ("Button A"): Thimsy's own names (plan §15.6), marked so.
                self.assertEqual(merge.read_thimsy_names()[set_]["labels"], labels_of(self.rows, set_))
                self.assertIn("names=thimsy", self.rows[set_][7])
        # The Neo Geo JAMMA PCB sets (HARDWARE_SNK_DEDICATED_PCB) are Neo Geo games too, as in mame.tsv;
        # FinalBurn Neo's libretro code gives them no macros and no Modern layout of their own.
        for set_ in ("ms5pcb", "svcpcb", "kf2k3pcb"):
            with self.subTest(set_):
                self.assertEqual("neogeo", self.rows[set_][1])
                self.assertEqual(["b", "a", "y", "x"], self.lay(set_, "c"))
                self.assertEqual(self.lay(set_, "c"), self.lay(set_, "m"))
        self.assertEqual("=svcpcb", self.rows["svcpcba"][0])

    def test_other_special_cases(self):
        self.assertEqual(["y", "l", "x", "b", "a", "r"], self.lay("mk", "c"))
        self.assertEqual(["High Punch", "Block", "High Kick", "Low Punch", "Low Kick", "Block 2"],
                         labels_of(self.rows, "mk"))
        self.assertEqual(["b", "a", "y", "x", "r", "l"], self.lay("kinst", "c"))   # numbered, no special case
        self.assertEqual(["r2", "l2", "r"], self.lay("outrun", "c"))               # gas, brake, gear
        self.assertEqual(["Accelerator", "Brake", "Gear Shift"], labels_of(self.rows, "outrun"))
        self.assertIn("l_x=Steering", self.rows["outrun"][7])
        self.assertEqual("twinstick", self.rows["robotron"][1])
        self.assertEqual("0", self.rows["robotron"][4])
        self.assertEqual("r_x=Fire Left / Right;r_y=Fire Up / Down", self.rows["robotron"][7])
        self.assertEqual(["b", "a", "y"], self.lay("ddonpach", "c"))             # shot S, bomb E
        self.assertEqual("lightgun", self.rows["opwolf"][1])

    def test_no_consoles_bioses_or_devices(self):
        for set_ in self.rows:
            self.assertNotRegex(set_, r"^(md|pce|tg|sgx|sms|gg|sg1k|cv|msx|spec|nes|fds|snes|ngp|chf)_")
        for gone in ("neogeo", "cchip", "nmk004"):
            self.assertNotIn(gone, self.rows)
        self.assertGreater(len(self.rows), 8000)

    def test_licence_beside_the_data_and_in_notice(self):
        """D4: FinalBurn Neo's licence, verbatim (src/license.txt at 85c8923), beside the table and in
        NOTICE (for the data and the fbneo core); no donation links in README, NOTICE or ATTRIBUTION."""
        data = util.slurp(os.path.join(TABLES, "LICENSE.fbneo.txt"))
        self.assertEqual("cb9529c145dd1f0cab2b0bd708edf6b3d1ba6e48c4d667ffadb9e2014933b648",
                         hashlib.sha256(data).hexdigest())
        notice = util.slurp(os.path.join(util.ROOT, "NOTICE"), text=True)

        def text_of(raw):   # the licence mixes the two encodings
            try:
                return raw.decode("utf-8")
            except UnicodeDecodeError:
                return raw.decode("latin-1")
        self.assertIn("\n".join(map(text_of, data.split(b"\n"))).strip("\n"), notice)   # whole and in order
        self.assertIn("fbneo.tsv", notice)
        links = re.compile(r"https?://\S*(patreon|ko-fi|paypal|buymeacoffee|liberapay|opencollective|donat)", re.I)
        for name in ("README.md", "NOTICE", "ATTRIBUTION.md"):
            self.assertIsNone(links.search(util.slurp(os.path.join(util.ROOT, name), text=True)), name)
        header, _, _ = parse_table(util.slurp(os.path.join(TABLES, "fbneo.tsv"), text=True))
        self.assertIn("LICENSE.fbneo.txt", header["licence"][0])

    def test_harness_source_is_published(self):
        """FBNeo's licence asks for changes to its code to be public: the harness is in the repo."""
        cpp = util.slurp(os.path.join(TOOLS, "fbneo", "fbneo_dump.cpp"), text=True)
        self.assertIn('#include "retro_input.cpp"', cpp)
        self.assertIn("RefreshControllers();", cpp)
        sh = util.slurp(os.path.join(TOOLS, "fbneo", "build_fbneo_dump.sh"), text=True)
        self.assertIn("pgrep -x 'soong_ui|ninja'", sh)   # never while an AOSP build runs
        self.assertNotIn("link.T", re.sub(r"#.*", "", sh).replace("link.T export", ""))


class FbneoMerge(util.TestCase):
    """merge.py on a small fbneo_dump.cpp output: devices, macros, extras, filters."""

    def test_rows_from_the_dump(self):
        rows, layouts, version = merge.fbneo_rows(os.path.join(FIX, "fbneo_dump.txt"),
                                                  {"robotron": {"class": "twinstick", "ways": 8}})
        self.assertEqual("GIT85c89235d", version)
        self.assertEqual({"sf2", "sf2ua", "kof98", "robotron", "opwolf", "mjtest"}, set(rows))
        text = merge.render("fbneo", rows, layouts, header(core="fbneo"))
        _, lay, games = parse_table(text)
        self.assertEqual(["=sf2"], games["sf2ua"])
        names = dict(p.split(":") for p in games["sf2"][5].split(";"))
        self.assertEqual(["y", "x", "l", "b", "a", "r", "l2=3x Punch", "r2=3x Kick"], lay[names["c"]])
        self.assertEqual(["y", "x", "r", "b", "a", "r2", "l=3x Punch", "l2=3x Kick"], lay[names["m"]])
        self.assertEqual("Weak Punch|Medium Punch|Strong Punch|Weak Kick|Medium Kick|Strong Kick", games["sf2"][6])
        k = dict(p.split(":") for p in games["kof98"][5].split(";"))
        self.assertEqual(["b", "a", "y", "x", "l=CD", "r=AB", "l2=BCD", "r2=ABC", "l3=Select"], lay[k["c"]])
        self.assertEqual(["y", "x", "l", "b", "a=AB"], lay[k["6"]])
        self.assertEqual("neogeo", games["kof98"][1])
        self.assertEqual(["-", "twinstick", "2", "8", "0"], games["robotron"][:5])
        self.assertEqual("r_x=Fire Left / Right;r_y=Fire Up / Down", games["robotron"][7])
        self.assertEqual("lightgun", games["opwolf"][1])
        self.assertEqual("2", games["opwolf"][4])                         # mouse buttons are its buttons
        self.assertEqual("l_x=Gun X;l_y=Gun Y", games["opwolf"][7])
        self.assertEqual(("mahjong", "keyboard"), (games["mjtest"][1], games["mjtest"][7]))

    def test_a_cut_dump_is_refused(self):
        text = fixture("fbneo_dump.txt")
        bad = self.write("cut.txt", text[:text.index("E\tkof98")])
        with self.assertRaises(merge.MergeError):
            merge.fbneo_rows(bad)
        with self.assertRaises(merge.MergeError):
            merge.fbneo_rows(self.write("nov.txt", text.replace("V\tGIT85c89235d\t9\n", "")))


class PortNames(util.TestCase):
    """Phase 3: mame_portnames.py on excerpts in MAME's shape (tests/fixtures/arcade_inputs/mamesrc)."""

    def setUp(self):
        super().setUp()
        self.res = ports.scan(os.path.join(FIX, "mamesrc"))

    def test_include_modify_macros_and_players(self):
        """PORT_INCLUDE, PORT_MODIFY naming the punches, a driver macro with #p for the kicks; player 2's
        names (PORT_PLAYER(2), "P2 ...") never reach player 1; "P1 " stripped."""
        f = self.res["fighter"]
        self.assertEqual((6, 6), (f["highest"], f["count"]))
        self.assertEqual(["Jab Punch", "Strong Punch", "Fierce Punch", "Short Kick", "Forward Kick", "Roundhouse Kick"],
                         f["labels"])
        self.assertEqual(f, self.res["fighterj"])   # a clone with the same ports

    def test_missing_names_are_generic(self):
        self.assertEqual(["", "", ""], self.res["noname"]["labels"])
        self.assertEqual(["Fire", ""], self.res["other"]["labels"])   # another file's block; "P1 Button 2" generic

    def test_a_dip_switch_on_the_bits_takes_the_button_away(self):
        self.assertEqual((2, 2), (self.res["twobutton"]["highest"], self.res["twobutton"]["count"]))

    def test_button3_only_and_pedals(self):
        d = self.res["driver"]
        self.assertEqual((3, 1), (d["highest"], d["count"]))
        self.assertEqual(["", "", "Gear Shift"], d["labels"])
        self.assertEqual({"IPT_PEDAL": "", "IPT_PEDAL2": "Brake Pedal"}, d["pedals"])
        self.assertIn("IPT_PADDLE", d["analog"])

    def test_disagreeing_fields_are_generic(self):
        self.assertEqual(["", "Bomb"], self.res["conflict"]["labels"])

    def test_ports_from_devices_and_comments(self):
        self.assertNotIn("devices", self.res)   # INPUT 0: the ports come from devices
        self.assertNotIn("Hidden", repr(self.res))

    def test_merge_places_buttons_only_when_listxml_agrees(self):
        """-listxml's count for a paddle game (~1) and the ports' one button at index 3: positions known;
        a stick game whose highest index disagrees keeps the generic names; pedals become R2 / L2."""
        row = {"buttons": "~1"}
        merge.apply_portnames(row, self.res["driver"], pedals=True)
        self.assertEqual(("3", "||Gear Shift", "r2=Accelerate;l2=Brake Pedal"),
                         (row["buttons"], row["labels"], row["extras"]))
        row = {"buttons": "6"}
        merge.apply_portnames(row, self.res["fighter"], pedals=True)
        self.assertEqual("Jab Punch|Strong Punch|Fierce Punch|Short Kick|Forward Kick|Roundhouse Kick", row["labels"])
        row = {"buttons": "4"}
        merge.apply_portnames(row, self.res["fighter"], pedals=True)
        self.assertNotIn("labels", row)
        row = {"buttons": "~2"}
        merge.apply_portnames(row, self.res["driver"], pedals=False)   # count 1 is not 2: unsure
        self.assertEqual(("~2", None, None), (row["buttons"], row.get("labels"), row.get("extras")))

    def test_mame2003_counts_that_differ_stay_generic(self):
        """D5: MAME 2003-Plus takes MAME 0.289's names by set name only where controls.c's button count is
        the same; a set whose count differs keeps generic names and is reported."""
        names = {"sf2": {"highest": 6, "count": 6, "labels": ["Jab Punch", "Strong Punch", "Fierce Punch",
                                                                "Short Kick", "Forward Kick", "Roundhouse Kick"],
                         "pedals": {}, "analog": []},
                 "kof98": {"highest": 3, "count": 3, "labels": ["A", "B", "C"], "pedals": {}, "analog": []}}
        mismatches = []
        rows, _, _ = merge.mame2003_rows(fixture("controls.c"), fixture("mame2003.c"),
                                         os.path.join(FIX, "mame2003-plus.xml"), names, mismatches)
        self.assertEqual("Jab Punch|Strong Punch|Fierce Punch|Short Kick|Forward Kick|Roundhouse Kick", rows["sf2"]["labels"])
        self.assertNotIn("labels", rows["kof98"])   # controls.c says 4 buttons, MAME 0.289's ports 3
        self.assertEqual([("kof98", "4", 3, 3)], mismatches)

    def test_mame2003_names_in_its_own_numbering(self):
        """review44 round 2 (rr2-4): MAME 0.289's names go on MAME 2003-Plus's own button numbers where
        the order is proven by position. MAME 0.289 renumbered Mortal Kombat: its button 1 is High
        Punch, MAME 2003-Plus's Low Punch (midtunit.c). Mortal Kombat II reads three of player 1's
        buttons from a port with no joystick, coin or start: tied by review."""
        mame_labels = ["High Punch", "Block", "High Kick", "Low Punch", "Low Kick", "Block 2"]
        want = ["Low Punch", "Low Kick", "High Punch", "High Kick", "Block", "Block 2"]
        pn = {"highest": 6, "count": 6, "labels": mame_labels, "pedals": {}, "analog": [],
              "bits": {"up": [("IN0", 1)], "down": [("IN0", 2)], "left": [("IN0", 4)], "right": [("IN0", 8)],
                       1: [("IN0", 16)], 2: [("IN0", 32)], 3: [("IN0", 64)], "coin": [("IN1", 1)],
                       "start": [("IN1", 4)], 4: [("IN2", 1)], 5: [("IN2", 2)], 6: [("IN2", 4)]}}
        m078 = {"up": {("#0", 1)}, "down": {("#0", 2)}, "left": {("#0", 4)}, "right": {("#0", 8)}, 3: {("#0", 16)},
                5: {("#0", 32)}, 4: {("#0", 64)}, "coin": {("#1", 1)}, "start": {("#1", 4)}, 1: {("#2", 1)},
                2: {("#2", 2)}, 6: {("#2", 4)}}
        bo = merge.button_order
        order, why = bo.order_map(bo.from_masks(m078), bo.from_masks(pn["bits"]), 6)
        self.assertIsNone(order, "the third port has no anchor: not proven by the anchors alone")
        self.assertIn("not tied", why)
        order, _ = bo.order_map(bo.from_masks(m078), bo.from_masks(pn["bits"]), 6, merge.M2003_REVIEWED_UNITS["mk2"])
        self.assertEqual({1: 4, 2: 5, 3: 1, 4: 3, 5: 2, 6: 6}, order)
        self.assertEqual(want, merge.portnames_in_order(pn, order)["labels"])
        self.assertIsNone(merge.portnames_in_order(pn, None))
        self.assertEqual(mame_labels, pn["labels"])   # the input is left as it is
        # The shipped tables: MAME 2003-Plus's numbering there, as its RetroArch shows the buttons, and
        # MAME 0.289's own in mame.tsv.
        def rows(name):
            with open(os.path.join(TABLES, name), encoding="utf-8") as f:
                return {r[0]: r for r in (line.rstrip("\n").split("\t") for line in f if not line.startswith("#"))}
        m2003, mame = rows("mame2003_plus.tsv"), rows("mame.tsv")
        for name in ("mk", "mk2"):
            self.assertEqual("|".join(want), m2003[name][7], name)
            self.assertEqual("|".join(mame_labels), mame[name][7], name)
        self.assertEqual("Low Punch|Low Kick|High Punch|High Kick|Block|Run", m2003["mk3"][7])

    def ports_of(self, text, report=None, **files):
        """summarise() of set "game", from a driver x/game.cpp with this text; files: other sources."""
        self.write("src/mame/x/game.cpp", text + 'GAME( 1990, game, 0, x, game, x, x, ROT0, "X", "Game", 0 )\n')
        for name, body in files.items():
            self.write("src/mame/" + name.replace("__", "/") + (".h" if name.endswith("_h") else ".cpp"), body)
        return ports.scan(self.path(""), report=report).get("game")

    @staticmethod
    def block(*fields, name="game"):
        return 'INPUT_PORTS_START( %s )\nPORT_START("IN0")\n%s\nINPUT_PORTS_END\n' % (name, "\n".join(fields))

    ONE = 'PORT_BIT( 0x01, IP_ACTIVE_LOW, IPT_BUTTON1 ) PORT_NAME("Shot")'
    TWO = 'PORT_BIT( 0x02, IP_ACTIVE_LOW, IPT_BUTTON2 ) PORT_NAME("Bomb")'

    def test_a_macro_made_of_other_macros(self):
        """konami/konamipt.h's shape: the macro a driver names holds only another macro."""
        header = ("#define INNER(p, b2) \\\n\tPORT_BIT( 0x01, IP_ACTIVE_LOW, IPT_BUTTON1 ) PORT_PLAYER(p) \\\n"
                  "\tPORT_BIT( 0x02, IP_ACTIVE_LOW, b2 ) PORT_PLAYER(p)\n"
                  "#define OUTER(p) INNER(p, IPT_BUTTON2)\n")
        r = self.ports_of(self.block("OUTER(1)"), x__pt_h=header)
        self.assertEqual((2, 2), (r["highest"], r["count"]))
        self.assertEqual({1: [("IN0", 1)], 2: [("IN0", 2)]}, r["bits"])

    def test_a_macro_that_could_be_two_leaves_the_set_out_and_says_so(self):
        report = merge.collections.Counter()
        macro = "#define FIELD PORT_BIT( 0x02, IP_ACTIVE_LOW, IPT_BUTTON%d )\n"
        self.assertIsNone(self.ports_of(self.block(self.ONE, "FIELD"), report, y__a_h=macro % 2, z__b_h=macro % 3))
        self.assertEqual({"MAME's ports not read: several different macros FIELD": 1}, dict(report))

    DIPS = ("#ifdef X\n#define DIPS PORT_DIPNAME( 0x0%d, 0, 0 )\n"
            "#else\n#define DIPS PORT_DIPNAME( 0x0%d, 0, 0 )\n#endif\n")

    def test_a_dip_switch_macro_that_could_be_two_changes_nothing(self):
        report = merge.collections.Counter()
        r = self.ports_of(self.DIPS % (4, 8) + self.block(self.ONE, self.TWO, "DIPS"), report)
        self.assertEqual((["Shot", "Bomb"], {}), (r["labels"], dict(report)))

    def test_a_dip_switch_macro_that_may_take_a_buttons_bit_leaves_the_set_out(self):
        report = merge.collections.Counter()
        parent = self.block(self.ONE, self.TWO, name="parent")
        game = 'INPUT_PORTS_START( game )\nPORT_INCLUDE( parent )\nPORT_MODIFY("IN0")\nDIPS\nINPUT_PORTS_END\n'
        self.assertIsNone(self.ports_of(self.DIPS % (2, 4) + parent + game, report))
        self.assertEqual({"MAME's ports not read: several different macros DIPS": 1}, dict(report))

    def test_a_button_behind_a_macro_of_any_name(self):
        """The type alone, one with an argument, and a whole field whose macro is named PORT_*."""
        field = 'PORT_BIT( 0x02, IP_ACTIVE_LOW, %s ) PORT_NAME("Bomb")'
        for define, use in (("FIRE2 IPT_BUTTON2", field % "FIRE2"), ("FIRE(n) IPT_BUTTON##n", field % "FIRE(2)"),
                            ("PORT_FIRE2 " + self.TWO, "PORT_FIRE2")):
            with self.subTest(define):
                r = self.ports_of("#define %s\n" % define + self.block(self.ONE, use))
                self.assertEqual((2, ["Shot", "Bomb"]), (r["count"], r["labels"]))

    def test_a_field_of_an_unknown_type_leaves_the_set_out(self):
        report = merge.collections.Counter()
        self.assertIsNone(self.ports_of(self.block(self.ONE, "PORT_BIT( 0x02, IP_ACTIVE_LOW, FIRE2 )"), report))
        self.assertEqual({"MAME's ports not read: a field of an unknown type: FIRE2": 1}, dict(report))

    def test_a_macros_argument_is_not_put_into_a_string(self):
        r = self.ports_of('#define FIRE(a) PORT_BIT( 0x01, IP_ACTIVE_LOW, IPT_BUTTON##a ) PORT_NAME("Fire a shot")\n'
                          + self.block("FIRE(1)"))
        self.assertEqual(["Fire a shot"], r["labels"])

    def test_code_under_if_0_is_not_read(self):
        dead = 'PORT_BIT( 0x01, IP_ACTIVE_LOW, IPT_BUTTON1 ) PORT_NAME("Dead")'
        r = self.ports_of("#if 0\n" + self.block(dead) + "#endif\n"
                          + self.block("#if 0", dead, "#else", self.ONE, "#endif", "#if 1", self.TWO, "#else", dead, "#endif"))
        self.assertEqual(["Shot", "Bomb"], r["labels"])

    def test_the_cocktail_side_is_not_player_1(self):
        r = self.ports_of(self.block(self.ONE, self.TWO + " PORT_COCKTAIL"))
        self.assertEqual((1, 1, ["Shot"]), (r["highest"], r["count"], r["labels"]))

    def test_pedals_that_disagree_are_generic(self):
        pedal = 'PORT_BIT( 0xff, 0x00, IPT_PEDAL ) PORT_NAME("%s") PORT_CONDITION("DSW", 0x01, EQUALS, 0x0%d)'
        r = self.ports_of(self.block(pedal % ("Gas", 0), pedal % ("Boost", 1)))
        self.assertEqual({"IPT_PEDAL": ""}, r["pedals"])

    def test_a_tag_that_is_no_text_leaves_out_only_its_set(self):
        report = merge.collections.Counter()
        other = self.block(self.ONE, name="fine") + 'GAME( 1990, fine, 0, x, fine, x, x, ROT0, "X", "Fine", 0 )\n'
        self.assertIsNone(self.ports_of(self.block(self.ONE, "PORT_START(TAG)", self.ONE), report, x__fine=other))
        self.assertEqual({"MAME's ports not read: a port tag that is no text: TAG": 1}, dict(report))
        self.assertIn("fine", ports.scan(self.path("")))

    def test_a_comment_after_a_digit_separator_is_still_a_comment(self):
        r = self.ports_of("static constexpr int CLOCK = 384'000;\n" + self.block(self.ONE, "// " + self.TWO))
        self.assertEqual(["Shot"], r["labels"])

    def test_a_tree_without_drivers_is_refused(self):
        os.makedirs(self.path("mamesrc", "src", "mame"))
        with self.assertRaisesRegex(merge.MergeError, "no driver"):
            merge.portnames_for(self.path(""))

    def test_default_names_from_inpttype(self):
        self.assertEqual({"BUTTON1": "%p Button 1", "BUTTON2": "%p Button 2"}, ports.default_names(
            'INPUT_PORT_DIGITAL_TYPE(  1, PLAYER1,  BUTTON1,  N_p("input-name", "%p Button 1"), x)\n'
            'INPUT_PORT_DIGITAL_TYPE(  1, PLAYER1,  BUTTON2,  N_p("input-name", "%p Button 2"), x)\n'
            'INPUT_PORT_DIGITAL_TYPE(  2, PLAYER2,  BUTTON1,  N_p("input-name", "%p Button 1"), x)\n'))


# The parser's measured accuracy against FinalBurn Neo's names, for the sets both tables name
# (arcade_controls_plan.md §14): same number of buttons, and MAME's names also found among
# FinalBurn Neo's for the game. Measured 80.7% and 92.0% with the 2026-11-27 cores. The committed
# tables carry CANON's names (merge.py), and CANON alone lifts the names figure to 96.4% (and positions
# from 81.7% to 84.9%) by giving MAME's labels the words FinalBurn Neo also uses: the parser's own
# figures are the ones without CANON, the same on 2026-12-02 as before it. The floors sit below both.
CROSSCHECK_SAME_COUNT = 0.75
MARKED_FLOOR = 80
CROSSCHECK_NAMES = 0.85


class CrossCheck(util.TestCase):
    def test_mame_names_against_fbneo(self):
        res = merge.crosscheck(os.path.join(TABLES, "mame.tsv"), os.path.join(TABLES, "fbneo.tsv"))
        self.assertGreater(res["sets"], 300)
        self.assertGreaterEqual(res["sameCount"] / res["sets"], CROSSCHECK_SAME_COUNT)
        self.assertGreaterEqual(res["anywhere"] / res["named"], CROSSCHECK_NAMES)
        # The report: one line per disagreement, never shipped (it is not under mods/).
        report = self.path("crosscheck.txt")
        merge.main(["crosscheck", os.path.join(TABLES, "mame.tsv"), os.path.join(TABLES, "fbneo.tsv"), report])
        self.assertEqual(len(res["lines"]), len(util.slurp(report, text=True).strip().split("\n")))


class Vocabulary(util.TestCase):
    """The translated arcade terms: merge.py terms over the committed tables gives exactly the patch's
    ps3xmb/buttonmap/arcade_terms.txt (each in uiStrings(), NanoButtonMapReaders_test)."""

    def test_terms_file_matches_the_tables(self):
        patch = util.thimsy_patch(text=True)
        head = "diff --git a/frameworks/base/cmds/gammaos-nano/ps3xmb/buttonmap/arcade_terms.txt "
        start = patch.index(head)
        end = patch.find("\ndiff --git ", start + 1)
        lines = [line[1:] for line in patch[start:end].split("\n") if line.startswith("+") and not line.startswith("+++")]
        shipped = [line for line in lines if line and not line.startswith("#")]
        want = merge.terms([os.path.join(TABLES, n) for n in ("fbneo.tsv", "mame.tsv", "mame2003_plus.tsv")])
        self.assertEqual(want, shipped)
        for term in merge.VOCAB:
            self.assertIn(term, shipped)
        self.assertNotIn("AB", shipped)    # printed letters stay as they are


class Canon(util.TestCase):
    """Build 44: fewer names for one action in the tables (merge.py CANON), FinalBurn Neo's
    placeholders, MAME's device tags, and the terms rule."""

    def test_groups_rename_only_whole_groups(self):
        self.assertEqual(["Weak Punch", "Medium Punch", "Strong Punch", "Weak Kick", "Medium Kick", "Strong Kick"],
                         merge.canon_labels(["Jab Punch", "Strong Punch", "Fierce Punch", "Short Kick", "Forward Kick",
                                             "Roundhouse Kick"]))
        # Street Fighter's 1987 names for the kicks.
        self.assertEqual(["Weak Kick", "Medium Kick", "Strong Kick"],
                         merge.canon_labels(["Quick Kick", "Strong Kick", "Fierce Kick"]))
        # "Strong Punch" alone is FinalBurn Neo's heavy punch and MAME's medium one: left as it is.
        self.assertEqual(["Strong Punch", "", "Jab Punch"], merge.canon_labels(["Strong Punch", "", "Jab Punch"]))
        self.assertEqual(["Weak Punch", "Medium Punch", "Strong Punch"],
                         merge.canon_labels(["Weak Punch", "Medium Punch", "Strong Punch"]))   # FBNeo's already
        # JoJo's attacks, in any order, each once.
        self.assertEqual(["Weak Attack", "Medium Attack", "Strong Attack", "Stand", "", ""],
                         merge.canon_labels(["Light", "Medium", "Strong", "Stand", "", ""]))
        self.assertEqual(["Light", "Light", "Medium", "Strong"],
                         merge.canon_labels(["Light", "Light", "Medium", "Strong"]))   # not each once
        # The names without "Punch" and "Kick" (MAME's tenthdeg): "Strong" alone is the medium punch.
        self.assertEqual(["Weak Punch", "Medium Punch", "Strong Punch", "Weak Kick", "Medium Kick", "Strong Kick",
                          "Counter"],
                         merge.canon_labels(["Jab", "Strong", "Fierce", "Short", "Forward", "Roundhouse", "Counter"]))
        self.assertEqual(["Strong", "Jab"], merge.canon_labels(["Strong", "Jab"]))

    def test_mame2003_plus_keeps_capcoms_names(self):
        """MAME 2003-Plus shows its own controls.c names in RetroArch ("B2: Strong Punch" on sf2's
        medium punch): its table keeps MAME's Jab / Strong / Fierce, so "Strong Punch" names the same
        button in the menu and on the map. JoJo's group and the synonyms still apply."""
        groups = merge.CANON_GROUPS_BY_CORE["mame2003_plus"]
        capcom = ["Jab Punch", "Strong Punch", "Fierce Punch", "Short Kick", "Forward Kick", "Roundhouse Kick"]
        self.assertEqual(capcom, merge.canon_labels(capcom, groups))
        self.assertEqual(["Weak Attack", "Medium Attack", "Strong Attack", "Stand"],
                         merge.canon_labels(["Light", "Medium", "Strong", "Stand"], groups))
        self.assertEqual(["Accelerator", "Brake", "Turbo"],
                         merge.canon_labels(["Gas", "Brake Button", "Turbo Button"], groups))

    def test_synonyms_and_spelling(self):
        self.assertEqual(["Accelerator", "Brake", "Gear Shift", "Gear Shift", "Accelerator"],
                         merge.canon_labels(["Gas", "Brake Switch", "Shifter", "Gear Change", "Accel"]))
        self.assertEqual(["Gas Pedal", "Brake Pedal", "Shift Up"], merge.canon_labels(["Gas Pedal", "Brake Pedal", "Shift Up"]))
        self.assertEqual(["Turbo", "Left Lever Turbo Button"],
                         merge.canon_labels(["Turbo Button", "Left Lever Turbo Button"]))
        # The analog pedals keep their own names (translated terms, which Nano's tests show as they are).
        self.assertEqual("r2=Accelerate;l2=Brake Pedal", merge.canon_extras("r2=Accelerate;l2=Brake Pedal"))
        self.assertEqual(["Collect", "Right Hop/P2 Start", "Gasoline"],
                         merge.canon_labels(["Colect", "Right Hop/P2 Starrt", "Gasoline"]))   # words, never parts
        self.assertEqual("r2=Accelerator;l2=Brake;keyboard", merge.canon_extras("r2=Accel;l2=Brake Switch;keyboard"))
        row = merge.canon_row({"labels": "Jab Punch|Strong Punch|Fierce Punch", "extras": "r2=Gas"})
        self.assertEqual(("Weak Punch|Medium Punch|Strong Punch", "r2=Accelerator"), (row["labels"], row["extras"]))

    def test_render_writes_canon_names(self):
        rows = {"sf2": {"parent": "", "class": "stick", "players": "2", "ways": "8", "buttons": "6", "layout": "dev",
                        "labels": "Jab Punch|Strong Punch|Fierce Punch|Short Kick|Forward Kick|Roundhouse Kick"}}
        _, _, games = parse_table(merge.render("mamearcade", rows, [("1", "b,a")], header()))
        self.assertEqual("Weak Punch|Medium Punch|Strong Punch|Weak Kick|Medium Kick|Strong Kick", games["sf2"][6])
        self.assertIn("Jab Punch", rows["sf2"]["labels"])   # the caller's rows are left alone
        _, _, games = parse_table(merge.render("mame2003_plus", rows, [("1", "b,a")], header(core="mame2003_plus")))
        self.assertEqual(rows["sf2"]["labels"], games["sf2"][6])

    def test_fbneo_placeholders_are_no_names(self):
        self.assertEqual("", merge.fb_label("P1 All Attacks (Fake)"))
        self.assertEqual("", merge.fb_label("P1 Not in use 2"))
        self.assertEqual("", merge.fb_label("P1 Unused"))
        self.assertEqual("Start/Collect", merge.fb_label("P1 Start/Collect"))   # a real shared button
        self.assertEqual("Weak Punch", merge.fb_label("P1 Weak Punch"))

    def test_mame_device_tags_are_dropped(self):
        self.assertEqual("Gear Up", ports.clean_name("mainpcb:Gear Up"))
        self.assertEqual("Gear Up", ports.clean_name("P1 mainpcb:Gear Up"[3:]))
        self.assertEqual("B1: x", ports.clean_name("B1: x"))       # not a tag (upper case)
        self.assertEqual("Shoot: Up", ports.clean_name("Shoot: Up"))

    def test_the_committed_tables_use_them(self):
        for name in ("mame.tsv", "mame2003_plus.tsv"):
            _, _, rows = parse_table(util.slurp(os.path.join(TABLES, name), text=True))
            with self.subTest(name):
                if name == "mame.tsv":
                    self.assertEqual(["Weak Punch", "Medium Punch", "Strong Punch", "Weak Kick", "Medium Kick",
                                      "Strong Kick"], labels_of(rows, "sf2"))
                    self.assertEqual(["Weak Punch", "Medium Punch", "Strong Punch", "Weak Kick", "Medium Kick",
                                      "Strong Kick", "Counter"], labels_of(rows, "tenthdeg"))
                else:   # as the core names them in RetroArch's Controls menu
                    self.assertEqual(["Jab Punch", "Strong Punch", "Fierce Punch", "Short Kick", "Forward Kick",
                                      "Roundhouse Kick"], labels_of(rows, "sf2"))
                self.assertEqual(["Weak Attack", "Medium Attack", "Strong Attack", "Stand", "", ""],
                                 labels_of(rows, "jojo"))
                self.assertEqual(["Accelerator", "Brake", "Turbo"], labels_of(rows, "f1gp2"))
        _, _, fb = parse_table(util.slurp(os.path.join(TABLES, "fbneo.tsv"), text=True))
        self.assertEqual(["Weak Attack", "Medium Attack", "Strong Attack", "Stand", "", ""], labels_of(fb, "jojo"))
        for name in ("mame.tsv", "mame2003_plus.tsv", "fbneo.tsv"):
            text = util.slurp(os.path.join(TABLES, name), text=True)
            with self.subTest(name):
                self.assertNotIn("pcb:", text)
                self.assertNotIn("Not in use", text)
                if name == "fbneo.tsv":   # MAME's own drivers may say "(Fake)" of a real input
                    self.assertNotIn("(Fake)", text)
                self.assertNotRegex(text, r"\b(Colect|Starrt)\b")
                self.assertNotIn("\tTurbo Button", text)   # a whole label ("Left Lever Turbo Button" stays)
                self.assertNotIn("|Turbo Button", text)
                if name != "mame2003_plus.tsv":
                    self.assertNotRegex(text, r"\b(Jab Punch|Fierce Punch|Roundhouse Kick)\b")

    def test_terms_rule(self):
        for no in ("AB", "B", "7", "Button 3", "Button X", "Button 3 (rotate)", "P2 Start", "Shoot / Block",
                   "Unknown", "Not in use 2"):
            self.assertFalse(merge.is_term(no), no)
        for yes in ("High Punch", "Up/Down (Right Stick)", "3x Punch", "Smart Bomb"):
            self.assertTrue(merge.is_term(yes), yes)
        t = merge.terms([os.path.join(TABLES, n) for n in ("fbneo.tsv", "mame.tsv", "mame2003_plus.tsv")])
        for term in merge.VOCAB_MORE + ("1st Gear", "Shift Up", "Hyperspace"):
            self.assertIn(term, t)
        # Gambling machines' words don't count.
        self.assertNotIn("Take Score", t)
        self.assertNotIn("Hold 3", t)


bo = load("button_order")
fbsrc = load("fbneo_src")
m078 = load("mame078_ports")


class ButtonOrder(util.TestCase):
    """Plan §15.6: another emulator's button k is MAME's button k only by where both read it (the same
    bit of the same port), never by its name."""

    mame = {1: [("P1", 1)], 2: [("P1", 2)], 3: [("P1", 0)], "up": [("P1", 4)], "down": [("P1", 5)],
            "left": [("P1", 6)], "right": [("P1", 7)]}

    def test_tied_by_the_joystick_and_renumbered(self):
        # Sega System 16 in FinalBurn Neo: fire 1-3 on bits 0-2, MAME's BUTTON3 on bit 0.
        fb = {1: [("Joy", 0)], 2: [("Joy", 1)], 3: [("Joy", 2)], "up": [("Joy", 4)], "down": [("Joy", 5)]}
        self.assertEqual(({1: 3, 2: 1, 3: 2}, ""), bo.order_map(fb, self.mame, 3))
        ok, why = bo.same_order(fb, self.mame, 3)
        self.assertFalse(ok)
        self.assertIn("1 is MAME's 3", why)

    def test_a_button_off_the_joysticks_port_is_not_proven(self):
        fb = {1: [("Joy", 1)], 2: [("Joy", 2)], 3: [("Extra", 0)], "up": [("Joy", 4)], "down": [("Joy", 5)]}
        self.assertIsNone(bo.order_map(fb, self.mame, 3)[0])
        # One anchor is not enough to tie a port, and anchors that disagree tie nothing.
        self.assertEqual({}, bo.tie_units({"up": [("Joy", 4)]}, self.mame))
        self.assertEqual({}, bo.tie_units({"up": [("Joy", 4)], "down": [("Joy", 6)]}, self.mame))

    def test_a_reviewed_port_table(self):
        mame = {1: [("IN0", 4)], 2: [("IN0", 5)], 3: [("IN1", 0)]}
        fb = {1: [("CpsInp001", 4)], 2: [("CpsInp001", 5)], 3: [("CpsInp011", 0)]}
        units = {"CpsInp001": ("IN0", 0), "CpsInp011": ("IN1", 0)}
        self.assertEqual((True, ""), bo.same_order(fb, mame, 3, units))
        self.assertFalse(bo.same_order({1: [("CpsInp001", 5)], 2: [("CpsInp001", 4)], 3: [("CpsInp011", 0)]},
                                       mame, 3, units)[0])
        self.assertFalse(bo.same_order(fb, mame, 2, units)[0])     # buttons not 1..N on both sides

    def test_masks_and_fbneo_inputs(self):
        self.assertEqual({1: [("IN0", 4)], 2: None, 3: None},
                         bo.from_masks({1: [("IN0", 0x10)], 2: [("IN0", 0x30)], 3: [("IN0", 1), ("IN1", 1)]}))
        self.assertEqual({1: [("CpsInp001", 4)], 2: None}, bo.from_fbneo({1: ("CpsInp001", 4), 2: None}))


FBNEO_SRC = r'''
static struct BurnInputInfo FooInputList[] = {
	{"P1 Coin"  , BIT_DIGITAL, DrvJoy1 + 0, "p1 coin"  },
	{"P1 Up"    , BIT_DIGITAL, DrvJoy2 + 4, "p1 up"    }, // *((UINT16*) is no comment start
	{"P1 Fire 1", BIT_DIGITAL, DrvJoy2 + 0, "p1 fire 1"},
	{"P1 Fire 2", BIT_DIGITAL, &DrvReset  , "p1 fire 2"},
	{"P1 Dial"  , BIT_ANALOG_REL, DrvAxis + 0, "p1 fire 3"},
	{"P2 Fire 1", BIT_DIGITAL, DrvJoy3 + 0, "p2 fire 1"},
};
STDINPUTINFO(Foo)
static struct BurnInputInfo BarInputList[] = {
	{"P1 Fire 1", BIT_DIGITAL, CpsInp001[5], "p1 fire 1"},
};
STDINPUTINFOSPEC(Baz, BarInputList)
struct BurnDriver BurnDrvFoo = {
	"foo", NULL, NULL, NULL, "1990", "Foo\0", NULL, "X", "Y", NULL, NULL, NULL, NULL,
	0, 2, 0, 0, 0, NULL, FooRomInfo, FooRomName, NULL, NULL, NULL, NULL, FooInputInfo, FooDIPInfo,
};
struct BurnDriverD BurnDrvBaz = {
	"baz", "foo", NULL, NULL, "1990", "Baz\0", NULL, "X", "Y", NULL, NULL, NULL, NULL,
	0, 2, 0, 0, 0, NULL, BazRomInfo, BazRomName, NULL, NULL, NULL, NULL, BazInputInfo, NULL,
};
'''

M078_SRC = r'''
#define MY_JOY(n) \
	PORT_BIT( 0x01, IP_ACTIVE_LOW, IPT_JOYSTICK_UP | IPF_8WAY | IPF_PLAYER##n ) \
	PORT_BIT( 0x02, IP_ACTIVE_LOW, IPT_JOYSTICK_DOWN | IPF_8WAY | IPF_PLAYER##n )
INPUT_PORTS_START( foo )
	PORT_START	/* IN0 */
	PORT_BIT( 0x01, IP_ACTIVE_LOW, IPT_COIN1 )
	PORT_DIPNAME( 0x02, 0x02, DEF_STR( Unknown ) )
	PORT_START	/* IN1 */
	MY_JOY(1)
	PORT_BIT( 0x10, IP_ACTIVE_LOW, IPT_BUTTON2 | IPF_PLAYER1 )
	PORT_BIT( 0x20, IP_ACTIVE_LOW, IPT_BUTTON1 )
	PORT_BIT( 0x40, IP_ACTIVE_LOW, IPT_BUTTON1 | IPF_COCKTAIL )
	PORT_BIT( 0x80, IP_ACTIVE_LOW, IPT_BUTTON1 | IPF_PLAYER2 )
INPUT_PORTS_END
GAME( 1990, foo, 0, foo, foo, 0, ROT0, "X", "Foo" )
GAMEB( 1991, bar, foo, neogeo, foo, foo, 0, ROT0, "X", "Bar" )
'''


class SourceReaders(util.TestCase):
    """fbneo_src.py and mame078_ports.py read where the emulators read each button, as text."""

    def test_fbneo_input_lists_and_drivers(self):
        self.write("d_x.cpp", FBNEO_SRC)
        res = fbsrc.scan(self.path("d_x.cpp"))
        self.assertEqual({1: ("DrvJoy2", 0), 2: None, 3: None, "coin": ("DrvJoy1", 0), "up": ("DrvJoy2", 4)},
                         res["foo"])
        self.assertEqual({1: ("CpsInp001", 5)}, res["baz"])

    def test_mame078_ports_by_order(self):
        self.write("src/drivers/x.c", M078_SRC)
        res = m078.scan(self.path(""))
        self.assertEqual({"coin": {("#0", 1)}, "up": {("#1", 1)}, "down": {("#1", 2)}, 1: {("#1", 0x20)},
                          2: {("#1", 0x10)}}, res["foo"])
        self.assertIn("bar", res)

    def m2003_labels(self, defines, *fields):
        """(sf2's names in MAME 2003-Plus's table, the reader's report): MAME 0.289 has its buttons 1 to 6
        on bits 4 to 9 of the joystick's port, this driver has these fields beside 3 to 6."""
        joy = ["PORT_BIT( 0x%x, IP_ACTIVE_LOW, IPT_JOYSTICK_%s )" % (1 << i, d)
               for i, d in enumerate(("UP", "DOWN", "LEFT", "RIGHT"))]
        rest = ["PORT_BIT( 0x%x, IP_ACTIVE_LOW, IPT_BUTTON%d )" % (8 << k, k) for k in range(3, 7)]
        self.write("src/drivers/sf2.c", defines + "INPUT_PORTS_START( sf2 )\nPORT_START\n%s\nINPUT_PORTS_END\n"
                   % "\n".join(joy + rest + list(fields)) + 'GAME( 1991, sf2, 0, x, sf2, 0, ROT0, "X", "Y" )\n')
        bits = {k: [("IN0", 8 << k)] for k in range(1, 7)}
        bits.update({d: [("IN0", 1 << i)] for i, d in enumerate(("up", "down", "left", "right"))})
        names = {"sf2": {"highest": 6, "count": 6, "labels": list("ABCDEF"), "pedals": {}, "analog": [], "bits": bits}}
        report = merge.collections.Counter()
        rows, _, _ = merge.mame2003_rows(fixture("controls.c"), fixture("mame2003.c"),
                                         os.path.join(FIX, "mame2003-plus.xml"), names,
                                         m078=m078.scan(self.path(""), report=report))
        return rows["sf2"]["labels"], dict(report)

    B1, B2 = "PORT_BIT( 0x20, IP_ACTIVE_LOW, IPT_BUTTON1 )", "PORT_BIT( 0x10, IP_ACTIVE_LOW, IPT_BUTTON2 )"

    def test_mame078_a_dip_switch_macro_that_could_be_two_keeps_the_order_proven(self):
        """Buttons 1 and 2 are swapped against MAME 0.289: without the proof the names go on by number."""
        dips = ("#ifdef MESS\n#define DIPS PORT_DIPNAME( 1, 1, 0 )\n"
                "#else\n#define DIPS PORT_DIPNAME( 1, 0, 0 )\n#endif\n")
        self.assertEqual(("B|A|C|D|E|F", {}), self.m2003_labels(dips, self.B1, self.B2, "DIPS"))

    def test_mame078_a_button_behind_a_macro_of_any_name(self):
        self.assertEqual(("B|A|C|D|E|F", {}), self.m2003_labels(
            "#define FIRE IPT_BUTTON1\n#define PORT_FIRE2 %s\n" % self.B2,
            "PORT_BIT( 0x20, IP_ACTIVE_LOW, FIRE | IPF_PLAYER1 )", "PORT_FIRE2"))

    def test_mame078_a_button_macro_that_could_be_two_is_reported(self):
        two = "#ifdef MESS\n#define FIRE %s\n#else\n#define FIRE %s\n#endif\n" % (self.B2, self.B1)
        self.assertEqual(("A|B|C|D|E|F", {"MAME 2003-Plus's ports not read: several different macros FIRE": 1}),
                         self.m2003_labels(two, self.B1, "FIRE"))


def thimsy_row(cls="stick", buttons="2", labels="", extras="", parent=""):
    return {"parent": parent, "class": cls, "players": "2", "ways": "8", "buttons": buttons, "layout": "dev",
            "labels": labels, "extras": extras}


class ThimsyNames(util.TestCase):
    """Plan §15.6: Thimsy's own names table (thimsy_names.tsv), merged with its source marked."""

    def test_well_formed_and_names_no_forbidden_list(self):
        names = merge.read_thimsy_names()
        self.assertGreaterEqual(len(names), 95)
        text = util.slurp(merge.THIMSY_NAMES, text=True)
        # The sources it may not copy are named only in the rule that says so. This checks wording
        # only: that the names were written by Thimsy and not copied rests on how the file was
        # written (plan §15.6), which no test can see.
        self.assertIn("Never", text[:text.index("#columns")])
        self.assertNotRegex(text[text.index("#columns"):], r"(?i)controls\.(ini|xml|dat)|arcadedb|launchbox|batocera")
        self.assertEqual(["Light Punch", "Light Kick", "Heavy Punch", "Heavy Kick"], names["kof98"]["labels"])
        self.assertEqual(["Shoot", "Jump", "Grenade", ""], names["mslug"]["labels"])
        self.assertEqual(["Attack", "Jump"], names["tmnt"]["labels"])
        # Review fixes (2026-12-02): Snow Bros shoots on MAME's button 1 (the "// jump" comment in
        # kaneko/snowbros.cpp is Hyper Pacman's); Double Dragon II jumps on button 2, as Technos's
        # renegade.cpp names that layout; Double Dragon 1's punch / kick order is not certain.
        self.assertEqual((["Shoot", "Jump", ""], "game"), (names["snowbros"]["labels"], names["snowbros"]["check"]))
        self.assertEqual(["Attack Left", "Jump", "Attack Right"], names["ddragon2"]["labels"])
        self.assertNotIn("ddragon", names)
        for set_, e in names.items():
            if e["check"] == "neogeo":
                self.assertEqual(4, e["buttons"], set_)
        # Every name is a translated term (arcade_terms.txt, uiStrings(), the 21 languages).
        t = merge.terms([os.path.join(TABLES, n) for n in ("fbneo.tsv", "mame.tsv", "mame2003_plus.tsv")])
        for name in merge.thimsy_terms():
            self.assertIn(name, t)

    def test_bad_lines_are_refused(self):
        for bad in ("foo\t2\tShoot\tgame", "foo\t1\tShoot|Jump\tone", "foo\t2\tShoot|Jump\tguess",
                    "foo\t2\t|\tgame", "Foo\t1\tShoot\tone", "foo\t1\tGas\tone", "foo\t1\tA;B\tone"):
            self.write("names.tsv", "#c\n" + bad + "\n")
            with self.subTest(bad), self.assertRaises(merge.MergeError):
                merge.read_thimsy_names(self.path("names.tsv"))

    def test_applied_in_each_cores_numbering(self):
        names = {"gx": {"buttons": 3, "labels": ["Attack", "Jump", "Magic"], "check": "game"},
                 "neo": {"buttons": 4, "labels": ["A1", "B1", "C1", ""], "check": "neogeo"}}
        rows = {"gx": thimsy_row(buttons="3"), "gxa": thimsy_row(buttons="3", parent="gx"),
                "neo": thimsy_row("neogeo", "4")}
        merge.apply_thimsy("mamearcade", rows, names)
        self.assertEqual(("Attack|Jump|Magic", "names=thimsy"), (rows["gx"]["labels"], rows["gx"]["extras"]))
        self.assertEqual("Attack|Jump|Magic", rows["gxa"]["labels"])   # a clone, by its parent
        self.assertEqual("A1|B1|C1|", rows["neo"]["labels"])
        # Another core: its button 1 is MAME's 3 (button_order), so it gets MAME's third name.
        rows = {"gx": thimsy_row(buttons="3"), "neo": thimsy_row("neogeo", "4")}
        report = merge.apply_thimsy("fbneo", rows, names, lambda s, p: {1: 3, 2: 1, 3: 2} if s == "gx" else None)
        self.assertEqual("Magic|Attack|Jump", rows["gx"]["labels"])
        self.assertEqual("A1|B1|C1|", rows["neo"]["labels"])            # A-D in every core
        self.assertEqual(1, report["renumbered"])
        # Not proven, another count, positions not known, the core's own names, a Neo Geo row that isn't.
        rows = {"gx": thimsy_row(buttons="3"), "neo": thimsy_row("stick", "4")}
        report = merge.apply_thimsy("mame2003_plus", rows, names, lambda s, p: None)
        self.assertEqual(("", ""), (rows["gx"]["labels"], rows["neo"]["labels"]))
        self.assertEqual((1, 1), (report["order not proven"], report["not a Neo Geo game here"]))
        for row in (thimsy_row(buttons="2"), thimsy_row(buttons="~3"), thimsy_row(buttons="3", labels="Fire||"),
                    thimsy_row(buttons="3", extras="names=fbneo:gx")):
            rows = {"gx": dict(row)}
            merge.apply_thimsy("mamearcade", rows, names)
            self.assertEqual(row["labels"], rows["gx"]["labels"])

    def test_a_clone_proves_its_own_order(self):
        """thimsy_order: a clone uses its parent's proof only when MAME 0.289 has no readable ports
        for it and the core reads its inputs exactly as the parent's."""
        stick = {"up": [("IN1", 0x04)], "down": [("IN1", 0x08)], "coin": [("IN0", 0x01)], "start": [("IN0", 0x08)]}
        mame = {**stick, 1: [("IN1", 0x10)], 2: [("IN1", 0x20)]}
        swapped = {**stick, 1: [("IN1", 0x20)], 2: [("IN1", 0x10)]}
        pn = {"gx": {"highest": 2, "bits": mame}, "gxb": {"highest": 2, "bits": mame},
              "gxm": {"highest": 0, "bits": dict(stick)}}          # a macro the parser can't read
        other = {"gx": swapped, "gxa": swapped, "gxb": mame, "gxm": swapped, "gxd": mame}
        order_of = merge.thimsy_order(other, pn, merge.button_order.from_masks)
        self.assertEqual({1: 2, 2: 1}, order_of("gx"))
        self.assertEqual({1: 2, 2: 1}, order_of("gxa", "gx"))     # renamed in MAME, read as its parent
        self.assertEqual({1: 2, 2: 1}, order_of("gxm", "gx"))     # MAME's ports unread, read as its parent
        self.assertEqual({1: 1, 2: 2}, order_of("gxb", "gx"))     # its own proof, not the parent's
        self.assertIsNone(order_of("gxd", "gx"))                  # read differently from its parent
        self.assertIsNone(order_of("gxz", "gx"))                  # not in the core's sources
        self.assertIsNone(order_of("gxa"))                        # no parent to fall back on
        pn["gxb"] = {"highest": 2, "bits": {**stick, 1: [("IN1", 0x10)], 2: [("IN3", 0x20)]}}
        self.assertIsNone(order_of("gxb", "gx"))                  # its own proof fails: final

    def test_render_keeps_the_mark(self):
        rows = {"neo": thimsy_row("neogeo", "4")}
        merge.apply_thimsy("mamearcade", rows, {"neo": {"buttons": 4, "labels": ["Shoot", "Jump", "Grenade", ""],
                                                        "check": "neogeo"}})
        _, _, games = parse_table(merge.render("mamearcade", rows, [("1", "b,a")], header()))
        self.assertEqual(["Shoot|Jump|Grenade|", "names=thimsy"], games["neo"][6:8])


class FbneoMarks(util.TestCase):
    """Plan §15.6: FinalBurn Neo's names for reviewed Capcom sets under MAME and MAME 2003-Plus, by a
    mark naming fbneo.tsv's set, only where FinalBurn Neo reads each button from MAME's bit."""

    pn = {s: {"highest": 3, "bits": {1: [("IN1", 0x10)], 2: [("IN1", 0x20)], 3: [("IN1", 0x40)]}}
          for s in ("ffight", "ffightu")}

    def fb(self, labels="Attack|Jump|Special", extras="", buttons="3"):
        f = ["-", "stick", "2", "8", buttons, "c:p12;m:p12;6:p13", labels, extras]
        return {"raw": {"ffight": f, "ffightu": ["=ffight"]},
                "rows": {"ffight": f, "ffightu": ["ffight"] + f[1:]},
                "inputs": {s: {1: ("CpsInp001", 4), 2: ("CpsInp001", 5), 3: ("CpsInp001", 6)}
                           for s in ("ffight", "ffightu")}}

    def test_marked_by_position(self):
        self.assertEqual("fbneo:ffight", merge.fbneo_mark("ffight", "3", "capcom/cps1.cpp", self.fb(), self.pn))
        # A clone FinalBurn Neo writes as its parent's line points at the parent, so it can share it.
        self.assertEqual("fbneo:ffight", merge.fbneo_mark("ffightu", "3", "capcom/cps1.cpp", self.fb(), self.pn))

    def test_refused(self):
        report = merge.collections.Counter()
        cases = (("ffight", "3", "konami/tmnt.cpp", self.fb()),                      # not a reviewed source
                 ("ffight", "2", "capcom/cps1.cpp", self.fb()),                      # another count
                 ("ffight", "3", "capcom/cps1.cpp", self.fb(labels="")),             # FBNeo names none
                 ("ffight", "3", "capcom/cps1.cpp", self.fb(extras="names=thimsy")),  # Thimsy's, not FBNeo's
                 ("nosuch", "3", "capcom/cps1.cpp", self.fb()))
        for args in cases:
            self.assertIsNone(merge.fbneo_mark(*args, self.pn, report=report), args)
        swapped = {"ffight": {"highest": 3, "bits": {1: [("IN1", 0x20)], 2: [("IN1", 0x10)], 3: [("IN1", 0x40)]}}}
        self.assertIsNone(merge.fbneo_mark("ffight", "3", "capcom/cps1.cpp", self.fb(), swapped, report=report))
        self.assertEqual(1, report["fbneo: numbered differently"])
        # MAME 2003-Plus refuses a Capcom punch / kick group (its RetroArch names say "Strong Punch" of
        # the medium punch).
        group = "Weak Punch|Medium Punch|Strong Punch"

        def check(s, n, labels):
            return "a Capcom punch / kick group" if merge.CAPCOM_GROUP & set(labels) else ""
        self.assertIsNone(merge.fbneo_mark("ffight", "3", "capcom/cps1.cpp", self.fb(labels=group), self.pn, check))
        self.assertIsNotNone(merge.fbneo_mark("ffight", "3", "capcom/cps1.cpp", self.fb(), self.pn, check))

    def test_terms_skip_the_marks(self):
        self.write("t.tsv", "#core\tx\n" + "".join("s%02d\t-\tstick\t2\t8\t1\tdev\tShoot\tnames=thimsy\n" % i
                                                   for i in range(20)))
        counts = merge.term_counts([self.path("t.tsv")])
        self.assertNotIn("thimsy", counts)
        self.assertEqual(20, counts["Shoot"])


class NamesInTheTables(util.TestCase):
    """The committed tables after §15.6."""

    def tables(self):
        return {n: parse_table(util.slurp(os.path.join(TABLES, n), text=True))[2]
                for n in ("mame.tsv", "mame2003_plus.tsv", "fbneo.tsv")}

    def test_marks_point_at_fbneos_own_names(self):
        t = self.tables()
        fb = t["fbneo.tsv"]
        marked = 0
        for name in ("mame.tsv", "mame2003_plus.tsv"):
            for set_, f in t[name].items():
                extras = f[7].split(";") if len(f) > 7 and f[7] else []
                marks = [e[len("names=fbneo:"):] for e in extras if e.startswith("names=fbneo:")]
                if not marks:
                    continue
                marked += 1
                with self.subTest(table=name, set=set_):
                    self.assertFalse(len(f) > 6 and any(f[6].split("|")))   # no FinalBurn Neo text here
                    target = fb[marks[0]]
                    self.assertFalse(target[0].startswith("="))
                    self.assertEqual(f[4], target[4])
                    self.assertTrue(any(target[6].split("|")))
                    self.assertNotIn("names=thimsy", target[7] if len(target) > 7 else "")
                    if name == "mame2003_plus.tsv":
                        self.assertFalse(merge.CAPCOM_GROUP & set(target[6].split("|")))
        self.assertGreater(marked, MARKED_FLOOR)
        self.assertIn("names=fbneo:ssf2t", t["mame.tsv"]["ssf2t"][7])
        self.assertIn("names=fbneo:ffight", t["mame2003_plus.tsv"]["ffight"][7])
        self.assertNotIn("names=fbneo", "\t".join(t["mame2003_plus.tsv"]["ssf2t"]))   # Capcom's punch group

    # Where a core numbers a game's buttons otherwise than MAME 0.289, by where each reads them
    # (button_order.py). Any other order is a mistake, or a line for here once it was looked at.
    OTHER_ORDER = {
        ("mame2003_plus.tsv", "nemesis"): "Missile|Shoot|Power-Up",
        ("fbneo.tsv", "goldnaxe"): "Magic|Attack|Jump",
        ("fbneo.tsv", "shinobi"): "Magic|Attack|Jump",
        ("fbneo.tsv", "wboysys2"): "Jump|Attack",
        ("fbneo.tsv", "wboysys2a"): "Jump|Attack",
    }

    def test_thimsys_names_in_each_core(self):
        t = self.tables()
        names = merge.read_thimsy_names()
        for table in t.values():
            self.assertEqual(["Shoot", "Jump", "Grenade", ""], labels_of(table, "mslug"))
            self.assertEqual(["Light Punch", "Light Kick", "Heavy Punch", "Heavy Kick"], labels_of(table, "kof98"))
        self.assertEqual(["Attack", "Jump"], labels_of(t["mame.tsv"], "tmnt"))
        # The same names in each core, in each core's numbering of them.
        for name, table in t.items():
            for set_, f in table.items():
                if f[0].startswith("=") or len(f) < 8 or "names=thimsy" not in f[7].split(";"):
                    continue
                e = names.get(set_) or names.get(f[0])
                with self.subTest(table=name, set=set_):
                    self.assertIsNotNone(e)
                    want = "|".join(e["labels"])
                    if name != "mame.tsv":
                        want = self.OTHER_ORDER.get((name, set_), want)
                    self.assertEqual(want, f[6])


class RefusedByTheTool(util.TestCase):
    """What merge.py must stop at: Nano shows a wrong or empty map for it without a word."""

    LAYOUTS = [("two", "b,a"), ("one", "b")]
    GOOD = {"class": "stick", "players": "2", "ways": "8", "buttons": "2", "layout": "on:two;off:one",
            "labels": "Shot|Bomb", "extras": "r2=Gas Pedal;names=thimsy"}

    def render(self, layouts=None, head=None, **changes):
        row = {k: v for k, v in dict(self.GOOD, **changes).items() if v is not None}
        return merge.render("mamearcade", {"game": row}, self.LAYOUTS if layouts is None else layouts,
                            header(**(head or {})))

    def test_the_shipped_tables_pass_unchanged(self):
        for name, core in TABLE_CORES:
            with self.subTest(name):
                text = util.slurp(os.path.join(TABLES, name), text=True)
                headers, _, games = parse_table(text)
                layouts = [tuple(line.split("\t")[1:]) for line in text.splitlines() if line.startswith("#layout\t")]
                rows = {}
                for set_, f in games.items():
                    parent = f[0].lstrip("=-")
                    full = [f[0]] + games[parent][1:] if f[0].startswith("=") else f
                    rows[set_] = dict(zip(merge.COLUMNS[2:], full[1:]), parent=parent)
                self.assertEqual(text, merge.render(core, rows, layouts, {k: v[0] for k, v in headers.items()}))

    def test_game_lines(self):
        self.assertIn("game\t-\tstick\t2\t8\t2\ton:two;off:one\tShot|Bomb\tr2=Gas Pedal;names=thimsy\n", self.render())
        for change in ({"class": "sti\tck"}, {"class": "Stick"}, {"players": "17"}, {"ways": "x"},
                       {"buttons": "999", "labels": None}, {"labels": "Shot"}, {"buttons": "~2"},
                       {"layout": "on:two;off:gone"}, {"layout": "dev"}, {"parent": "No Set"},
                       {"extras": "r9=Gas Pedal"}, {"extras": "r2=Gas\nother\t-\tstick"}, {"labels": "Shot|\x1bBomb"}):
            with self.subTest(change), self.assertRaises(merge.MergeError):
                self.render(**change)

    def test_header_lines(self):
        for layouts in (self.LAYOUTS + [("two", "a,b")], self.LAYOUTS + [("bad", "b,z")],
                        self.LAYOUTS + [("bad", "b,l=")], self.LAYOUTS + [("bad", ",".join(["b"] * 33))]):
            with self.subTest(layouts[-1]), self.assertRaises(merge.MergeError):
                self.render(layouts)
        for head in ({"licence": "x\r"}, {"licence": "x" * 1100}):
            with self.subTest(head), self.assertRaises(merge.MergeError):
                self.render(head=head)

    def test_the_dumps_records(self):
        text = fixture("fbneo_dump.txt")
        fire = "I\t6\t1\tp1 fire 1\tP1 Weak Punch\n"
        for new in (fire + fire, fire + "Q\t1\n", "I\t6\n", "I\tsix\t1\tp1 fire 1\tP1 Weak Punch\n",
                    fire + "V\tGIT85c89235d\t9\n", fire + "D\t5\t0\t1\t0\t1\tIsix\tWeak Punch\n"):
            with self.subTest(new), self.assertRaisesRegex(merge.MergeError, r"dump\.txt:\d+: "):
                merge.fbneo_rows(self.write("dump.txt", text.replace(fire, new, 1)))

    def test_a_game_that_is_left_out_is_said(self):
        report = merge.collections.Counter()
        merge.fbneo_rows(self.write("dump.txt", fixture("fbneo_dump.txt") + "X\tlostgame\tsignal 11\n"), None, report)
        self.assertEqual(1, report["left out, its driver failed in the dump: lostgame"])
        merge.apply_thimsy("mamearcade", {}, {"renamed": {"buttons": 1, "labels": ["Shot"], "check": "one"}}, None, report)
        self.assertEqual(1, report["not a set of this core: renamed"])

    def test_a_fire_0_does_not_take_the_last_buttons_place(self):
        text = fixture("fbneo_dump.txt").replace("p1 fire 1\tP1 Weak Punch", "p1 fire 0\tP1 Weak Punch", 1)
        rows, layouts, _ = merge.fbneo_rows(self.write("dump.txt", text))
        entries = dict(layouts)[re.match(r"c:(\w+)", rows["sf2"]["layout"]).group(1)].split(",")
        self.assertEqual(["-", "x", "l", "b", "a", "r", "y=Weak Punch"], entries[:7])

    def test_a_core_without_a_locked_file(self):
        lock = self.write("lock", "fbneo_libretro_android.so.zip  bundled\n")
        with self.assertRaises(merge.MergeError):
            merge.lock_sha(lock, "fbneo")
