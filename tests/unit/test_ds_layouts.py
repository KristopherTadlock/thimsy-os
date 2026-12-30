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


def installed_apks(apps, pkg):
    """The checksums of the package's APKs that added-apps.txt puts in the image. As in
    mods/40-added-apps.sh, a line that starts with # is left out and fields are two spaces apart."""
    lines = [re.split(r" {2,}", line) for line in apps.splitlines() if not line.startswith("#")]
    return [field[len("sha256="):] for line in lines if line[0] == "apk" and "package=" + pkg in line
            for field in line if field.startswith("sha256=")]


def profile(name):
    with open(os.path.join(HOTKEYS, name + ".json"), encoding="utf-8") as f:
        return json.load(f)


def rules_for(name, file):
    return [r for r in profile(name).get("provision", []) if r.get("file") == file]


class Rules(util.TestCase):
    def test_seedlessds_display_defaults(self):
        """Keep DS ratio on, Same screen size off (it uses the displays' wrong dpi), no delay. The
        layout itself (_DefaultLayout, _ScreenLayout2 of D2) is the screen profile's now, written at
        each launch (NanoDsLayout.h, dslayout53): provisioning and that step must not fight.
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
        self.assertEqual(values, {"_DsKeepRatio": "true", "_DsSameSize": "false", "_ExtDisplayDelay": "0"})
        # SeedlessDS writes its file only once its settings are saved: the first rule makes it, as
        # Android's SharedPreferences would (its </map> on a line of its own, where keys go).
        self.assertIn("template", rules[0])
        self.assertTrue(all("template" not in r for r in rules[1:]))
        lines = rules[0]["template"].split("\n")
        self.assertRegex(lines[0], r"^<\?xml version='1\.0' encoding='utf-8' standalone='yes' \?>$")
        self.assertEqual(lines[1:], ["<map>", "</map>", ""])

    def test_controls_template_leaves_l3_r3_to_their_rule(self):
        """WatermelonDS's controls template (hkfirst53) lists every input as the app writes it, Swap
        Screens and Cycle Layout unbound: L3 and R3 come only from the "stickClicks" rule
        (dslayout53-8), which steps aside while the hotkey combo is L3 + R3. The F-key rule binds
        neither."""
        for r in profile("watermelonds")["provision"]:
            if r.get("stickClicks"):
                continue
            self.assertNotIn("CYCLE_LAYOUT", r.get("binds", {}))
            self.assertNotIn("SWAP_SCREENS", r.get("binds", {}))
            if "template" in r and r["file"].endswith("/controller_config.json"):
                mapper = json.loads(r["template"])["inputMapper"]
                for name in ("CYCLE_LAYOUT", "SWAP_SCREENS"):
                    self.assertIn({"input": name, "assignment": {"type": "none"}}, mapper)

    def test_watermelonds_has_no_preferences_rule(self):
        """No Dual screen preset is provisioned any more (dslayout53): WatermelonDS forces its swap
        flag from the preset on one display too (EmulatorActivity.applyDualScreenPresetSwapState),
        which would swap Thimsy's layouts in Handheld. The screen profile writes "off" and the
        layout id at each launch. Its one rule on the preferences is the update mark (hkfirst53), made
        before its controls."""
        rules = rules_for("watermelonds", MELON_PREFS)
        self.assertEqual([sorted(r["values"]) for r in rules], [["last_version"]])
        self.assertNotIn("dual_screen_preset", json.dumps(profile("watermelonds")))

    def test_l3_swaps_r3_cycles(self):
        """Owner 2026-12-16 (OWNER_DECISIONS_45.md dslayout53-8, which answers dslayouts-D6 and Q8): in
        WatermelonDS and Azahar L3 swaps the screens and R3 goes to the next screen profile, bound in
        their own settings by one rule each, marked "stickClicks" (not while the hotkey combo is
        L3 + R3) and "always" (they are no universal hotkey: also with Universal Hotkeys off). Azahar's
        only on a free button ("freeKey"); WatermelonDS's mapper never binds a key in use. SeedlessDS
        too since CU-ARCD-21 (owner 2026-12-28), Swap screens (s_4) and, since CU-DS-SIDE-DEFAULT, swap
        layouts 1 and 2 (s_5), with a key free of its other shortcuts and buttons ("unique"), and only
        while Nano has not moved its screens ("while")."""
        melon = [r for r in profile("watermelonds")["provision"] if r.get("stickClicks")]
        self.assertEqual(len(melon), 1)
        self.assertEqual((melon[0]["format"], melon[0]["file"], melon[0].get("always")),
                         ("melonds_mapper", "/data/data/me.magnum.melondualds/files/controller_config.json", True))
        self.assertEqual(melon[0]["binds"], {"SWAP_SCREENS": "106", "CYCLE_LAYOUT": "107"})
        azahar = [r for r in profile("azahar")["provision"] if r.get("stickClicks")]
        self.assertEqual(len(azahar), 1)
        self.assertEqual((azahar[0]["format"], azahar[0]["section"], azahar[0].get("mode", "add"),
                          azahar[0].get("always"), azahar[0].get("freeKey")), ("ini", "Controls", "add", True, True))
        self.assertEqual(azahar[0]["values"], {"hotkey_swap": "engine:gamepad,code:106",
                                               "hotkey_cycle_layout": "engine:gamepad,code:107"})
        seedless = [r for r in profile("seedlessds")["provision"] if r.get("stickClicks")]
        self.assertEqual(len(seedless), 1)
        self.assertEqual((seedless[0]["format"], seedless[0]["type"], seedless[0]["file"], seedless[0].get("mode"),
                          seedless[0].get("always"), seedless[0].get("unique")),
                         ("xml_prefs", "int", "/data/data/com.seedlessds.app/shared_prefs/keymap.xml", "add", True,
                          ["s_", "k_"]))
        self.assertEqual(seedless[0]["values"], {"s_4": "106", "s_5": "107"})
        # No move in ctrl_layout.xml: every number SeedlessDS 1.0.1 places its two screens by
        # (ControlLayout.kt load), at its default.
        self.assertEqual(seedless[0]["while"], {"file": "ctrl_layout.xml", "values": {
            "%s_%s" % (screen, what): int(what == "scale")
            for screen in ("top", "bot", "screen") for what in ("scale", "offx", "offy")}})
        for name in ("watermelonds", "azahar"):
            self.assertNotIn('"while"', json.dumps(profile(name)))
        # The other rules never bind a stick click.
        for name in ("watermelonds", "azahar", "seedlessds"):
            for r in profile(name)["provision"]:
                if not r.get("stickClicks"):
                    self.assertIsNone(re.search(r'(?<![\d.])10[67](?![\d.])', json.dumps(r)), (name, r))
        # Next layout (s_8, which has a turned, a dead and a stretched stop) stays the user's, and so does
        # Linux's touch pointer (s_10).
        self.assertNotRegex(json.dumps(profile("seedlessds")), r'"s_(8|10)"')

    def test_l3_r3_follow_the_combo(self):
        """The hotkey combo's own change runs provisioning (the rules, which read the combo themselves,
        then RetroArch's menu combo), so the L3/R3 binds come off the moment the combo becomes L3 + R3,
        and back when it changes again. The launch-time run (hkfirst53, provisionForLaunch) gives the rules
        the same state."""
        menu = shipped("NanoMenuPS3Menu.cpp")
        at = menu.index('if (!strcmp(b->key, hkcombo::kProp) || !strcmp(b->key, "persist.gammaos.hotkeys.enable"))')
        self.assertIn('std::thread([] { nanohotkeys::provision(""); }).detach();', menu[at:at + 200])
        src = shipped("NanoHotkeys.cpp")
        prov = re.search(r"\nvoid provisionWith\(const Host& host, const std::string& skipPkg\) \{\n(.*?)\n\}\n", src, re.S).group(1)
        self.assertIn("provisionState();", prov)
        # After the rules: they bring RetroArch's menu combo to Thimsy's default (CU-ARCD-RA-MENU).
        self.assertLess(prov.index("provisionProfileRules(p, hotkeysOn, moved, raConfig, state, {}, ra.defaultCfg);"),
                        prov.index("raComboSyncLocked(runningNow(), ra, profiles);"))
        rules = re.search(r"\nvoid provisionProfileRules\(.*?\n\}\n", src, re.S).group(0)
        self.assertIn("provisionFile(real, rule, state);", rules)
        launch = re.search(r"\nLaunchRun provisionForLaunch\(.*?\n\}\n", src, re.S).group(0)
        self.assertIn("provisionProfileRules(*p, in.hotkeysOn, MovedFolders(), std::string(), state, in.appRoots);", launch)
        self.assertIn("in.state = provisionState;", src)
        fn = src[src.index("ProvisionState provisionState() {"):]
        fn = fn[:fn.index("\n}\n")]
        self.assertIn("hkcombo::raComboActive(hkcombo::resolve(combo, legacy, devkeys::current().stickClicks)", fn)
        self.assertIn('property_get_bool("persist.gammaos.hotkeys.enable", true)', fn)

    def test_rules_name_files_the_sync_keeps(self):
        """The files the DS rules write are in the apps' own folders, in a file or folder that is
        one of NanoEmuSync's items (emusync::items, as the patch ships it), so a default set here
        reaches the card's copy."""
        text, = units.sources_or_skip(self, ["NanoEmuSync.cpp"], util.thimsy_patch(text=True))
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
        text, = units.sources_or_skip(self, ["NanoSdMove.cpp"], util.thimsy_patch(text=True))
        body = text[text.index("bool cardBroken = false;"):]
        to_app = body[body.index("case emusync::Act::ToApp: {"):body.index("case emusync::Act::ToCard:")]
        to_card = body[body.index("case emusync::Act::ToCard:"):body.index("case emusync::Act::DeleteApp:")]
        self.assertLess(body.index("emusync::cardListBroken(it, cardText, ta)"), body.index("const bool intoApp ="))
        # Also while WatermelonDS has no list of its own: the card's stays out, and counts as never synced.
        check = body[:body.index("const bool intoApp =")]
        self.assertIn("if (it.byId && act == emusync::Act::ToApp) {", check)
        self.assertRegex(check, r"if \(broken && \(f\.sa < 0 \|\| [^{]*\{[^}]*base\.erase\(f\.key\);\s+continue;")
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
        without the app's folder; none for WatermelonDS's preferences (the screen profiles' now);
        SeedlessDS's shortcuts still bound. dslayout53-8: L3 Swap Screens and R3 Cycle Layout in
        WatermelonDS and Azahar, never over the user's binds or on a button in use, off while the
        hotkey combo is L3 + R3 and back after."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        patch = util.thimsy_patch(text=True)
        rels = ("NanoHotkeys.h", "NanoHotkeys.cpp", "NanoHotkeyCombo.h", "NanoJson.h", "NanoJson.cpp",
                "NanoProvisionFile.h", "NanoProvisionFile.cpp", "NanoHotkeysRun.cpp")
        work = self.path("src")
        os.makedirs(work)
        for rel, text in zip(rels, units.sources_or_skip(self, rels, patch)):
            with open(os.path.join(work, rel), "w", encoding="utf-8") as f:
                f.write(text)
        exe = self.path("provision")
        stubs = os.path.join(FIXTURE, "stubs")
        self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Werror", "-I", stubs, "-I", units.GTEST, "-I", work,
                                os.path.join(FIXTURE, "provision_test.cpp"), os.path.join(work, "NanoHotkeys.cpp"),
                                os.path.join(work, "NanoJson.cpp"),
                                os.path.join(work, "NanoProvisionFile.cpp"), os.path.join(work, "NanoHotkeysRun.cpp")]
                              + util.nano_rust(work) + ["-o", exe], timeout=300))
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
                     "Provision.NoFolderNoSettingsFile", "Provision.WatermelonDsPreferencesAreLeftToTheScreenProfiles",
                     "Provision.SeedlessDsShortcutsStillBind",
                     # azahar53: Azahar 2127's F-key hotkeys in its config.ini
                     "Provision.AzaharHotkeysInItsConfig2127",
                     # review: the file as Azahar re-saves it ("hotkey_... = " with a trailing space)
                     "Provision.AzaharHotkeysInItsResavedConfig2127",
                     # dslayout53-8: L3 swaps, R3 cycles; the hotkey combo on L3 + R3 takes them off
                     "Provision.WatermelonDsL3SwapsR3Cycles", "Provision.WatermelonDsL3R3NeverOverTheUsersBinds",
                     "Provision.L3R3NotBoundWhileTheComboIsOnTheSticks", "Provision.AzaharL3SwapsR3Cycles",
                     "Provision.AzaharL3R3OnlyOnFreeButtons",
                     "Provision.WatermelonDsL3R3OffWhenTheUserLaterUsesTheKey",
                     "Provision.AzaharL3R3OffWhenTheUserLaterUsesTheButton",
                     # merged with hkfirst53 (dslayout53-9): a key in a user's chord is in use too
                     "Provision.WatermelonDsL3R3ChordCountsAsInUse",
                     # CU-ARCD-21: SeedlessDS too
                     "Provision.SeedlessDsL3R3NeverOverTheUsersBinds", "Provision.SeedlessDsL3R3FollowTheCombo",
                     # CU-DS-SIDE-DEFAULT: not over Nano's moved screens
                     "Provision.SeedlessDsL3R3OnlyInItsOwnLayouts",
                     # CU-BORDER-DEFAULT: the border shader, set once
                     "Provision.YabaSanshiroGetsSharpBilinearOnceAndKeepsTheUsersPick",
                     "Provision.PpssppSharpBilinearUpscalerOnceAndOffStaysOff",
                     "Provision.DolphinSharpBilinearResamplingOnce", "Provision.Joey64SharpPixelsOnceInItsVideoFile",
                     "Provision.RetroArchGlobalPresetsMadeOnceAndShadersOn",
                     # bmapsize56: a settings file past 1 MB is provisioned (16 MB limit)
                     "Provision.SettingsFilePastOneMegabyteIsProvisioned",
                     # bmapsize56 review: Azahar's preferences read bounded, no link followed
                     "Provision.AppSettingsReadIsBoundedAndFollowsNoLink"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertFalse(re.search(r"FAILED", proc.stdout))


# ---------------------------------------------------------------- dslayout53: the screen profiles

DS_HEADERS = ("NanoAtomicFile.h", "NanoJson.h", "NanoOwnedFiles.h", "NanoDsLayout.h", "test/unit/nano_test_fs.h",
              "test/unit/nano_test_util.h")
DS_HELPERS = ("NanoJson.cpp", "NanoOwnedFiles.cpp", "NanoDsLayout.cpp")
DS_DATA = os.path.join(util.MODS, "ds-layouts")
GLSLANG_REL = "prebuilts/android-emulator/linux-x86_64/lib64/vulkan/glslangValidator"
# The AOSP tree the run names (AOSP), else the WSL build's (review54: a fixed path skipped both shader
# tests on any other machine).
GLSLANG_PREBUILTS = (os.path.join(util.AOSP, GLSLANG_REL), os.path.join("/aosp/gammaos", GLSLANG_REL))
# The strings the menu adds (Game Options, the system's editor, the values), in every language.
DS_STRINGS = ("Screen Layout", "Swap Top and Bottom", "Applies the next time the game starts", "Emulator's Own",
              "Emulator's Own (changed in %s)", "Set in WatermelonDS (%s)", "Stacked Big + Little", "Side by Side Big + Little", "Auto",
              "Single Screen", "Stacked", "Side by Side", "System Default",
              "How the two screens fill the screen: Auto picks big + little to suit the screen. Emulator's Own "
              "keeps the emulator's layout. Applies the next time the game starts.",
              "Puts the touch screen first (big, upper or left). In Dual Screen the touch screen goes on the "
              "monitor and the top screen on this device, where touch then does nothing.")


def shipped(rel):
    """Nano's file REL as the patch creates it, or for a file it only changes, the lines it adds."""
    patch = util.thimsy_patch(text=True)
    text = units.nano_sources([rel], patch)[0]
    return text if text is not None else units.SdAdoptWiring.added(patch, rel)


def glslang():
    """The command that runs glslangValidator: on PATH, else the AOSP tree's prebuilt (shipped without
    its execute bit, so through the dynamic loader). None when neither is there."""
    found = shutil.which("glslangValidator")
    if found:
        return [found]
    loader = "/lib64/ld-linux-x86-64.so.2"
    for prebuilt in GLSLANG_PREBUILTS:
        if os.access(prebuilt, os.X_OK):
            return [prebuilt]
        if os.path.isfile(prebuilt) and os.access(loader, os.X_OK):
            return [loader, prebuilt]
    return None


class ScreenProfiles(util.TestCase):
    """The DS/3DS screen profiles (NanoDsLayout.h): the geometry on every GammaOS screen size and the
    monitor modes, the choice file, WatermelonDS's layouts, SeedlessDS's nudges, Azahar's keys and the
    ownership rule: every case of test/unit/NanoDsLayout_test.cpp, built with g++ as Soong builds Nano."""

    def test_unit_tests(self):
        src = shipped("test/unit/NanoDsLayout_test.cpp")
        names = re.findall(r"^TEST\((\w+), (\w+)\)", src, re.M)
        self.assertGreaterEqual(len(names), 67)
        proc = units.HostTests.build_and_run_sources(self, "dslayout", DS_HEADERS, DS_HELPERS,
                                                     "test/unit/NanoDsLayout_test.cpp", [],
                                                     data=("test/fixtures/dslayout",))
        for suite, name in names:
            self.assertIn("[       OK ] %s.%s\n" % (suite, name), proc.stdout)

    def test_built_with_nano(self):
        """Soong builds the model into Nano and its unit tests, and the device glue into Nano."""
        patch = util.thimsy_patch(text=True)
        section = re.search(r"^diff --git a/%s/Android\.bp .*?(?=^diff --git )" % re.escape(units.NANO), patch,
                            re.S | re.M)
        self.assertIsNotNone(section)
        added = [l for l in section.group(0).splitlines() if l.startswith("+")]
        self.assertEqual(len([l for l in added if '"NanoDsLayout.cpp"' in l]), 2, added)
        self.assertEqual(len([l for l in added if '"NanoDsLayoutApply.cpp"' in l]), 1, added)

    def test_the_model_has_no_android_code(self):
        """Shared with the Linux build through nanoplat (OA-4): no Android header."""
        for rel in ("NanoDsLayout.h", "NanoDsLayout.cpp"):
            text = shipped(rel)
            for bad in ("<cutils/", "<utils/", "<android-base/", "<gui/", "<ui/", "ALOG"):
                self.assertNotIn(bad, text, rel)

    def test_run_after_the_card_copy_before_every_launch(self):
        """emuSettingsSyncLaunch (every launch passes it, after the emulator is closed: test_nano_units
        ArcadeRemapWiring) copies the card's settings in, then writes the profile, also when emulator
        files are not on the card."""
        src = shipped("NanoSdMove.cpp")
        self.assertIn('#include "NanoDsLayoutApply.h"', src)
        fn = re.search(r"\nvoid NanoMenu::emuSettingsSyncLaunch\(const std::string& pkg, bool beside\) \{\n(.*?)\n\}\n", src, re.S)
        self.assertIsNotNone(fn)
        body = fn.group(1)
        self.assertLess(body.index("emuSettingsSync(card, pkg, true, false);"), body.index("nanodsl::beforeLaunch(pkg, !beside);"))
        self.assertNotIn("!emuSdMode()) return", body)

    def test_the_device_glue(self):
        """Under provisioning's lock (a bounded wait: test_waits_for_a_provisioning_pass), never while the app runs (the
        step's own check), the displays from SurfaceFlinger, WatermelonDS's versionCode asked once
        per APK, the options' properties, a log line with its time."""
        # The step (the lock, the log line) is shared; the device's places are the firmware's
        # EmulatorPaths seam (parity-17: dsLayoutPlaces, moved verbatim from the step).
        src = shipped("NanoDsLayoutApply.cpp")
        for want in ("nanora::raLockWithin(lock, nanohotkeys::kLaunchLockWaitMs)", "nanoseam::dsLayoutPlaces(pkg, &p);",
                     "if (p.io.relabel) p.io.relabel(r.written);",
                     "        nanohotkeys::provisionBeforeLaunch(pkg);   // L3 and R3 follow",
                     '"ds layouts: %s %s, %s %dx%d%s, %s%s, %ld ms"'):
            self.assertIn(want, src)
        fw = shipped("platform/firmware/EmulatorPaths.cpp")
        for want in ("p->running = nanodsl::runningPackages();", "nanodisplay::sfChoose(displays)",
                     # asked with a limit: the home asks on its render thread
                     'runArgv({"/system/bin/cmd", "package", "list", "packages", "--show-versioncode", pkg}, &listing,\n'
                     '                kVersionAskMs) == 0)',
                     "code = listedVersionCode(listing, pkg);",
                     "p->melonVersion = pkg == nanodsl::kMelonPkg ? nanodsl::versionCode(nanodsl::kMelonPkg) : -1;",
                     "p->seedlessVersion = pkg == nanodsl::kSeedlessPkg ? nanodsl::versionCode(nanodsl::kSeedlessPkg) : -1;",
                     # Dual with the panel as the main screen, and two built-in screens (AYN Thor class)
                     "s.panelMain = true;", "s.secondBuiltIn = true;",
                     "property_get_bool(nanodsl::kMelonShaderProp, true)",
                     "property_get_bool(nanodsl::kAzaharShaderProp, false)",
                     "property_get_bool(nanodsl::kSeedlessDualProp, false)",
                     "p->io = nanodsl::fileIo();",
                     '"/system/bin/restorecon"', "p->io.relabel = nanodsl::relabelWritten;"):
            self.assertIn(want, fw)
        # The files, one copy for every platform (CU-GROUP-PARITY-B-4).
        files = shipped("NanoDsLayoutIo.cpp")
        for want in ("nanora::raEditFile(", "nanora::raReplaceFile(", "nanora::raMakeDirLike(", "O_NOFOLLOW"):
            self.assertIn(want, files)
        self.assertNotIn("mkdirsLike", fw)
        self.assertNotIn("popen(", fw)   # waits without end, at the render thread's priority
        header = shipped("NanoDsLayout.h")
        for want in ('kMelonShaderProp = "persist.gammaos.ds.melon_sharp"',
                     'kAzaharShaderProp = "persist.gammaos.ds.azahar_sharp"',
                     'kSeedlessDualProp = "persist.gammaos.ds.seedless_dual"',
                     'kChoicesFile = "/data/system/nano_screen_layouts.json"',
                     'kOwner = "ds-layouts"', "kMelonVersionCode = 41", "kSeedlessVersionCode = 111",
                     'kDataDir = "/system/etc/nano_ds_layouts"'):
            self.assertIn(want, header)

    def test_the_shipped_apps_are_the_versions_written_for(self):
        """Nano writes a DS app's layouts only for the one versionCode it knows: with another APK in the image
        the menu's Screen Layout would do nothing, without a word. So a new APK fails here until its layout
        files (and, for WatermelonDS, requires_native_ds_source below) were read again and the constant, and
        the checksum here, follow."""
        header = shipped("NanoDsLayout.h")
        apps = util.slurp(os.path.join(util.MODS, "added-apps.txt"), text=True)
        for const, pkg, code, sha in (
                ("kMelonVersionCode", "me.magnum.melondualds", 41,   # 0.8.0.rc3
                 "275b16222b9ea7bb7e36f660b7d3d80b535a3707910578fba19ec35259f08456"),
                ("kSeedlessVersionCode", "com.seedlessds.app", 111,   # 1.0.1
                 "33052ab120a4ad0af28c9f72c50d0c45841353268f614652da5d1df6eb5d0dd0")):
            self.assertIn("%s = %d;" % (const, code), header)
            # An app somebody left out of their build has only a commented-out line: nothing to compare.
            self.assertIn("  package=%s  " % pkg, apps)
            for installed in installed_apks(apps, pkg):
                self.assertEqual(installed, sha, "%s: is its versionCode still %d?" % (pkg, code))

    def test_an_old_line_kept_as_a_comment_does_not_hide_the_new_apk(self):
        line = "apk  Ds-%s.apk  name=A DS emulator  package=a.ds  url=https://x/  sha256=%s  source=https://x/\n"
        old, new = line % ("1", "0" * 64), line % ("2", "f" * 64)
        self.assertEqual(installed_apks(old, "a.ds"), ["0" * 64])
        self.assertEqual(installed_apks("# " + old + new, "a.ds"), ["f" * 64])
        self.assertEqual(installed_apks(new + "#" + old, "a.ds"), ["f" * 64])
        self.assertEqual(installed_apks(old + new, "a.ds"), ["0" * 64, "f" * 64])
        self.assertEqual(installed_apks("# " + old, "a.ds"), [])

    def test_waits_for_a_provisioning_pass(self):
        """beforeLaunch as shipped (apply_test.cpp, the model's launch step and SurfaceFlinger faked): the
        layout is written, under the lock, when a multitap pass holds the config lock past 200 ms; one
        that never lets go holds the launch up for a bounded time and nothing is written."""
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
        rels = ("NanoDsLayoutApply.h", "NanoDsLayoutApply.cpp", "NanoDsLayout.h", "NanoDsLayoutIo.h", "NanoHotkeys.h",
                "NanoJson.h", "platform/seams/EmulatorPaths.h")
        texts = units.sources_or_skip(self, rels, util.thimsy_patch(text=True))
        work = self.path("dsapply")
        os.makedirs(os.path.join(work, "platform", "seams"))
        for rel, text in zip(rels, texts):
            with open(os.path.join(work, rel), "w", encoding="utf-8") as f:
                f.write(text)
        exe = os.path.join(work, "dsapply")
        apply = os.path.join(util.TESTS, "fixtures", "nano_ds_apply")
        self.assertOk(util.run(["g++", "-std=c++17", "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra", "-Werror",
                                "-pthread", "-I", os.path.join(FIXTURE, "stubs"),
                                "-I", units.GTEST, "-I", work, os.path.join(apply, "apply_test.cpp"),
                                os.path.join(work, "NanoDsLayoutApply.cpp"), "-o", exe], timeout=300))
        proc = self.assertOk(util.run([exe], env=dict(os.environ, THIMSY_WORK=os.path.realpath(work)), timeout=120))
        for name in ("WaitsForAMultitapPass", "DoesNotWaitWithoutEnd", "OtherAppsDoNotWait",
                     "SeedlessDsRulesFollowTheMoves",
                     "AnAppOpenedBesideAGameTakesNoGame"):
            self.assertIn("[       OK ] DsApply." + name + "\n", proc.stdout)

    def test_the_menu(self):
        """Game Options (a game in one of the three apps) and the system's editor: Screen Layout and
        Swap Top and Bottom, stored in the choice file, applied at the next launch."""
        ps3 = shipped("NanoMenuPS3Menu.cpp")
        for want in ('add("Screen Layout", "dslayout", 22,', 'add("Swap Top and Bottom", "dsswap", 22,',
                     'act == "dslayout" || act == "dsswap"', "nanodsl::cycleGame(&c, con, key, item);",
                     'add("Screen Layout", GSF_DS_LAYOUT,', 'add("Swap Top and Bottom", GSF_DS_SWAP,',
                     "nanodsl::cycleSystem(&c, con, item);", "nanodsl::saveChoices(nanodsl::kChoicesFile, c)",
                     'trDyn("Applies the next time the game starts")', 'trDyn("Emulator\'s Own (changed in %s)")',
                     # review53: a game's own layout in WatermelonDS (R3, or its game settings) is shown.
                     'trDyn("Set in WatermelonDS (%s)")', "nanodsl::melonGameValue(c, key, item, &v)"):
            self.assertIn(want, ps3)

    def test_every_language_has_the_strings(self):
        patch = util.thimsy_patch(text=True)
        langs = sorted(set(re.findall(r"^diff --git a/%s/ps3xmb/i18n/([a-z-]+)\.json " % re.escape(units.NANO), patch, re.M)))
        self.assertGreaterEqual(len(langs), 21)
        for lang in langs:
            # The file as the tree has it, else the lines the patch adds to GammaOS's file.
            text = units.nano_sources(["ps3xmb/i18n/%s.json" % lang], patch)[0]
            if text is not None:
                table = json.loads(text)
            else:
                added = units.SdAdoptWiring.added(patch, "ps3xmb/i18n/%s.json" % lang)
                table = {}
                for line in added.splitlines():
                    line = line.strip().rstrip(",")
                    if line.startswith('"'):
                        k, v = json.loads("{" + line + "}").popitem()
                        table[k] = v
            for key in DS_STRINGS:
                if text is None and key in ("Screen Layout", "Auto", "Single Screen", "Stacked", "Side by Side",
                                            "System Default"):
                    continue   # GammaOS's own file has these (Nano's i18n_check checks the whole file)
                self.assertTrue(table.get(key), (lang, key))
            self.assertIn("%s", table["Emulator's Own (changed in %s)"], lang)
            self.assertIn("%s", table["Set in WatermelonDS (%s)"], lang)


def _parse_assignments(text):
    """RetroArchShaderPreset.parseAssignments (WatermelonDS 0.8.0.rc3)."""
    out, i, n = {}, 0, len(text)
    word = lambda c: c.isalnum() or c == "_"
    while i < n:
        c = text[i]
        if c == "#":
            j = text.find("\n", i)
            i = n if j < 0 else j
            continue
        if not word(c):
            i += 1
            continue
        start = i
        while i < n and word(text[i]):
            i += 1
        key = text[start:i]
        while i < n and text[i].isspace():
            i += 1
        if i >= n or text[i] != "=":
            continue
        i += 1
        while i < n and text[i].isspace():
            i += 1
        if i < n and text[i] == '"':
            i += 1
            start = i
            while i < n and text[i] != '"':
                i += 1
            value = text[start:i]
            if i < n:
                i += 1
        else:
            start = i
            while i < n and not text[i].isspace() and text[i] != "#":
                i += 1
            value = text[start:i]
        if key.strip():
            out[key] = value.strip()
    return out


def _resolve(base, ref):
    ref = ref.replace("\\", "/").strip().strip('"')
    if not ref or ref.startswith("/") or "://" in ref:
        return None
    segs = [s for s in base.rpartition("/")[0].split("/") if s.strip()] if "/" in base else []
    for seg in ref.split("/"):
        if not seg.strip() or seg == ".":
            continue
        if seg == "..":
            if not segs:
                return None
            segs.pop()
        else:
            segs.append(seg)
    return "/".join(segs)


def requires_native_ds_source(preset, read):
    """RetroArchShaderPreset.requiresNativeDsSource (RetroArchShaderPreset.kt:223-284), ported."""
    text = read(preset)
    if text is None:
        return False
    a = _parse_assignments(text)
    shader_keys = sorted((k for k in a if re.fullmatch(r"shader\d+", k, re.I)),
                         key=lambda k: int("".join(ch for ch in k if ch.isdigit()) or 2 ** 31))
    queue = [r for r in (_resolve(preset, a[k]) for k in shader_keys if a[k].strip()) if r]
    texts, seen = [], set()
    while queue:
        path = queue.pop(0)
        if path in seen:
            continue
        seen.add(path)
        t = read(path)
        if t is None:
            continue
        texts.append(t)
        for inc in re.findall(r'^\s*#\s*include\s+"([^"]+)"', t, re.M):
            r = _resolve(path, inc.strip())
            if r:
                queue.append(r)
    if not texts:
        return False
    code = "\n".join(texts).lower()
    if "sourcesize" not in code and "originalsize" not in code and "outputsize" not in code:
        return False
    count = int(a["shaders"]) if a.get("shaders", "").lstrip("-").isdigit() else len(shader_keys)
    viewport = any("viewport" in (a.get("scale_type%d" % i, "").lower(), a.get("scale_type_x%d" % i, "").lower(),
                                  a.get("scale_type_y%d" % i, "").lower()) for i in range(max(count, 0)))
    grid_word = any(w in code for w in ("texelfetch", "texelfetchoffset", "subpix", "retro_pixel", "pixel_size",
                                        "pixel size", "lcd gamma", "lcd grid", "scanline", "scanlines",
                                        "pixel_borders", "tx_to_px", "subpx_coverage"))
    ratio = any(re.search(p, code) for p in (
        r"sourcesize\.(?:xy|x|y)\s*[^;\n]*outputsize\.zw|outputsize\.zw\s*[^;\n]*sourcesize\.(?:xy|x|y)",
        r"originalsize\.(?:xy|x|y)\s*[^;\n]*outputsize\.zw|outputsize\.zw\s*[^;\n]*originalsize\.(?:xy|x|y)",
        r"outputsize\.xy\s*[^;\n]*(?:sourcesize|originalsize)\.zw|(?:sourcesize|originalsize)\.zw\s*[^;\n]*outputsize\.xy"))
    grid = any(re.search(p, code) for p in (
        r"(?:fract|floor)\s*\([^;\n]*sourcesize\.xy|sourcesize\.xy\s*[^;\n]*(?:fract|floor)",
        r"(?:fract|floor|sin|modf)\s*\([^;\n]*originalsize\.xy|originalsize\.xy\s*[^;\n]*(?:fract|floor|sin|modf)"))
    return (grid_word or ratio or grid) if viewport else (grid_word and ratio)


class SharpBilinear(util.TestCase):
    """Thimsy's sharp-bilinear shaders (mods/ds-layouts): WatermelonDS's RetroArch preset and
    Azahar's OpenGL post-processing shader, installed by 59-ds-layouts.sh where Nano reads them."""

    def text(self, rel):
        raw = util.slurp(os.path.join(DS_DATA, rel))
        self.assertNotIn(b"\r", raw, rel)
        return raw.decode("utf-8")

    def test_the_preset(self):
        lines = dict(l.split(" = ", 1) for l in self.text("watermelonds/thimsy/sharp-bilinear.slangp").splitlines() if l)
        self.assertEqual(lines, {"shaders": "1", "shader0": "sharp-bilinear.slang", "filter_linear0": "true",
                                 "scale_type0": "viewport"})

    def test_watermelonds_keeps_the_internal_resolution(self):
        """WatermelonDS feeds a shader the console's 256x192 when RetroArchShaderPreset.
        requiresNativeDsSource says so: its own rule, ported, run on the shipped preset (the preset, its
        shaders and their #includes). This one names none of the frontend's size uniforms, so the
        user's internal resolution is sharpened, not dropped."""
        read = lambda rel: self.text(os.path.join("watermelonds", rel)) if os.path.isfile(
            os.path.join(DS_DATA, "watermelonds", rel)) else None
        self.assertFalse(requires_native_ds_source("thimsy/sharp-bilinear.slangp", read))
        code = self.text("watermelonds/thimsy/sharp-bilinear.slang").lower()
        for token in ("sourcesize", "originalsize", "outputsize"):
            self.assertNotIn(token, code)

    def test_the_ported_rule(self):
        """The port answers as WatermelonDS's own tests expect: a viewport pass naming the size ratio
        or a pixel-grid word needs native input; a shader with no size uniform never does."""
        files = {
            "a/grid.slangp": "shaders = 1\nshader0 = grid.slang\nscale_type0 = viewport\n",
            "a/grid.slang": '#include "inc/common.inc"\nvoid main() { FragColor = vec4(1.0); }\n',
            "a/inc/common.inc": "vec2 s = params.OutputSize.xy * params.SourceSize.zw;\n",
            "a/plain.slangp": "shaders = 1\nshader0 = plain.slang\nscale_type0 = viewport\n",
            "a/plain.slang": "void main() { FragColor = texture(Source, vTexCoord); }\n",
            "a/src.slangp": "shaders = 1\nshader0 = src.slang\nscale_type0 = source\n",
            "a/src.slang": "vec2 p = floor(vTexCoord * params.SourceSize.xy);\n",
            "a/scan.slang": "float scanline = 1.0; vec2 r = params.SourceSize.xy * params.OutputSize.zw;\n",
            "a/scan.slangp": "shaders = 1\nshader0 = scan.slang\n",
        }
        read = files.get
        self.assertTrue(requires_native_ds_source("a/grid.slangp", read))    # through the #include
        self.assertFalse(requires_native_ds_source("a/plain.slangp", read))
        self.assertFalse(requires_native_ds_source("a/src.slangp", read))    # no viewport pass, no grid word
        self.assertTrue(requires_native_ds_source("a/scan.slangp", read))    # a grid word and the ratio
        self.assertFalse(requires_native_ds_source("a/missing.slangp", read))

    def compile(self, stage, text, vulkan):
        tool = glslang()
        if not tool:
            if os.environ.get("CI"):
                self.fail("glslangValidator is missing: scripts/ci_host_libraries.sh installs glslang-tools")
            self.skipTest("glslangValidator isn't on PATH or in the AOSP prebuilts")
        path = self.write("shader." + stage, text)
        proc = util.run(tool + (["-V", "-o", self.path("out.spv")] if vulkan else []) + ["-S", stage, path])
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

    def test_the_slang_compiles(self):
        """Each stage as librashader builds it (the shared lines, then the stage's), as Vulkan GLSL."""
        text = self.text("watermelonds/thimsy/sharp-bilinear.slang")
        common, rest = text.split("#pragma stage vertex", 1)
        vert, frag = rest.split("#pragma stage fragment", 1)
        self.compile("vert", common + vert, True)
        self.compile("frag", common + frag, True)

    def test_the_azahar_shader_compiles(self):
        """As Azahar builds it on Android: GLSL ES 3.20, its header (the declarations of
        post_processing_opengl.cpp's dolphin_shader_header that the shader uses), then the file."""
        header = ("#version 320 es\nprecision highp float;\nprecision highp int;\n"
                  "layout (location = 0) out vec4 color;\nlayout (location = 0) in vec2 frag_tex_coord;\n"
                  "uniform vec4 i_resolution;\nuniform vec4 o_resolution;\nuniform int layer;\n"
                  "uniform sampler2D color_texture;\nuniform sampler2D color_texture_r;\n")
        body = self.text("azahar/thimsy-sharp-bilinear.glsl")
        code = "\n".join(l.split("//")[0] for l in body.splitlines())
        self.assertNotIn("i_resolution", code)   # the cache surface's sub-rectangle: the texture's own size
        self.compile("frag", header + body, False)

    def test_installed_where_nano_reads_them(self):
        text = util.slurp(os.path.join(util.MODS, "59-ds-layouts.sh"), text=True)
        self.assertIn('DEST="$SYSTEM/etc/nano_ds_layouts"', text)
        for rel in ("watermelonds/thimsy/sharp-bilinear.slangp", "watermelonds/thimsy/sharp-bilinear.slang",
                    "azahar/thimsy-sharp-bilinear.glsl"):
            self.assertIn('install_system_file "$SRC/%s" "$DEST/%s"' % (rel, rel), text)
        cpp = shipped("NanoDsLayout.cpp")
        self.assertIn('p.dataDir + "/watermelonds/thimsy/" + f', cpp)
        self.assertIn('p.dataDir + "/azahar/thimsy-sharp-bilinear.glsl"', cpp)

    def test_credited(self):
        self.assertIn("sharp bilinear", util.slurp(os.path.join(util.ROOT, "ATTRIBUTION.md"), text=True).lower())
