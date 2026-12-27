"""check_buttonmap_assets.py: the system image carries the files Nano's button map reads."""
import json
import math
import os
import re
from unittest import mock

from tests import util
from tests.unit import test_nano_units as units

cba = util.load_script("check_buttonmap_assets")

BM = "/system/etc/nano_xmb/buttonmap"
CT = "/system/etc/nano_xmb/controllers"
AR = BM + "/arcade"
CATALOG = json.dumps({"drawings": {"nes": {"file": "svg/nes.svg"}, "snes": {"file": "svg/snes.svg"}}})


def full():
    return {
        BM: {"pads.json": 10, "retropad.json": 10, "browser.json": 10},
        CT: {"controllers.json": len(CATALOG), "LICENSE": 10},
        CT + "/svg": {"nes.svg": 10, "snes.svg": 10},
    }


class Missing(util.TestCase):
    def test_complete(self):
        self.assertEqual([], cba.missing(full(), CATALOG))

    def test_each_buttonmap_file(self):
        for name in ("pads.json", "retropad.json", "browser.json"):
            listings = full()
            del listings[BM][name]
            self.assertEqual([BM + "/" + name], cba.missing(listings, CATALOG), name)

    def test_no_buttonmap_folder(self):
        listings = full()
        listings[BM] = None
        self.assertEqual([BM + "/pads.json", BM + "/retropad.json", BM + "/browser.json"],
                         cba.missing(listings, CATALOG))

    def test_no_controllers(self):
        listings = full()
        listings[CT] = None
        del listings[CT + "/svg"]
        self.assertEqual([CT + "/controllers.json"], cba.missing(listings, None))

    def test_a_drawing(self):
        listings = full()
        del listings[CT + "/svg"]["snes.svg"]
        self.assertEqual([CT + "/svg/snes.svg"], cba.missing(listings, CATALOG))
        listings[CT + "/svg"] = None
        self.assertEqual([CT + "/svg/nes.svg", CT + "/svg/snes.svg"], cba.missing(listings, CATALOG))

    def test_bad_catalog(self):
        for text in ("", "{", "[]", "{}", '{"drawings": {}}', '{"drawings": {"a": {}}}', '{"drawings": []}'):
            self.assertEqual([CT + "/controllers.json: no drawings list"], cba.missing(full(), text), text)

    def test_drawing_outside_the_folder(self):
        for f in ("../buttonmap/pads.json", "/system/etc/x.svg", 7):
            text = json.dumps({"drawings": {"nes": {"file": "svg/nes.svg"}, "x": {"file": f}}})
            gone = cba.missing(full(), text)
            self.assertEqual(1, len(gone), f)
            self.assertIn("is outside " + CT, gone[0])

    def test_arcade_tables(self):
        """--arcade: the image the mods made also carries each table of mods/buttonmap-arcade."""
        listings = full()
        listings[AR] = {"mame.tsv": 10, "mame2003_plus.tsv": 10}
        self.assertEqual([], cba.missing(listings, CATALOG, ("mame.tsv", "mame2003_plus.tsv")))
        del listings[AR]["mame2003_plus.tsv"]
        self.assertEqual([AR + "/mame2003_plus.tsv"], cba.missing(listings, CATALOG, ("mame.tsv", "mame2003_plus.tsv")))
        listings[AR] = None
        self.assertEqual([AR + "/mame.tsv"], cba.missing(listings, CATALOG, ("mame.tsv",)))
        # Without --arcade the folder is not asked for (the image before the mods).
        self.assertEqual([], cba.missing(listings, CATALOG))

    def test_arcade_tables_are_the_mods(self):
        """The tables, and FinalBurn Neo's licence, which must sit beside its data in the image (D4)."""
        self.assertEqual(["LICENSE.fbneo.txt", "fbneo.tsv", "mame.tsv", "mame2003_plus.tsv"], cba.arcade_tables())
        self.assertEqual([], cba.arcade_tables(self.path("none")))

    def test_arcade_tables_are_what_the_mod_installs(self):
        """By 51-buttonmap-arcade.sh's own patterns: a licence with a hyphen in its core's name is looked for in
        the image, and a hidden file (which bash's * does not match) is not."""
        for name in ("a.tsv", ".a.tsv", "LICENSE.my-core.txt", "README.md"):
            self.write("arcade/" + name, "x")
        self.assertEqual(["LICENSE.my-core.txt", "a.tsv"], cba.arcade_tables(self.path("arcade")))
        mod = util.slurp(os.path.join(util.ROOT, "mods", "51-buttonmap-arcade.sh"), text=True)
        self.assertEqual(list(cba.ARCADE_FILES), re.findall(r'^\w+=\("\$SRC"/(\S+)\)$', mod, re.M))

    def test_fbneo_licence_missing_from_the_image(self):
        listings = full()
        listings[AR] = {"fbneo.tsv": 10, "mame.tsv": 10, "mame2003_plus.tsv": 10}
        self.assertEqual([AR + "/LICENSE.fbneo.txt"], cba.missing(listings, CATALOG, cba.arcade_tables()))

    def test_arcade_panels(self):
        """--arcade: controllers.json names every arcade panel (phase 4), each SVG in the image."""
        drawings = {p: {"file": "svg/%s.svg" % p} for p in cba.ARCADE_PANELS}
        text = json.dumps({"drawings": drawings})
        listings = full()
        listings[CT + "/svg"] = {p + ".svg": 10 for p in cba.ARCADE_PANELS}
        self.assertEqual([], cba.missing(listings, text, (), cba.ARCADE_PANELS))
        del drawings["dial"]
        self.assertEqual([CT + "/controllers.json: no drawing 'dial' (an arcade panel)"],
                         cba.missing(listings, json.dumps({"drawings": drawings}), (), cba.ARCADE_PANELS))
        del listings[CT + "/svg"]["driving.svg"]
        self.assertEqual([CT + "/svg/driving.svg"], cba.missing(listings, text, (), cba.ARCADE_PANELS))
        # Without --arcade they are not asked for.
        self.assertEqual([], cba.missing(full(), CATALOG))

    def test_arcade_panels_are_nanos(self):
        """ARCADE_PANELS names every drawing Nano's drawingFor can give a game: a class added there without
        its drawing would otherwise pass the image check, and its games keep the general arcade panel."""
        text = units.nano_sources(["NanoButtonMapArcade.cpp"], util.thimsy_patch(text=True))[0]
        if text is None:
            self.skipTest("the patch has no NanoButtonMapArcade.cpp")
        body = re.search(r"^std::string drawingFor\(.*?^}$", text, re.M | re.S).group(0)
        panels = {drawing for drawing in re.findall(r'\{"\w+", *"(\w*)"\}', body) if drawing}
        many, last = re.search(r'if \(game\.buttons >= (\d+)\) return "(\w+)";', body).groups()
        self.assertIn('return "arcade" + std::to_string(std::max(1, game.buttons));', body)
        panels |= {last} | {"arcade%d" % n for n in range(1, int(many))}
        self.assertEqual(sorted(panels), sorted(cba.ARCADE_PANELS))

    def test_shipped_files(self):
        """The files the gammaos-nano prebuilts install, from nano/ (else the AOSP tree): the image check's
        own lists and the shipped controllers.json, arcade panels included, ask for nothing else."""
        for src in (os.path.join(util.ROOT, "nano/ps3xmb"),
                    os.path.join(util.AOSP, "frameworks/base/cmds/gammaos-nano/ps3xmb")):
            if os.path.isdir(src):
                break
        else:
            self.skipTest("no nano/ and no AOSP tree at %s" % util.AOSP)

        def files(folder):
            with os.scandir(os.path.join(src, folder)) as entries:
                return {e.name: e.stat().st_size for e in entries if e.is_file() and e.stat().st_size}
        listings = {BM: files("buttonmap"), CT: files("controllers"), CT + "/svg": files("controllers/svg")}
        catalog = util.slurp(os.path.join(src, "controllers/controllers.json"), text=True)
        self.assertEqual([], cba.missing(listings, catalog, (), cba.ARCADE_PANELS))


class Folder(util.TestCase):
    """The check of a folder that becomes the image's /system/etc, as linux/build.sh runs it. Image runs the
    same cases on an ext4 image."""
    env = None

    def image(self, **what):
        return os.path.join(self.root(**what), "system", "etc")

    def root(self, skip=(), empty=(), arcade=(), panels=False):
        root = self.path("root")
        util.rmtree(root)
        os.makedirs(os.path.join(root, "system/bin"))
        catalog = CATALOG
        if panels:   # the arcade panels too (phase 4)
            drawings = json.loads(CATALOG)["drawings"]
            drawings.update({p: {"file": "svg/%s.svg" % p} for p in cba.ARCADE_PANELS})
            catalog = json.dumps({"drawings": drawings})
        files = {BM + "/pads.json": "{}", BM + "/retropad.json": "{}", BM + "/browser.json": "{}",
                 CT + "/controllers.json": catalog, CT + "/svg/nes.svg": "<svg/>", CT + "/svg/snes.svg": "<svg/>"}
        if panels:
            files.update({CT + "/svg/%s.svg" % p: "<svg/>" for p in cba.ARCADE_PANELS})
        files.update({AR + "/" + name: "#core\tx\n" for name in arcade})
        for path, text in files.items():
            if path not in skip:
                self.write("root" + path, "" if path in empty else text)
        return root

    def check(self, *args):
        return util.run_script("check_buttonmap_assets", *args, env=self.env)

    def lacks(self, proc, *lines):
        """The check failed and named LINES, nothing else."""
        self.assertFails(proc, "lacks the button map's files")
        self.assertEqual(list(lines), [line.strip() for line in proc.stderr.splitlines()[1:]])

    def test_good(self):
        proc = self.assertOk(self.check(self.image()))
        self.assertIn("the system image has the button map's files", proc.stdout)

    def test_no_pads(self):
        """The RG Cube would be taken for a standard pad."""
        self.lacks(self.check(self.image(skip={BM + "/pads.json"})), BM + "/pads.json")

    def test_empty_file(self):
        self.lacks(self.check(self.image(empty={BM + "/retropad.json"})), BM + "/retropad.json")

    def test_no_drawing(self):
        self.lacks(self.check(self.image(skip={CT + "/svg/snes.svg"})), CT + "/svg/snes.svg")

    def test_no_controllers(self):
        proc = self.check(self.image(skip={CT + "/controllers.json", CT + "/svg/nes.svg", CT + "/svg/snes.svg"}))
        self.lacks(proc, CT + "/controllers.json")

    def test_a_drawing_in_another_folder(self):
        """The check looks where controllers.json points, not in svg/ only."""
        catalog = json.dumps({"drawings": {"nes": {"file": "svg/nes.svg"}, "pad": {"file": "more/pad.svg"}}})
        with mock.patch.dict(globals(), CATALOG=catalog):
            self.lacks(self.check(self.image()), CT + "/more/pad.svg")

    def test_arcade(self):
        """build.sh's check of the image the mods made: the arcade tables 51-buttonmap-arcade.sh installs."""
        tables = cba.arcade_tables()
        proc = self.assertOk(self.check("--arcade", self.image(arcade=tables, panels=True)))
        self.assertIn("and the arcade tables", proc.stdout)
        self.assertFails(self.check("--arcade", self.image(arcade=tables[:1], panels=True)), AR + "/" + tables[1])
        self.assertFails(self.check("--arcade", self.image(panels=True)), AR + "/" + tables[0])
        # The arcade panels (phase 4): named in controllers.json, each SVG there.
        self.assertFails(self.check("--arcade", self.image(arcade=tables)), "no drawing 'arcade1'")
        self.assertFails(self.check("--arcade", self.image(arcade=tables, panels=True, skip={CT + "/svg/dial.svg"})),
                         CT + "/svg/dial.svg")
        self.assertOk(self.check(self.image()))   # the image before the mods has none

    def test_usage(self):
        self.assertFails(self.check(), "check_buttonmap_assets.py [--arcade] SYSTEM_IMG")
        self.assertFails(self.check("--arcade"), "check_buttonmap_assets.py [--arcade] SYSTEM_IMG")


class Image(Folder):
    def setUp(self):
        super().setUp()
        self.bin = util.need(self, "mke2fs", "debugfs")
        self.env = {"PATH": os.pathsep.join(self.bin + [os.environ["PATH"]])}

    def image(self, shared_blocks=False, **what):
        root = self.root(**what)
        img = self.path("system.img")
        self.assertOk(util.run(["mke2fs", "-q", "-F", "-t", "ext4", "-O", "^metadata_csum", "-d", root, img, "4M"],
                               env=self.env))
        if shared_blocks:
            # As in test_check_charger_rc: the source build's read-only ext4 with shared blocks.
            with open(img, "r+b") as f:
                f.seek(1024 + 0x64)
                ro_compat = int.from_bytes(f.read(4), "little") | 0x4000
                f.seek(1024 + 0x64)
                f.write(ro_compat.to_bytes(4, "little"))
        return img

    def test_shared_blocks(self):
        self.assertOk(self.check(self.image(shared_blocks=True)))
        self.assertFails(self.check(self.image(skip={BM + "/browser.json"}, shared_blocks=True)),
                         BM + "/browser.json")

    def test_not_ext4(self):
        """A sparse or EROFS image: debugfs exits 0 here too, and the reason is passed on."""
        img = self.write("system.img", b"\0" * 65536)
        self.assertFails(self.check(img), "debugfs could not read", "Bad magic number")


class Build(util.TestCase):
    def test_build_checks_the_system_image_first(self):
        """build.sh runs the check on SYSTEM_IMG as given, before sudo and the long steps."""
        text = util.slurp(os.path.join(util.SCRIPTS, "build.sh"), text=True)
        call = 'python3 -I "$ROOT/scripts/check_buttonmap_assets.py" "$SYSTEM_IMG"\n'
        self.assertEqual(text.count(call), 1)
        at = text.index(call)
        self.assertLess(at, text.index("\nsudo -v\n"))
        self.assertLess(at, text.index('cp "$SYSTEM_IMG" "$system"'))
        self.assertGreater(at, text.index('SYSTEM_IMG="$(realpath "$SYSTEM_IMG")"'))
        # Only a source-built system image has Nano's button map.
        self.assertGreater(at, text.index('if [[ -n "${SYSTEM_IMG:-}" ]]; then\n  AOSP='))

    def test_build_checks_the_arcade_tables_after_the_mods(self):
        """The image the mods made, after check_image_files, for a source-built image only."""
        text = util.slurp(os.path.join(util.SCRIPTS, "build.sh"), text=True)
        call = '[[ -z "${SYSTEM_IMG:-}" ]] || python3 -I "$ROOT/scripts/check_buttonmap_assets.py" --arcade "$system"\n'
        self.assertEqual(text.count(call), 1)
        at = text.index(call)
        self.assertGreater(at, text.index('python3 -I "$ROOT/scripts/check_image_files.py" "$system"'))
        self.assertLess(at, text.index('python3 -I "$ROOT/scripts/lptool.py" replace "$super" system_a "$system"'))


def drawing(anchors, w=1000, h=500):
    """A drawing for the callout checks: ANCHORS as (id, x, y, r, side, label point, kind)."""
    return {"viewBox": [0, 0, w, h], "labelMode": "fixed",
            "anchors": [{"id": i, "name": i, "kind": k, "x": x, "y": y, "r": r, "side": side, "label": list(lab)}
                        for i, x, y, r, side, lab, k in anchors]}


def chip(a, x, y, cw=60, ch=30):
    lab = cba.Lab(a, a["id"], cw, ch, 2)
    lab.x, lab.y = x, y
    return lab


class Callouts(util.TestCase):
    """--callouts (the owner's 3DS map, 2026-12-16: "unreadable"): crossing leaders, overlapping chips,
    a leader over another control, chips sent off the drawing; and the layout steps that avoid them."""

    @classmethod
    def setUpClass(cls):
        text = units.nano_sources(["ps3xmb/controllers/controllers.json"], util.thimsy_patch(text=True))[0]
        cls.catalog = json.loads(text) if text else None

    def test_segments_cross(self):
        self.assertTrue(cba.segs_cross((0, 0), (10, 10), (0, 10), (10, 0)))
        self.assertFalse(cba.segs_cross((0, 0), (10, 0), (0, 5), (10, 5)))        # parallel
        self.assertFalse(cba.segs_cross((0, 0), (10, 10), (10, 10), (20, 0)))     # a shared end
        self.assertFalse(cba.segs_cross((0, 0), (4, 4), (6, 6), (10, 0)))         # apart

    def test_crossing_leaders_and_overlapping_chips(self):
        """Two east chips whose lines cross, and two chips on top of each other, are reported."""
        d = drawing([("btn-a", 800, 100, 20, "e", (1040, 100), "button"),
                     ("btn-b", 700, 300, 20, "e", (1040, 300), "button")])
        a, b = d["anchors"]
        crossed = [chip(a, 1040, 285), chip(b, 1040, 85)]   # A's chip low, B's high: the lines cross
        self.assertIn("the leaders of btn-a and btn-b cross", cba.placed_problems(d, crossed, [], 1.0, False))
        piled = [chip(a, 1040, 85), chip(b, 1060, 100)]
        self.assertIn("the chips of btn-a and btn-b overlap", cba.placed_problems(d, piled, [], 1.0, False))
        self.assertEqual([], cba.placed_problems(d, [chip(a, 1040, 85), chip(b, 1040, 285)], [], 1.0, False))

    def test_chips_in_the_way(self):
        """A leader through another control's chip, and a chip on top of a control, are reported."""
        d = drawing([("btn-a", 600, 200, 20, "e", (1040, 200), "button"),
                     ("btn-b", 900, 400, 20, "e", (1040, 400), "button")])
        a, b = d["anchors"]
        bad = cba.placed_problems(d, [chip(a, 1040, 185), chip(b, 800, 185)], [], 1.0, False)
        self.assertIn("the leader of btn-a runs through the chip of btn-b", bad)
        bad = cba.placed_problems(d, [chip(a, 870, 385)], [], 1.0, False)
        self.assertIn("the chip of btn-a covers btn-b", bad)

    def test_leader_over_a_control(self):
        """A line across another button reads as pointing at it: through its middle always, through the
        rest of its circle without labels (review 2026-12-16: half the radius let Y's line cut X), a
        control with no chip too; a chip sent to the strip is reported only without labels."""
        d = drawing([("btn-y", 600, 200, 30, "e", (1040, 200), "button"),
                     ("btn-a", 800, 200, 30, "e", (1040, 260), "button")])
        y, a = d["anchors"]
        labs = [chip(y, 1040, 185), chip(a, 1040, 245)]
        self.assertIn("the leader of btn-y runs over btn-a", cba.placed_problems(d, labs, [], 1.0, False))
        self.assertIn("the leader of btn-y runs over btn-a", cba.placed_problems(d, labs, [], 1.0, True))
        # Y's line 21 px from A's centre (0.71 of its radius), A with no chip: over it without labels only.
        grazing = [chip(y, 1040, 232)]
        self.assertIn("the leader of btn-y runs over btn-a", cba.placed_problems(d, grazing, [], 1.0, False))
        self.assertNotIn("the leader of btn-y runs over btn-a", cba.placed_problems(d, grazing, [], 1.0, True))
        self.assertEqual(["btn-a leaves the drawing (the strip under it)"],
                         cba.placed_problems(d, labs[:1], labs[1:], 1.0, False)[:1])
        self.assertNotIn("btn-a leaves the drawing (the strip under it)",
                         cba.placed_problems(d, labs[:1], labs[1:], 1.0, True))

    def test_keypad_key_over_one_key(self):
        """A number keypad's middle keys are reached over one neighbour, not two (the Jaguar's 5 and 6)."""
        d = drawing([("key-1", 200, 200, 30, "e", (1040, 200), "key"),
                     ("key-2", 400, 200, 30, "e", (1040, 260), "key"),
                     ("key-3", 600, 200, 30, "e", (1040, 320), "key")])
        k1, k2, k3 = d["anchors"]
        bad = cba.placed_problems(d, [chip(k1, 1040, 185)], [], 1.0, False)
        self.assertNotIn("the leader of key-1 runs over key-2", bad)
        self.assertIn("the leader of key-1 runs over key-3", bad)
        self.assertEqual([], cba.placed_problems(d, [chip(k2, 1040, 185)], [], 1.0, False))

    def test_dpad_arrows_are_one_control(self):
        """A stick's right arrow labelled from the west runs over its left arrow: one control."""
        d = drawing([("dpad-left", 200, 200, 30, "w", (-40, 200), "dpad-dir"),
                     ("dpad-right", 300, 200, 30, "w", (-40, 200), "dpad-dir")])
        right = d["anchors"][1]
        self.assertEqual([], cba.placed_problems(d, [chip(right, -100, 185)], [], 1.0, False))

    def test_shoulders_leave_before_face_buttons(self):
        """Which chip goes to the strip first: system buttons, L3/R3, shoulders, then the rest (review
        2026-12-16: the Switch's B went before its shoulders)."""
        order = [cba.prio_of({"id": i, "kind": k}) for i, k in
                 (("btn-start", "button"), ("btn-l3", "button"), ("btn-zl", "shoulder"), ("btn-z", "trigger"),
                  ("btn-b", "button"), ("stick-r", "stick"))]
        self.assertEqual([0, 1, 2, 2, 3, 3], order)

    def test_chips_trade_places_to_uncross(self):
        """The art's label points in the wrong order: the layout gives the chips the other places."""
        d = drawing([("btn-a", 800, 100, 20, "e", (1040, 300), "button"),
                     ("btn-b", 700, 300, 20, "e", (1040, 100), "button")])
        labs = [cba.Lab(a, a["id"], 60, 30, 2) for a in d["anchors"]]
        cba.place(labs, d, 1.0, 3, True)
        self.assertLess(labs[0].y, labs[1].y)
        self.assertEqual([], cba.placed_problems(d, labs, [], 1.0, False))

    def test_column_kept_beside_the_drawing(self):
        """A column that would hang below the drawing is moved up (the 3DS's last chips hung below)."""
        d = drawing([("btn-%d" % i, 900, 400 + 20 * i, 5, "e", (1040, 400 + 20 * i), "button") for i in range(5)])
        labs = [cba.Lab(a, a["id"], 60, 30, 2) for a in d["anchors"]]
        cba.place(labs, d, 1.0, 3, True)
        self.assertLessEqual(max(l.y + l.ch for l in labs), 500)
        self.assertEqual(sorted(labs, key=lambda l: l.a["y"]), sorted(labs, key=lambda l: l.y))

    def settled(self, d, tops, origin=(0.0, 0.0), labelled=False, band=(-100, 0, 1300, 500)):
        """The tops settle gives the 60x30 chips of drawing D's first controls, east of it with their tops at
        TOPS."""
        labs = [cba.Lab(a, a["id"], 60, 30, 2) for a, _ in zip(d["anchors"], tops)]
        chips = [(1040, t, 60, 30) for t in tops]
        box = [math.floor(v + 0.5) for v in origin]
        return [c[1] for c in cba.settle(labs, chips, d, 1.0, origin, box, band, 3, labelled)]

    def beside(self, gap, kind="button", over=()):
        """A control whose line runs level at 200 from a chip at 185, another whose circle ends GAP px under
        that line (1 px is the line's own), and the controls OVER."""
        return drawing([("own", 600, 200, 30, "e", (1040, 200), kind),
                        ("other", 800, 200 + 30 + gap, 30, "e", (1040, 260), kind)] + list(over))

    def test_settle_moves_a_chip_off_a_control(self):
        """A line half a pixel too near a control: its chip moves the pixel or two that clears it; one that
        passes it stays where it is."""
        self.assertEqual([185], self.settled(self.beside(1.2), [185]))
        self.assertEqual([184], self.settled(self.beside(0.7), [185]))
        self.assertEqual([183], self.settled(self.beside(0.2), [185]))
        self.assertEqual([185], self.settled(self.beside(-5), [185]))   # two pixels do not mend it: left alone

    def test_settle_sees_the_rounding(self):
        """The line passes the control where the layout has it, and runs over it where the drawing stands."""
        d = self.beside(1.2)
        # The drawing half a pixel up by the rounding, the chip and its line not.
        self.assertEqual([184], self.settled(d, [185], origin=(0.0, 0.49)))

    def test_settle_takes_the_neighbours_along(self):
        """The chips in the way move with it and keep their gap; those with room stay."""
        far = ("far", 950, 60, 5, "e", (1040, 60), "button")
        near = ("near", 950, 160, 5, "e", (1040, 160), "button")
        d = self.beside(0.7)
        d["anchors"] = [d["anchors"][0]] + drawing([near, far])["anchors"] + [d["anchors"][1]]
        self.assertEqual([184, 151, 45], self.settled(d, [185, 152, 45]))
        self.assertEqual([184, 150, 45], self.settled(d, [185, 150, 45]))

    def test_settle_keeps_to_the_room(self):
        """A chip at the end of the drawing's room is not moved out of it."""
        self.assertEqual([185], self.settled(self.beside(0.7), [185], band=(-100, 185, 1300, 300)))

    def test_settle_counts_as_the_rules_do(self):
        """With labels only a control's middle half counts; a keypad key's line may pass one other key."""
        self.assertEqual([185], self.settled(self.beside(0.7), [185], labelled=True))
        self.assertEqual([185], self.settled(self.beside(0.7, "key"), [185]))
        third = ("third", 700, 200 + 30 + 0.7, 30, "e", (1040, 320), "key")
        self.assertEqual([184], self.settled(self.beside(0.7, "key", [third]), [185]))

    def test_settle_does_not_trade_one_fault_for_another(self):
        """Off one control and onto another, or across another chip's line: the chip stays."""
        above = ("above", 800, 200 - 30 - 1.05, 30, "e", (1040, 100), "button")
        self.assertEqual([185], self.settled(self.beside(0.7, over=[above]), [185]))

    def test_settle_parts_chips_the_rounding_laid_on_each_other(self):
        d = drawing([("btn-a", 900, 60, 5, "e", (1040, 60), "button"), ("btn-b", 900, 90, 5, "e", (1040, 90), "button")])
        tops = self.settled(d, [45, 74])
        self.assertGreaterEqual(tops[1] - tops[0], 30)

    def test_chip_label_shortened_to_fit(self):
        self.assertEqual("B", cba.chip_text("B", "", 24, 100, 10))
        self.assertEqual("B \u00b7 Jump", cba.chip_text("B", "Jump", 24, 400, 10))
        text = cba.chip_text("Right stick", "Swap weapon", 24, 260, 10)
        self.assertTrue(text.startswith("Right stick \u00b7 ") and text.endswith("\u2026"), text)
        self.assertLessEqual(cba.text_w(text, 24) + 20, 260)
        self.assertEqual("Right stick \u00b7 Swap\u2026", cba.chip_text("Right stick", "Swap weapon", 24, 50, 10))

    def shipped(self):
        if self.catalog is None:
            self.skipTest("the patch has no controllers.json")
        return self.catalog

    def test_n3ds_has_nothing_under_it(self):
        """The owner's 3DS: the Touch screen and Home beside the drawing, the shoulders, X, Y and the
        C-Stick above it, A and B on the right; no chip below."""
        sides = {a["id"]: a["side"] for a in self.shipped()["drawings"]["n3ds"]["anchors"]}
        self.assertNotIn("s", sides.values())
        self.assertEqual("w", sides["touch"])
        self.assertEqual("w", sides["btn-home"])
        for i in ("btn-l", "btn-zl", "btn-zr", "btn-r", "stick-r", "btn-x", "btn-y"):
            self.assertEqual("n", sides[i], i)
        self.assertEqual("e", sides["btn-a"])
        self.assertEqual("e", sides["btn-b"])

    def test_shipped_drawings(self):
        """Every drawing at every size: no crossing leaders, no overlapping chips; the drawings the
        owner's games use readable by every rule."""
        cat = self.shipped()
        bad = cba.callouts(json.dumps(cat))
        self.assertEqual([], [b for b in bad if " cross" in b or " overlap" in b])
        readable = ("n3ds", "nds", "wii", "wii_remote", "wii_sideways", "wii_classic", "gamecube", "dualshock",
                    "psp", "n64", "saturn", "dreamcast", "snes", "megadrive", "modern", "xbox", "arcade1",
                    "arcade2", "arcade3", "arcade4", "arcade6", "neogeo")
        # The Wii Classic's L and the Mega Drive's X with labels, and the DualShock's Square (a graze in the
        # layout test, kGrazes) on three monitors, are the model's guessed widths (the layout test, with
        # the real font, passes them).
        known = ("wii_classic 720x720 24px labelled: the leader of btn-l runs over btn-zl",
                 "megadrive 720x720 24px labelled: the leader of btn-x runs over dpad-down") + tuple(
            "dualshock %s: the leader of btn-square runs over btn-cross" % s
            for s in ("960x544 18px", "1280x720 24px", "1920x1080 36px"))
        self.assertEqual([], [b for b in bad if b.split(" ")[0] in readable and b not in known])

    def test_usage(self):
        proc = util.run_script("check_buttonmap_assets", "--callouts", self.write("c.json", json.dumps(
            {"drawings": {"x": drawing([("btn-a", 800, 100, 20, "e", (1040, 100), "button")])}})))
        self.assertOk(proc)
        self.assertIn("every drawing's callouts are readable", proc.stdout)

    def test_approximate_findings_do_not_fail(self):
        """A line over a button (a guess, from guessed text widths) is listed and exits 0."""
        over = drawing([("btn-y", 600, 200, 30, "e", (1040, 200), "button"),
                        ("btn-a", 800, 200, 30, "w", (-40, 200), "button")])
        proc = util.run_script("check_buttonmap_assets", "--callouts", self.write("o.json", json.dumps(
            {"drawings": {"x": over}})))
        self.assertOk(proc)
        self.assertIn("approximate", proc.stdout)
        self.assertIn("the leader of btn-y runs over btn-a", proc.stdout)

    def test_hard_findings_fail(self):
        """Crossing leaders and overlapping chips exit 1, naming them and not the approximate ones."""
        path = self.write("c.json", "{}")
        soft = "x 720x720 24px: the leader of btn-y runs over btn-a"
        for bad in ("x 720x720 24px: the leaders of btn-a and btn-b cross",
                    "x 720x720 24px: the chips of btn-a and btn-b overlap"):
            with mock.patch.object(cba, "callouts", return_value=[soft, bad]), mock.patch("builtins.print"), \
                    mock.patch("sys.argv", ["check_buttonmap_assets.py", "--callouts", path]), \
                    self.assertRaises(SystemExit) as end:
                cba.main()
            self.assertIn(bad, end.exception.code)
            self.assertNotIn(soft, end.exception.code)
