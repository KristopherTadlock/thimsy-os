"""hkfirst53: hotkeys from the very first game (owner reports 2026-12-16, test 53: "hotkey don't seem
to work on seedless ds", "hotkeys don't seem to work on watermelonds").

On the Cube GammaHotkeys sent F2/F4/F6, but SeedlessDS 1.0.1's shared_prefs/keymap.xml held only
_KeyMapVer (it is made at its first game, after Nano had provisioned) and WatermelonDS's
files/controller_config.json did not exist at all (the app writes it only when the user changes the
controls), and Nano only edited files that exist. Now the rules bring the file as the app writes it
("template", with "mkdir" for the folders inside the app's own folder), and Nano runs the launched
app's rules right before it starts it (provisionBeforeLaunch, from emuSettingsSyncLaunch), so a
first game right after an install or a Clear Data has its hotkeys.

Sources read (read-only clones): WatermelonDS 0.8.0.rc3 (9bd6a0d: DefaultControllerConfigurationFactory,
ControllerConfiguration, InputConfigDto, Migrator, Migration33to34), SeedlessDS 1.0.1 (cb80196; the
APK's 3bd4645 has the same KeyMap.kt), ARMSX2 2.9.2 (ControllerMappings.SysHotkey, ConfigStore).
The rules run through Nano's own code (NanoHotkeys.cpp provisionFile, built with g++ beside
tests/fixtures/nano_hotkeys/first_game_test.cpp).
"""
import json
import os
import re
import shutil

from tests import util
from tests.unit import test_nano_units as units

HOTKEYS = os.path.join(util.MODS, "hotkeys")
FIXTURE = os.path.join(util.TESTS, "fixtures", "nano_hotkeys")
MELON_PREFS = "/data/data/me.magnum.melondualds/shared_prefs/me.magnum.melondualds_preferences.xml"
MELON_CONTROLS = "/data/data/me.magnum.melondualds/files/controller_config.json"
SEEDLESS_KEYMAP = "/data/data/com.seedlessds.app/shared_prefs/keymap.xml"
EMPTY_PREFS = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n</map>\n"
# WatermelonDS 0.8.0.rc3 ControllerConfiguration.configurableInput: the inputs its file always lists.
MELON_INPUTS = ["A", "B", "X", "Y", "LEFT", "RIGHT", "UP", "DOWN", "L", "R", "START", "SELECT", "HINGE", "PAUSE",
                "FAST_FORWARD", "HOLD_FAST_FORWARD", "MICROPHONE", "RESET", "SWAP_SCREENS", "QUICK_SAVE", "QUICK_LOAD",
                "REWIND", "CYCLE_LAYOUT", "EXIT_GAME", "SCREENSHOT"]
# DefaultControllerConfigurationFactory: A on BUTTON_B (97), B on BUTTON_A (96), X on BUTTON_Y, Y on
# BUTTON_X, the D-pad on the hat axes (15/16) with the left stick (0/1) as the alternate.
MELON_KEYS = {"A": 97, "B": 96, "X": 100, "Y": 99, "L": 102, "R": 103, "START": 108, "SELECT": 109, "PAUSE": 110}
MELON_AXES = {"LEFT": (15, 0, "NEGATIVE"), "RIGHT": (15, 0, "POSITIVE"), "UP": (16, 1, "NEGATIVE"),
              "DOWN": (16, 1, "POSITIVE")}
F_KEYS = {"F2": 132, "F4": 134, "F6": 136, "F7": 137, "F8": 138}


def profile(name):
    with open(os.path.join(HOTKEYS, name + ".json"), encoding="utf-8") as f:
        return json.load(f)


def rules_for(name, file):
    return [r for r in profile(name).get("provision", []) if r.get("file") == file]


def melon_controls_rule():
    """WatermelonDS's controls rule: the one that makes the file and binds the F-keys (the other rule on
    the file is the L3/R3 one, "stickClicks", dslayout53-8)."""
    (r,) = [r for r in rules_for("watermelonds", MELON_CONTROLS) if not r.get("stickClicks")]
    return r


def shipped(rel):
    patch = util.thimsy_patch(text=True)
    text = units.nano_sources([rel], patch)[0]
    return text if text is not None else units.SdAdoptWiring.added(patch, rel)


def function(src, signature):
    start = src.index(signature)
    return src[start:src.index("\n}\n", start) + 3]


class WatermelonDs(util.TestCase):
    def test_controls_template_is_the_apps_default(self):
        """The file WatermelonDS would write with its defaults (kotlinx.serialization, compact, defaults
        not written: no altAssignment where it is none, slot2AnalogMapping only useDeviceFilter): every
        configurable input in its order, so no pad input is left unbound (an input missing from an
        existing file is unbound, ControllerConfiguration)."""
        r = melon_controls_rule()
        t = r["template"]
        self.assertNotIn(" ", t)
        doc = json.loads(t)
        self.assertEqual(list(doc), ["inputMapper", "slot2AnalogMapping"])
        self.assertEqual(doc["slot2AnalogMapping"], {"useDeviceFilter": False})
        self.assertEqual([e["input"] for e in doc["inputMapper"]], MELON_INPUTS)
        for e in doc["inputMapper"]:
            i = e["input"]
            if i in MELON_KEYS:
                self.assertEqual(e, {"input": i, "assignment": {"type": "key", "deviceId": None, "keyCode": MELON_KEYS[i]}})
            elif i in MELON_AXES:
                axis, alt, d = MELON_AXES[i]
                self.assertEqual(e, {"input": i, "assignment": {"type": "axis", "deviceId": None, "axisCode": axis, "direction": d},
                                     "altAssignment": {"type": "axis", "deviceId": None, "axisCode": alt, "direction": d}})
            else:
                self.assertEqual(e, {"input": i, "assignment": {"type": "none"}})

    def test_binds_are_the_profiles_keys(self):
        r = melon_controls_rule()
        a = profile("watermelonds")["actions"]
        want = {"QUICK_SAVE": a["save_state"]["key"], "QUICK_LOAD": a["load_state"]["key"],
                "FAST_FORWARD": a["fast_forward"]["key"], "REWIND": a["rewind"]["key"], "EXIT_GAME": a["quit"]["key"]}
        self.assertEqual(r["binds"], {k: str(F_KEYS[v]) for k, v in want.items()})
        self.assertLessEqual(set(r["binds"]), set(MELON_INPUTS))
        self.assertFalse(set(F_KEYS.values()) & set(MELON_KEYS.values()))   # free keys in the defaults

    def test_update_mark_before_the_controls(self):
        """A fresh install's first start runs every update from version 6 (Migrator: last_version unset),
        and Migration33to34 deletes a controls file it cannot read as the old format. So the preferences
        are made (when missing) with last_version 34, a long as Migrator reads it, only when unset; the
        updates from 34 on still run. The controls are made only once the preferences have a mark."""
        rules = profile("watermelonds")["provision"]
        prefs = rules_for("watermelonds", MELON_PREFS)
        mark = [r for r in prefs if "last_version" in r["values"]]
        self.assertEqual(len(mark), 1)
        m = mark[0]
        self.assertEqual((m["format"], m["type"], m["mode"], m["values"]), ("xml_prefs", "long", "ifUnset", {"last_version": "34"}))
        self.assertEqual(m["template"], EMPTY_PREFS)
        self.assertIs(m["mkdir"], True)
        self.assertNotIn("always", m)
        c = melon_controls_rule()
        self.assertEqual(c["requires"], {"file": MELON_PREFS, "contains": 'name="last_version"'})
        self.assertIs(c["mkdir"], True)
        self.assertLess(rules.index(m), rules.index(c))
        # No Dual Screen preset rule (dslayout53): the screen profile writes it after these rules.
        self.assertEqual(prefs, [m])
        # The L3/R3 rule edits the file the controls rule made: after it, with no template of its own.
        (sticks,) = [r for r in rules_for("watermelonds", MELON_CONTROLS) if r.get("stickClicks")]
        self.assertLess(rules.index(c), rules.index(sticks))
        self.assertNotIn("template", sticks)


class SeedlessDs(util.TestCase):
    def test_keymap_template_is_version_2(self):
        """SeedlessDS 1.0.1 KeyMap: PREFS "keymap", SCHEMA_VER 2; migrate() (a missing or older
        _KeyMapVer) erases only the k_ button keys, never the s_ shortcuts. The file it writes at its
        first game holds just _KeyMapVer 2, which the template is."""
        rules = rules_for("seedlessds", SEEDLESS_KEYMAP)
        self.assertEqual(len(rules), 2)   # the hotkeys, and L3 and R3 (test_ds_layouts)
        for r in rules:
            self.assertEqual(r["template"], "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
                                            "    <int name=\"_KeyMapVer\" value=\"2\" />\n</map>\n")
            self.assertIs(r["mkdir"], True)
            self.assertEqual((r["format"], r["type"], r["mode"]), ("xml_prefs", "int", "add"))

    def test_shortcuts_are_still_s1_s2_s3(self):
        """specials: fn 1 Fast Forward, 2 Quick Save, 3 Quick Load; the first key map profile's key is
        "s_<fn>" (sKey). Its key is free only when no other shortcut or button of that profile has it."""
        (r,) = [r for r in rules_for("seedlessds", SEEDLESS_KEYMAP) if not r.get("stickClicks")]
        a = profile("seedlessds")["actions"]
        self.assertEqual(r["values"], {"s_1": str(F_KEYS[a["fast_forward"]["key"]]),
                                       "s_2": str(F_KEYS[a["save_state"]["key"]]),
                                       "s_3": str(F_KEYS[a["load_state"]["key"]])})
        self.assertEqual(r["unique"], ["s_", "k_"])

    def test_note_no_longer_waits_for_a_game(self):
        self.assertNotIn("first game", profile("seedlessds")["note"])


class Rules(util.TestCase):
    def test_folders_only_inside_the_apps_own_folder(self):
        """A rule makes folders only with a file to put there, only inside /data/data/<its package>
        (never the app's own folder, never shared storage, which Android makes for the app), and at
        most as deep as the file's folder is below that. One padmerge56 exception:
        ${ra_autoconfig}/android/Thimsy Player.cfg, RetroArch's autoconfig folder in its app data
        (/data/data/com.retroarch.aarch64/autoconfig, never /data/user/0), where NanoRaConfig points
        joypad_autoconfig_dir; mkdir 2 makes autoconfig/android."""
        for name in sorted(n for n in os.listdir(HOTKEYS) if n.endswith(".json")):   # not linux/ (SYNC54 overlays)
            p = profile(name[:-5])
            for r in p.get("provision", []):
                if "mkdir" not in r:
                    continue
                self.assertIn("template", r, name)
                if r["file"] == "${ra_autoconfig}/android/Thimsy Player.cfg":
                    self.assertEqual(name, "retroarch.json")
                    self.assertEqual(r["mkdir"], 2)
                    continue
                m = re.fullmatch(r"/data/data/([a-z0-9_.]+)/(.+)", r["file"])
                self.assertTrue(m, f"{name}: {r['file']}")
                self.assertIn(m[1], p["packages"], name)
                levels = 1 if r["mkdir"] is True else r["mkdir"]
                self.assertIsInstance(levels, int, name)
                self.assertLessEqual(levels, m[2].count("/"), f"{name}: {r['file']}")

    def test_armsx2_preferences_made_when_missing(self):
        # The hotkey rule; padmerge56 adds two onceIfDefault player rules on
        # the same file (checked by scripts/check_player_provisioning.py).
        (r,) = [r for r in profile("armsx2")["provision"] if r.get("mode") == "add"]
        self.assertEqual(r["template"], EMPTY_PREFS)
        self.assertIs(r["mkdir"], True)
        self.assertEqual(r["mode"], "add")


class Wiring(util.TestCase):
    def test_every_launch_provisions_the_launched_app(self):
        """emuSettingsSyncLaunch (every launch path of both homes: Quick Resume's two handoffs,
        armAppLaunchTrigger, the overlay's launch worker, and startAppOnScreen: below) runs the launched app's rules after the
        card's settings sync, with or without the card mode; a kept app is named as possibly running
        (review: a process list can miss a process named otherwise). The DS/3DS screen profile comes
        after it (dslayout53 merge): these rules make the files the profile needs on a first game."""
        sync = function(shipped("NanoSdMove.cpp"), "void NanoMenu::emuSettingsSyncLaunch(const std::string& pkg, bool beside) {")
        self.assertIn("    const bool kept = backgroundHas(pkg);", sync)
        self.assertIn("    nanohotkeys::provisionBeforeLaunch(pkg, kept);\n"
                      "    nanodsl::beforeLaunch(pkg, !beside);\n}\n", sync)
        self.assertLess(sync.index("emuSettingsSync(card, pkg, true, false)"), sync.index("provisionBeforeLaunch"))
        self.assertNotIn("!emuSdMode()) return", sync)
        self.assertIn('#include "NanoHotkeys.h"', shipped("NanoSdMove.cpp"))
        for rel, signature, starts in (
                ("NanoMenuInput.cpp", "void NanoMenu::armAppLaunchTrigger(const std::string& syncPkg) {", "retroarch(\"1\")"),
                ("NanoMenuOverlay.cpp", "void NanoMenu::overlayLaunchCommand(", "nanoseam::overlaylaunch::start(pkg, finalCmd,")):
            path = function(shipped(rel), signature)
            self.assertLess(path.index("emuSettingsSyncLaunch(pkg)"), path.index(starts), signature)
        resume = shipped("NanoMenu.cpp")   # Quick Resume's two handoffs
        handoffs = [m.start() for m in re.finditer(r'LaunchTuple\(\)\.doLaunch\("1"\)', resume)]
        self.assertEqual(len(handoffs), 2)
        for at in handoffs:
            self.assertIn('emuSettingsSyncLaunch("com.retroarch.aarch64");', resume[at - 400:at])

    def test_an_app_opened_on_its_own_screen_is_made_ready_first(self):
        """The Control Center's three starts (RG DS) and the second screen's in Dual Screen went straight to
        `am start`: after a Clear Data the emulator had no hotkeys, and a new DS or 3DS screen layout was not
        applied. All go through startAppOnScreen, the one caller of the two seam starts but for the home's
        way out (test_worker_exit.py)."""
        start = function(shipped("NanoSdMove.cpp"), "void NanoMenu::startAppOnScreen(")
        leaving = function(shipped("NanoSdMove.cpp"), "void NanoMenu::firePanelStart() {")
        ready = start.index("emuSettingsSyncLaunch(pkg, true);")
        for call in ("wanted()", "nanoseam::apps::launchReplacing(", "nanoseam::apps::launchOnDisplay("):
            self.assertLess(ready, start.index(call), call)
        nano = os.path.join(util.ROOT, "nano")
        for name in sorted(os.listdir(nano)):
            if not name.endswith((".cpp", ".h")):
                continue
            text = util.slurp(os.path.join(nano, name), text=True)
            if name == "NanoSdMove.cpp":
                text = text.replace(start, "").replace(leaving, "")
            for call in ("apps::launchReplacing(", "apps::launchOnDisplay(", "am start --display %d -n"):
                self.assertNotIn(call, text, name)
        cc = shipped("NanoControlCenter.cpp")
        tap = function(cc, "void NanoMenu::ccLaunchBottomApp(const std::string& pkg) {")
        for call in ("ccReplaceTopApp(cur, pkg, -1);", "ccReplaceTopApp(cur, pkg, td);"):
            self.assertIn(call, tap)
        for body, call in ((tap, "startAppOnScreen(prev, pkg, bd);"),
                           (function(cc, "void NanoMenu::ccReplaceTopApp("), "startAppOnScreen(cur, pkg, display, ")):
            self.assertRegex(body, r"(?s)ccAppsRun\(\[[^\]]*\] \{(?:(?!ccAppsRun).)*" + re.escape(call))   # never the render thread
        panel = function(shipped("NanoMenuOverlay.cpp"), "bool NanoMenu::panelLaunch(")
        self.assertLess(panel.index("std::thread(["), panel.index("startAppOnScreen("))

    def test_the_app_being_replaced_keeps_the_pad_and_the_menu_until_the_new_one_is_ready(self):
        """killing=1 keeps the Quick Menu away, and the preparation can wait seconds for a lock, with the old
        game still in front: killing and everything that names the new app are written only right before the
        old one is stopped, and not at all after a Back hold or another launch from the menu."""
        cc = shipped("NanoControlCenter.cpp")
        replace = function(cc, "void NanoMenu::ccReplaceTopApp(")
        ready = replace.index("startAppOnScreen(cur, pkg, display, [&] {")
        for write in ('property_set("sys.gammaos.nano.killing", "1");', "clearLaunchedGame();", "appSessionWrite(pkg);",
                      "commitLaunch(names);", 'property_set("sys.gammaos.nano.app_launched", "1");'):
            self.assertLess(ready, replace.index(write), write)
            self.assertLess(replace.index("if (began) {"), replace.index(write), write)
        self.assertIn("mGoHomeCount.load() == goHome && self->mLaunchGen.load() == launchGen;", replace)
        self.assertLess(replace.index("if (!began) return;"), replace.index('property_set("sys.gammaos.nano.killing", "0");'))
        tap = function(cc, "void NanoMenu::ccLaunchBottomApp(const std::string& pkg) {")
        for write in ("nano.killing", "appSessionWrite(", "commitLaunch(", "nano.app_launched"):
            self.assertNotIn(write, tap)
        # Which start a tap needs is read from launch_app, still the old app's: no other tap is taken till then.
        self.assertLess(tap.index("mCcTopStart.load("), tap.index("dualstackHas(pkg)"))

    def test_an_app_that_runs_is_not_stopped_when_it_is_brought_to_a_screen(self):
        """emuSettingsSync stops the app it is asked to launch when the card's settings differ: right for a
        launch, but a game brought to the other screen would be lost. The other two steps leave a running
        app alone by themselves."""
        sync = function(shipped("NanoSdMove.cpp"), "void NanoMenu::emuSettingsSyncLaunch(const std::string& pkg, bool beside) {")
        self.assertIn("if (!card.empty() && !(beside && sdPkgRunning(pkg))) {", sync)

    def test_the_gone_watch_waits_for_the_start(self):
        """Making an app ready can take longer than the watch's grace (2.5 s): it would be taken for closed."""
        cc = shipped("NanoControlCenter.cpp")
        overlay = shipped("NanoMenuOverlay.cpp")
        poll = function(cc, "void NanoMenu::ccPollBottomAppExit() {")
        self.assertLess(poll.index("if (mScreenStarts.load("), poll.index("if (t - mCcBottomWatchMs < 1000) return;"))
        tick = function(overlay, "void NanoMenu::panelAppTick() {")
        self.assertLess(tick.index("if (mScreenStarts.load("), tick.index("if (t - mPanelAppWatchMs <"))
        for body in (function(cc, "void NanoMenu::ccLaunchBottomApp(const std::string& pkg) {"),
                     function(overlay, "bool NanoMenu::panelLaunch(")):
            self.assertEqual((body.count("mScreenStarts.fetch_add(1,"), body.count("mScreenStarts.fetch_sub(1,")), (1, 1))

    def test_no_start_while_the_emulators_files_move(self):
        """As overlayLaunchCommand: an emulator opened on its own screen while its files move to the card (or a
        BIOS install writes them) would run on half of them."""
        for rel, signature in (("NanoControlCenter.cpp", "void NanoMenu::ccLaunchBottomApp(const std::string& pkg) {"),
                               ("NanoMenuOverlay.cpp", "bool NanoMenu::panelLaunch(")):
            body = function(shipped(rel), signature)
            self.assertLess(body.index("appStartHeld(pkg)"), body.index("startAppOnScreen("), rel)
        back = function(shipped("NanoMenuOverlay.cpp"), "bool NanoMenu::monitorAppToPanelRestart() {")
        self.assertLess(back.index("appStartHeld(pkg)"), back.index("overlayQuitToHome(true);"))

    def test_launch_provisioning_is_small(self):
        """Only the launched app's profiles and only their private files (no shared storage or card,
        which can stall the launch), nothing for an app without rules (before the lock and the process
        list), a busy lock waited for at most half a second, a slow run logged as a warning. The run's
        cases execute in first_game_test.cpp (Launch*)."""
        src = shipped("NanoHotkeys.cpp")
        fn = function(src, "LaunchRun provisionForLaunch(")
        early = fn.index("if (launchProfiles(profiles, pkg, {}, in.appRoots).empty()) return LaunchRun::kNoRules;")
        self.assertLess(early, fn.index("open(in.lockPath"))
        self.assertLess(fn.index("if (in.kept) return LaunchRun::kKept;"), fn.index("open(in.lockPath"))
        self.assertIn("nanora::raLockWithin(lock, in.waitMs)", fn)
        self.assertNotIn("flock(lock, LOCK_EX)", fn)
        self.assertIn("provisionProfileRules(*p, in.hotkeysOn, MovedFolders(), std::string(), state, in.appRoots)", fn)
        # The L3/R3 screen keys' state (dslayout53-8), read only when the app's rules run.
        self.assertIn("const ProvisionState state = !todo.empty() && in.state ? in.state() : ProvisionState();", fn)
        for heavy in ("raComboSyncLocked", "mameProfilesOnce", "triggerPinsLocked", "dolphinWiiLocked", "movedFolders()",
                      "raLaunchConfigNow"):
            self.assertNotIn(heavy, fn)
        self.assertIn('inline constexpr const char* kAppDataRoot = "/data/data/";', shipped("NanoHotkeys.h"))
        self.assertIn("int waitMs = 1000;", shipped("NanoHotkeys.h"))
        wrap = function(src, "void provisionBeforeLaunchWith(const Host& host, const std::string& pkg, bool kept) {")
        self.assertIn("in.appRoots = host.launchRoots;", wrap)   # SYNC54 slice 3 (Linux: the config homes)
        self.assertIn("host.androidSteps ? runningPackages()", wrap)
        self.assertIn("provisionForLaunch(loadProfilesFrom(host.profileDirs), pkg, in)", wrap)
        # The platform's part comes from the HotkeyPaths seam in NanoHotkeysRun.cpp, which the unit
        # tests do not build (NanoHotkeys.cpp names no seam).
        self.assertNotIn("nanoseam::", src)
        run = shipped("NanoHotkeysRun.cpp")
        self.assertIn("h.launchRoots = nanoseam::hotkeyLaunchRoots();", run)
        self.assertIn("h.launchRunning = [] { return nanoseam::hotkeyRunningEmulators(); };", run)
        self.assertIn("provisionBeforeLaunchWith(platformHost(), pkg, kept);", run)
        self.assertIn("h.launchRoots = {kAppDataRoot};", function(src, "Host nanoHost() {"))
        self.assertIn("in.state = provisionState;", wrap)
        self.assertIn("if (ms >= 50) ALOGW(", wrap)
        # provision() and the launch run the same per-profile rules, hotkeys switch included.
        rules = function(src, "void provisionProfileRules(")
        self.assertIn('if (!hotkeysOn && !rule.getBool("always")) continue;', rules)
        self.assertIn("provisionFile(real, rule, state);", rules)
        prov = function(src, "void provisionWith(const Host& host, const std::string& skipPkg) {")
        self.assertIn("provisionProfileRules(p, hotkeysOn, moved, raConfig, state, {}, ra.defaultCfg);", prov)
        # ...and the background run leaves an app being launched alone (the launch mark).
        self.assertLess(prov.index("launchMarkCovers(mark, p, bootMs())"), prov.index("provisionProfileRules(p,"))

    def test_launch_rules_are_private_files(self):
        """The launch-time run covers exactly the profiles with a rule under /data/data/."""
        private = sorted(n[:-5] for n in os.listdir(HOTKEYS) if n.endswith(".json")
                         if any(r.get("file", "").startswith("/data/data/") for r in profile(n[:-5]).get("provision", [])))
        # joey64 and yabasanshiro2: their shader settings, set once (owner54-6).
        # hakux: padmerge56 json_slots controllers.json under /data/data/.
        self.assertEqual(private, ["armsx2", "hakux", "joey64", "mupen64plus-fz", "seedlessds", "watermelonds", "yabasanshiro2"])


class Docs(util.TestCase):
    def test_no_first_game_wait_left(self):
        hk = util.slurp(os.path.join(util.ROOT, "HOTKEYS.md"), text=True)
        self.assertNotIn("first game has started", hk)
        for app in ("| WatermelonDS ", "| SeedlessDS 1.0.1 "):
            row = next(l for l in hk.splitlines() if l.startswith(app))
            self.assertIn("first game", row)   # says it works from the first game
        self.assertIn("### hkfirst53-1", util.slurp(os.path.join(util.ROOT, "OWNER_DECISIONS_45.md"), text=True))
        todo = util.slurp(os.path.join(util.ROOT, "TODO.md"), text=True)
        self.assertIn("Clear Data", todo[todo.index("## Hotkeys from the first game"):])


class Engine(util.TestCase):
    def test_provisioning(self):
        """The rules as Nano applies them (first_game_test.cpp)."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        patch = util.thimsy_patch(text=True)
        rels = ("NanoHotkeys.h", "NanoHotkeys.cpp", "NanoHotkeyCombo.h", "NanoJson.h", "NanoJson.cpp",
                "NanoProvisionFile.h", "NanoProvisionFile.cpp", "NanoHotkeysRun.cpp")   # provision layer + loadProfiles (SYNC54)
        work = self.path("src")
        os.makedirs(work)
        for rel, text in zip(rels, units.nano_sources(rels, patch)):
            if text is None:
                self.skipTest(f"neither the AOSP tree nor the patch has {rel}")
            with open(os.path.join(work, rel), "w", encoding="utf-8") as f:
                f.write(text)
        exe = self.path("firstgame")
        stubs = os.path.join(FIXTURE, "stubs")
        self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Werror", "-pthread", "-I", stubs, "-I", units.GTEST, "-I", work,
                                os.path.join(FIXTURE, "first_game_test.cpp"), os.path.join(work, "NanoHotkeys.cpp"),
                                os.path.join(work, "NanoJson.cpp"), os.path.join(work, "NanoProvisionFile.cpp"), os.path.join(work, "NanoHotkeysRun.cpp")]
                              + util.nano_rust(work) + ["-o", exe], timeout=300))
        apps = self.path("apps")
        os.makedirs(apps)
        env = dict(os.environ, THIMSY_HOTKEYS=HOTKEYS, THIMSY_WORK=os.path.realpath(apps))
        proc = self.assertOk(util.run([exe], env=env))
        self.assertRegex(proc.stdout, r"\n\d+ tests, 0 failed\n$")
        for name in ("WatermelonDsFromNothing", "WatermelonDsAppHasRunNoControls", "WatermelonDsDefaultFileGetsTheBinds",
                     "WatermelonDsUsersBindsStay", "WatermelonDsNoMarkNoControls", "SeedlessDsFromNothing",
                     "SeedlessDsVersion2Keymap", "SeedlessDsUsersBindsStay", "Armsx2FromNothing",
                     "NewFoldersAndFilesTakeTheAppsLabel", "NoAppFolderNothingMade",
                     "LaunchProvisionsOnlyTheLaunchedApp", "LaunchOfAnAppWithoutRulesDoesNothing",
                     "WatermelonDsKeyOnAnAlternateOrChordStays", "NeverTheAppsOwnFolder", "LaunchRunsTheAppsRules",
                     "LaunchWaitsForABusyLockThenRuns", "LaunchLockStaysBusy", "LaunchOfARunningAppTouchesNothing",
                     "LaunchOfAKeptAppTouchesNothing", "LaunchOfSeedlessDsFollowsItsLayout",
                     "LaunchWithHotkeysOffRunsOnlyAlwaysRules",
                     "M64PlayersHaveTheirProfileWithHotkeysOff", "M64DeletedProfileComesBackWithHotkeysOff",
                     "LaunchOfAnAppWithoutPrivateRulesDoesNothing", "LaunchMarkCovers"):
            self.assertIn("[       OK ] FirstGame." + name + "\n", proc.stdout)
        self.assertFalse(re.search(r"FAILED", proc.stdout))
