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
        self.assertEqual(["=puckman"], rows["pacman"])
        self.assertEqual("4", rows["puckman"][3])
        self.assertEqual("neogeo", rows["kof98"][1])

    def test_only_allowed_files_from_allowed_sources(self):
        """D4-D6: nothing from controls.ini / controls.xml / colors.ini, ArcadeDB, ScreenScraper,
        LaunchBox or Batocera, and no MAME 2003-Plus names or prose: its names are MAME 0.289's for the
        same set (D5), so they equal mame.tsv's wherever both tables name a set's buttons (once the
        CANON groups MAME 2003-Plus's table leaves out are applied)."""
        self.assertEqual({"mame.tsv", "mame2003_plus.tsv", "fbneo.tsv", "LICENSE.fbneo.txt"}, set(os.listdir(TABLES)))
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
        both = 0
        for set_, fields in m2003_rows.items():
            if len(fields) > 6 and fields[6] and set_ in mame_rows and len(mame_rows[set_]) > 6 and mame_rows[set_][6]:
                self.assertEqual(mame_rows[set_][6], merge.labels_field(merge.canon_labels(fields[6].split("|"))), set_)
                both += 1
        self.assertGreater(both, 200)

    def test_generator_pins_match_the_headers(self):
        pins = merge.read_pins(os.path.join(TOOLS, "pins.txt"))
        for name, core in TABLE_CORES:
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
        if not os.path.isdir(os.path.join(src, "mamesrc", "src", "mame")):
            self.skipTest("work/arcade-inputs/mamesrc not fetched (tools/arcade-inputs/fetch_sources.sh)")
        cores = [("mamearcade", "mame.tsv"), ("mame2003_plus", "mame2003_plus.tsv")]
        if os.path.isfile(os.path.join(src, "fbneo_dump.txt")):
            cores.append(("fbneo", "fbneo.tsv"))   # tools/arcade-inputs/fbneo/build_fbneo_dump.sh, by hand
        for core, name in cores:
            out = self.path(name)
            merge.main([core, src, out, "--lock", LOCK])
            self.assertEqual(hashlib.sha256(util.slurp(out)).hexdigest(),
                             hashlib.sha256(util.slurp(os.path.join(TABLES, name))).hexdigest(), name)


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
                self.assertEqual([], labels_of(self.rows, set_))   # "Button A": the drawing's own names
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
        for raw in data.split(b"\n"):
            try:
                line = raw.decode("utf-8")
            except UnicodeDecodeError:
                line = raw.decode("latin-1")
            self.assertIn(line, notice)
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
        patch = util.slurp(os.path.join(util.ROOT, "patches", "thimsy", "0001-thimsy.patch"), text=True)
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
        for term in merge.VOCAB_MORE + ("1st Gear", "Gear Up", "Hyperspace"):
            self.assertIn(term, t)
        # Gambling machines' words don't count.
        self.assertNotIn("Take Score", t)
        self.assertNotIn("Hold 3", t)
