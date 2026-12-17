"""The DS emulators' display defaults (ds_layouts_plan.md option 2): the rules in the WatermelonDS
and SeedlessDS hotkey profiles, read as data, and run through Nano's own provisioning code
(NanoHotkeys.cpp provisionFile, built with g++ beside tests/fixtures/nano_hotkeys). The sync of
WatermelonDS's layouts (option 1) is tested with NanoEmuSync's unit tests (test_nano_units.py);
here only the order in which emuSettingsSync (NanoSdMove.cpp) writes the .bak, read from its source.
"""
import glob
import json
import os
import re
import shutil

from tests import util
from tests.unit import test_nano_units as units

HOTKEYS = os.path.join(util.MODS, "hotkeys")
FIXTURE = os.path.join(util.TESTS, "fixtures", "nano_hotkeys")
SEEDLESS_CONFIG = "/data/data/com.seedlessds.app/shared_prefs/seedless_config.xml"
MELON_PREFS = "/data/data/me.magnum.melondualds/shared_prefs/me.magnum.melondualds_preferences.xml"
# SeedlessDS 1.0.1 (DsSettings.kt readFrom): each key's type.
SEEDLESS_TYPES = {"_DsKeepRatio": "boolean", "_DsSameSize": "boolean", "_DefaultLayout": "int",
                  "_ScreenLayout2": "int", "_ExtDisplayDelay": "int"}
# WatermelonDS 0.8.0.rc3's DualScreenPreset, which it stores as the name in lower case.
MELON_PRESETS = ("OFF", "INTERNAL_TOP_EXTERNAL_BOTTOM", "INTERNAL_BOTTOM_EXTERNAL_TOP")


def profile(name):
    with open(os.path.join(HOTKEYS, name + ".json"), encoding="utf-8") as f:
        return json.load(f)


def rules_for(name, file):
    return [r for r in profile(name).get("provision", []) if r.get("file") == file]


class Rules(util.TestCase):
    def test_seedlessds_display_defaults(self):
        """Keep DS ratio on, Same screen size off (it uses the displays' wrong dpi), no delay, and
        Landscape x:1 then Vertical (ds_layouts_plan.md D2): never a portrait window on a monitor.
        Only missing keys are set, each with the type SeedlessDS reads it as."""
        # _AnalogTriggers (Xbox-style triggers) has its own rule and test (test_trigger_pins.py).
        rules = [r for r in rules_for("seedlessds", SEEDLESS_CONFIG) if "_AnalogTriggers" not in r["values"]]
        self.assertTrue(rules)
        values = {}
        for r in rules:
            self.assertEqual(r["format"], "xml_prefs")
            self.assertEqual(r["mode"], "ifUnset")
            for k, v in r["values"].items():
                self.assertEqual(SEEDLESS_TYPES.get(k), r["type"], k)
                values[k] = v
        self.assertEqual(values, {"_DsKeepRatio": "true", "_DsSameSize": "false", "_DefaultLayout": "1",
                                  "_ScreenLayout2": "2", "_ExtDisplayDelay": "0"})
        # SeedlessDS writes its file only once its settings are saved: the first rule makes it, as
        # Android's SharedPreferences would (its </map> on a line of its own, where keys go).
        self.assertIn("template", rules[0])
        self.assertTrue(all("template" not in r for r in rules[1:]))
        lines = rules[0]["template"].split("\n")
        self.assertRegex(lines[0], r"^<\?xml version='1\.0' encoding='utf-8' standalone='yes' \?>$")
        self.assertEqual(lines[1:], ["<map>", "</map>", ""])

    def test_watermelonds_dual_screen_preset(self):
        """Internal: Top, External: Bottom, which in Thimsy's Dual Screen puts the top screen on the
        monitor and the touch screen on the Cube; the enum name in lower case, only when unset. The
        file is WatermelonDS's, or made just before by its profile's update-mark rule (hkfirst53,
        test_hotkeys_first_game.py)."""
        rules = [r for r in rules_for("watermelonds", MELON_PREFS) if "dual_screen_preset" in r["values"]]
        self.assertEqual(len(rules), 1)
        r = rules[0]
        self.assertEqual((r["format"], r["type"], r["mode"]), ("xml_prefs", "string", "ifUnset"))
        self.assertNotIn("template", r)
        self.assertEqual(r["values"], {"dual_screen_preset": "internal_top_external_bottom"})
        v = r["values"]["dual_screen_preset"]
        self.assertEqual(v, v.lower())
        self.assertIn(v.upper(), MELON_PRESETS)

    def test_no_layout_hotkeys_yet(self):
        """Cycle layout and Swap layouts get no buttons (OWNER_DECISIONS_43.md dslayouts-D6): the
        plan's L3 and R3 are the Hotkey Combo's L3 + R3 in build 43. A change here updates that.
        (WatermelonDS's SWAP_SCREENS, which swaps the two DS screens, is the Swap Screens work's.)"""
        seedless = json.dumps(profile("seedlessds"))
        self.assertNotRegex(seedless, r'"s_[58]"')
        # WatermelonDS's controls template (hkfirst53) lists every input as the app does, this one unbound.
        for r in profile("watermelonds")["provision"]:
            self.assertNotIn("CYCLE_LAYOUT", r.get("binds", {}))
            if "template" in r and r["file"].endswith("/controller_config.json"):
                self.assertIn({"input": "CYCLE_LAYOUT", "assignment": {"type": "none"}},
                              json.loads(r["template"])["inputMapper"])

    def test_rules_name_files_the_sync_keeps(self):
        """The files the DS rules write are in the apps' own folders, in a file or folder that is
        one of NanoEmuSync's items (emusync::items, as the patch ships it), so a default set here
        reaches the card's copy."""
        text, = units.nano_sources(["NanoEmuSync.cpp"], util.slurp(units.PATCH, text=True))
        if text is None:
            self.skipTest("neither the AOSP tree nor the patch has NanoEmuSync.cpp")
        kept = re.findall(r'\{"[a-z0-9_]+", "([a-z0-9_.]+)", false, "([^"]+)"', text)
        self.assertIn(("me.magnum.melondualds", "files/layouts.json"), kept)
        for path in glob.glob(os.path.join(HOTKEYS, "*.json")):
            with open(path, encoding="utf-8") as f:
                p = json.load(f)
            if p["id"] not in ("seedlessds", "watermelonds"):
                continue
            for r in p.get("provision", []):
                m = re.fullmatch(r"/data/data/([a-z.]+)/(.+)", r["file"])
                self.assertTrue(m, r["file"])
                self.assertTrue(any(pkg == m[1] and (m[2] == rel or m[2].startswith(rel + "/")) for pkg, rel in kept),
                                r["file"])


class Sync(util.TestCase):
    def test_bak_written_before_anything_goes_over_it(self):
        """In emuSettingsSync (NanoSdMove.cpp, as the patch ships it): a merge that replaced some of
        WatermelonDS's copy writes that copy to the card as .bak before the merged list goes into
        WatermelonDS, and nothing goes in when the .bak can't be written. A card copy that is not a
        JSON list is checked before anything goes into the app, and becomes the .bak before
        WatermelonDS's copy goes over it on the card. Merged entries the card's copy missed keep
        the app's copy counted as changed, so they go to the card next time. Each copy goes through
        sdKeepCopy, whose name (sdadopt::keepName, NanoSdAdopt's unit test) never writes over an
        earlier .bak that holds something else."""
        text, = units.nano_sources(["NanoSdMove.cpp"], util.slurp(units.PATCH, text=True))
        if text is None:
            self.skipTest("neither the AOSP tree nor the patch has NanoSdMove.cpp")
        body = text[text.index("bool cardBroken = false;"):]
        to_app = body[body.index("case emusync::Act::ToApp: {"):body.index("case emusync::Act::ToCard:")]
        to_card = body[body.index("case emusync::Act::ToCard:"):body.index("case emusync::Act::DeleteApp:")]
        self.assertLess(body.index("emusync::cardListBroken(it, cardText, ta)"), body.index("const bool intoApp ="))
        bak = to_app.index('if (!sdKeepCopy(f.c, appText)) { ok = false; break; }')
        self.assertLess(to_app.index("if (replaced) {"), bak)
        self.assertLess(bak, to_app.index("nanobios::appFileWrite(f.a, t, run)"))
        bak = to_card.index('if (cardBroken && !sdKeepCopy(f.c, cardText)) { ok = false; break; }')
        self.assertLess(bak, to_card.index("nanobios::appFileRead(f.a, &cardText)"))
        self.assertIn("(merged && !cardWritten) ? f.sa : sdSyncStamp(f.a);", body)
        keep = text[text.index("static bool sdKeepCopy("):]
        keep = keep[:keep.index("\n}\n")]
        self.assertIn("sdadopt::keepName(path, text, time(nullptr))", keep)
        self.assertIn("if (name.empty() || !sdWriteFileSync(name, text)) return false;", keep)
        self.assertNotIn('f.c + ".bak"', body)   # never a fixed name on the card


class Engine(util.TestCase):
    def test_provisioning(self):
        """The rules as Nano applies them: SeedlessDS's file made with every default, typed as
        SeedlessDS writes it; the owner's own values (Landscape 1:1 is 0) kept byte for byte; no file
        without the app's folder, none for WatermelonDS before it made its own; its preset added in
        lower case and an owner's "off" kept; SeedlessDS's shortcuts still bound."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        patch = util.slurp(units.PATCH, text=True)
        rels = ("NanoHotkeys.h", "NanoHotkeys.cpp", "NanoHotkeyCombo.h", "NanoJson.h", "NanoJson.cpp")
        work = self.path("src")
        os.makedirs(work)
        for rel, text in zip(rels, units.nano_sources(rels, patch)):
            if text is None:
                self.skipTest(f"neither the AOSP tree nor the patch has {rel}")
            with open(os.path.join(work, rel), "w", encoding="utf-8") as f:
                f.write(text)
        exe = self.path("provision")
        stubs = os.path.join(FIXTURE, "stubs")
        self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Werror", "-I", stubs, "-I", units.GTEST, "-I", work,
                                os.path.join(FIXTURE, "provision_test.cpp"), os.path.join(work, "NanoHotkeys.cpp"),
                                os.path.join(work, "NanoJson.cpp"), "-o", exe], timeout=300))
        apps = self.path("apps")
        os.makedirs(apps)
        # Azahar 2127.1.1's own default config.ini, as the patch ships it among Nano's test fixtures.
        # And the same after Auto-map, as Azahar re-saves it (ini4j: "key = " for every unset key).
        ini, resaved = units.nano_sources(["test/fixtures/azahar/config-2127.1.1-default.ini",
                                           "test/fixtures/azahar/config-2127.1.1-automap-resaved.ini"], patch)
        self.assertIsNotNone(ini)
        self.assertIsNotNone(resaved)
        ini_path = self.write("azahar-config.ini", ini)
        resaved_path = self.write("azahar-config-resaved.ini", resaved)
        env = dict(os.environ, THIMSY_HOTKEYS=HOTKEYS, THIMSY_WORK=os.path.realpath(apps), THIMSY_AZAHAR_INI=ini_path,
                   THIMSY_AZAHAR_INI_RESAVED=resaved_path)
        proc = self.assertOk(util.run([exe], env=env))
        self.assertRegex(proc.stdout, r"\n\d+ tests, 0 failed\n$")
        for name in ("Provision.SeedlessDsGetsItsDisplayDefaults", "Provision.TheOwnersSeedlessDsChoicesStay",
                     "Provision.NoFolderNoSettingsFile", "Provision.WatermelonDsGetsTheTopOnTheMonitorPreset",
                     "Provision.SeedlessDsShortcutsStillBind",
                     # azahar53: Azahar 2127's F-key hotkeys in its config.ini
                     "Provision.AzaharHotkeysInItsConfig2127",
                     # review: the file as Azahar re-saves it ("hotkey_... = " with a trailing space)
                     "Provision.AzaharHotkeysInItsResavedConfig2127"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertFalse(re.search(r"FAILED", proc.stdout))
