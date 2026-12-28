"""Xbox-style triggers (xbox_triggers_plan.md, the owner's "simpler plan"): the built-in pad sends its
triggers only as the axes AXIS_LTRIGGER/RTRIGGER, so the emulators' saved pins on the old L2/R2 keys
(104/105) move to the axes, and nothing else of the user's changes.

- Nano's step on existing installs (NanoTriggerPins, all of test/unit/NanoTriggerPins_test.cpp, built
  with g++ as Soong builds Nano): RetroArch, Dolphin, PPSSPP, SeedlessDS and YabaSanshiro 2 once each,
  recorded in the ownership sidecar; Azahar at every provisioning (its Auto-map binds ZL/ZR to the keys
  again each time; its SharedPreferences, and since 2127.0 config/config.ini of its user folder and the
  per-game files beside it); never while the emulator runs. Its call in provisioning (NanoHotkeys.cpp), with
  Universal Hotkeys off too. Only while gammapad's live virtual pad has no BTN_TL2/BTN_TR2 (on another
  identity preset, with digital_triggers on or gammapad off, nothing moves and nothing is recorded).
- The payloads a new image ships: RetroArch's retroarch.cfg (10-update-emulators.sh) and PPSSPP's
  controls.ini (27-controller-layout.sh), each script's embedded Python run as the mod runs it.
- SeedlessDS's analog triggers left on (only set when unset; owner decision D7).
- The emulators the audit found already on the axes get no step.
"""
import json
import os
import re
import sys

from tests import util
from tests.unit import test_nano_units as units

NANO = units.NANO
TESTS = ("TriggerPinsRetroArch.TheOwnersPinsAndStateHotkeys", "TriggerPinsRetroArch.TheUsersOwnBindsStay",
         "TriggerPinsRetroArch.StateHotkeysTakenOutStayOut",
         "TriggerPinsRetroArch.OtherBindsOnTheTriggerKeysMoveToTheAxis",
         "TriggerPinsRetroArch.LineEndsAndTheLastLineAreKept",
         "TriggerPinsRetroArch.AHandEditedConfigIsReadAsRetroArchReadsIt",
         "TriggerPinsDolphin.TheOwnersGameCubePad", "TriggerPinsDolphin.QualifiedTokensAndOtherDevices",
         "TriggerPinsPpsspp.FastForwardAndPauseKeepOnlyTheAxes", "TriggerPinsPpsspp.AUsersOwnKeyBindMovesToTheAxis",
         "TriggerPinsAzahar.AutoMappedZlZrGoToTheAxes", "TriggerPinsAzahar.ASetKeepsItsOtherButtons",
         "TriggerPinsAzahar.AnAxisTheUserBoundElsewhereKeepsTheKey", "TriggerPinsAzahar.TheOwnersFileHasNothingToMove",
         # azahar53: Azahar 2127's config.ini (and per-game files), from 2127.1.1's own default config
         "TriggerPinsAzahar.Config2127AutoMappedZlZrGoToTheAxes",
         "TriggerPinsAzahar.Config2127AnAxisTheUserBoundElsewhereKeepsTheKey",
         "TriggerPinsAzahar.Config2127LineEndsAndOtherSections", "TriggerPinsRun.Azahar2127ConfigAndPerGameFiles",
         "TriggerPinsAzahar.Config2127AnAxisWithNoDirectionTakesNothing",
         "TriggerPinsAzahar.Config2127AsAzaharResavesIt",
         "TriggerPinsSeedless.LAndROnTheTriggerKeysAreCleared", "TriggerPinsYaba.KeyCodesBecomeTheAxisCodes",
         "TriggerPinsRun.OnceForEachEmulatorThenNever", "TriggerPinsRun.NotWhileTheEmulatorRuns",
         "TriggerPinsRun.NoFileYetOrOneThatCannotBeWrittenIsTriedAgain",
         "TriggerPinsRun.TheCardsLaunchConfigIsDoneWhenItIsThere", "TriggerPinsRun.ARecordedStepReadsNothing",
         "TriggerPinsSeedless.WhetherTheAnalogTriggersAreOn", "TriggerPinsSeedless.ACommentIsNoEntry",
         "TriggerPinsRun.SeedlessWaitsWhenItsSettingCannotBeRead",
         "TriggerPinsRun.OverridesOnACardThatIsOutAreWaitedFor", "TriggerPinsRun.EachDolphinFolderHasItsOwnStep",
         "TriggerPinsRun.DolphinWaitsForThePadsNewName", "TriggerPinsRun.SeedlessKeepsLAndRWhenItsAnalogTriggersAreOff",
         "TriggerPinsRun.NothingMovesWhileThePadHasItsTriggerKeys",
         "TriggerPinsRun.ThePadIsAnalogOnlyWithoutBothTriggerKeys",
         "TriggerPinsRun.EveryFileOfEveryEmulatorIsMoved", "TriggerPinsRun.AStepWaitsForEveryPackageOfItsEmulator",
         "TriggerPinsRun.WhatAnEarlierBuildRecordedIsNotRunAgain")
HEADERS = ("NanoJson.h", "NanoOwnedFiles.h", "NanoRaConfig.h", "NanoTriggerPins.h",
           "NanoSharedFiles.h", "platform/seams/PrivatePlaces.h", "test/unit/nano_test_fs.h",
           "test/unit/nano_test_util.h")
HELPERS = ("NanoJson.cpp", "NanoOwnedFiles.cpp", "NanoRaConfig.cpp", "NanoTriggerPins.cpp")
SEEDLESS_CONFIG = "/data/data/com.seedlessds.app/shared_prefs/seedless_config.xml"


def shipped(rel):
    return units.nano_sources([rel], util.thimsy_patch(text=True))[0]


def mod_script(name, anchor):
    """The embedded Python of mods/NAME that follows ANCHOR (its heredoc)."""
    text = util.slurp(f"{util.MODS}/{name}", text=True)
    at = text.find(anchor)
    assert at >= 0, f"no {anchor!r} in {name}"
    m = re.compile(r"<<'PY'\n(.*?)\nPY\n", re.S).search(text, at)
    assert m, f"no embedded Python after {anchor!r} in {name}"
    return m.group(1)


class NanoStep(util.TestCase):
    def test_trigger_pins(self):
        """Every case of NanoTriggerPins_test.cpp (the module's docstring has them)."""
        proc = units.HostTests.build_and_run_sources(self, "trigpins", HEADERS, HELPERS,
                                                     "test/unit/NanoTriggerPins_test.cpp", [],
                                                     data=("test/fixtures/azahar",))
        for name in TESTS:
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_built_with_nano(self):
        """Soong builds the step into Nano and its unit tests (the patch's Android.bp lines; the test by
        the unit tests' glob, test/unit/*_test.cpp)."""
        patch = util.thimsy_patch(text=True)
        section = re.search(r"^diff --git a/%s/Android\.bp .*?(?=^diff --git )" % re.escape(NANO), patch, re.S | re.M)
        self.assertIsNotNone(section)
        added = [l for l in section.group(0).splitlines() if l.startswith("+") and "NanoTriggerPins.cpp" in l]
        self.assertEqual(len(added), 2, added)

    def test_called_from_provisioning(self):
        """Run in provisioning, before the profiles' rules and whether Universal Hotkeys is on or off,
        with the running emulators and the folders Move Emulator Files may have moved."""
        src = shipped("NanoHotkeys.cpp")
        self.assertIsNotNone(src)
        self.assertIn('#include "NanoTriggerPins.h"', src)
        prov = re.search(r"\nvoid provisionWith\(const Host& host, const std::string& skipPkg\) \{\n(.*?)\n\}\n", src, re.S).group(1)
        self.assertLess(prov.find("if (host.androidSteps) {"), prov.find("triggerPinsLocked(runningNow(), raConfig, moved);"))
        call = prov.find("triggerPinsLocked(runningNow(), raConfig, moved);")   # running looked at again (review53)
        self.assertGreater(call, 0)
        self.assertGreater(call, prov.find("const MovedFolders moved = movedFolders();"))
        self.assertLess(call, prov.find("provisionProfileRules(p, hotkeysOn, moved, raConfig, state"))
        self.assertLess(prov.find("std::set<std::string> skip = runningOf(host);"), call)
        fn = re.search(r"\nvoid triggerPinsLocked\(.*?\n\}\n", src, re.S).group(0)
        for want in ("folderThroughMoveLinks(dir, isCardEmulatorFolder)", "relocatedFile(\"/storage/emulated/0/PSP/SYSTEM/controls.ini\", moved)",
                     # player 1's slot device, fixed (padmerge56): the old device_name is the Dolphin step's
                     # (dolphinWiiLocked) to migrate, which runs before this one
                     # a folder where that rename did not get through waits for it
                     'p.padName = "Thimsy Player 1";', "p.dolphinRenameId = dolwii::kSlots56Id;", "nanoowned::kOwnedFile", "p.running = skip;",
                     # only on the analog-only pad: another identity or digital_triggers keeps 104/105
                     "p.padAnalogOnly = virtualPadAnalogOnly();",
                     "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml",
                     "/data/data/com.seedlessds.app/shared_prefs/keymap.xml",
                     "p.seedlessConfig = \"%s\";" % SEEDLESS_CONFIG,
                     "org.devmiyax.yabasanshioro2/files/yabause/"):
            self.assertIn(want, fn)

    def test_the_files_are_the_ones_the_profiles_write(self):
        """The settings files the step is given are at the places the hotkey profiles write them (Dolphin's two
        Config folders, PPSSPP's controls.ini, SeedlessDS's key map): a wrong path is only a file not there yet."""
        fn = re.search(r"\nvoid triggerPinsLocked\(.*?\n\}\n", shipped("NanoHotkeys.cpp"), re.S).group(0)
        for name, file, folder, count in (("dolphin", "/GCPadNew.ini", True, 2), ("ppsspp", "/controls.ini", False, 1),
                                          ("seedlessds", "/keymap.xml", False, 1)):
            with open(os.path.join(util.MODS, "hotkeys", name + ".json"), encoding="utf-8") as f:
                rules = json.load(f)["provision"]
            paths = {r["file"].replace("${sdcard}", "/storage/emulated/0") for r in rules if r["file"].endswith(file)}
            self.assertEqual(len(paths), count, name)
            for path in sorted(paths):
                self.assertIn('"%s"' % (path[:-len(file)] if folder else path), fn)

    def test_dolphin_config_is_not_synced_back(self):
        """Dolphin's pad settings (Config/GCPadNew.ini, edited where Move Emulator Files' links point)
        are not among the files Nano's emulator sync copies from the card, so no sync brings the old
        `Button L2` back. (SeedlessDS's keymap.xml and Azahar's preferences are synced three ways: the
        app's changed copy goes to the card.)"""
        sync = shipped("NanoEmuSync.cpp")
        self.assertIsNotNone(sync)
        items = re.search(r"const std::vector<Item>& items\(\) \{(.*?)\n\}\n", sync, re.S).group(1)
        dolphin = re.findall(r'\{"dolphin", [^\n]*', items)
        self.assertEqual(dolphin, ['{"dolphin", "org.dolphinemu.dolphinemu", false, "shared_prefs", {}},'])


class Payloads(util.TestCase):
    def run_py(self, script, *paths):
        return util.run([sys.executable, "-I", "-"] + list(paths), input=script)

    def test_retroarch_cfg(self):
        """The shipped retroarch.cfg: player 1's L2/R2 pins nul (the pad's autoconfig decides, +6/+7 for
        the Xbox pad, 104/105 for the raw pad's retrogame_joypad.cfg with gammapad off), Select + L2 /
        R2 on the axes. A second run changes nothing; other binds stay."""
        script = mod_script("10-update-emulators.sh", "trigger keys")
        cfg = ('input_load_state_axis = "nul"\ninput_load_state_btn = "104"\n'
               'input_player1_l2_axis = "nul"\ninput_player1_l2_btn = "104"\ninput_player1_l2_mbtn = "nul"\n'
               'input_player1_r2_axis = "nul"\ninput_player1_r2_btn = "105"\n'
               'input_player1_l_btn = "102"\ninput_save_state_btn = "105"\ninput_save_state_axis = "nul"\n')
        path = self.write("retroarch.cfg", cfg)
        proc = self.assertOk(self.run_py(script, path))
        self.assertIn("retroarch.cfg: 4 trigger key binds moved", proc.stdout)
        self.assertEqual(util.slurp(path, text=True),
                         'input_load_state_axis = "+6"\ninput_load_state_btn = "nul"\n'
                         'input_player1_l2_axis = "nul"\ninput_player1_l2_btn = "nul"\ninput_player1_l2_mbtn = "nul"\n'
                         'input_player1_r2_axis = "nul"\ninput_player1_r2_btn = "nul"\n'
                         'input_player1_l_btn = "102"\ninput_save_state_btn = "nul"\ninput_save_state_axis = "+7"\n')
        proc = self.assertOk(self.run_py(script, path))
        self.assertIn("retroarch.cfg: no trigger key binds", proc.stdout)

    def test_retroarch_cfg_axis_line_missing(self):
        """A hotkey on a trigger key with no axis line gets one after it; a bind with an axis of its own stays."""
        script = mod_script("10-update-emulators.sh", "trigger keys")
        path = self.write("retroarch.cfg", 'input_rewind_btn = "104"\ninput_player1_r2_btn = "105"\n'
                                           'input_player1_r2_axis = "+9"\n')
        self.assertOk(self.run_py(script, path))
        self.assertEqual(util.slurp(path, text=True), 'input_rewind_btn = "nul"\ninput_rewind_axis = "+6"\n'
                                                      'input_player1_r2_btn = "105"\ninput_player1_r2_axis = "+9"\n')

    def test_ppsspp_controls(self):
        """The shipped controls.ini: Fast-forward and Pause keep only the trigger axes (10-4036, 10-4034);
        the faces still move to their positions in the same pass."""
        script = mod_script("27-controller-layout.sh", "PPSSPP's controls")
        import tarfile
        import io
        controls = ("[ControlMapping]\nCircle = 10-96\nCross = 10-97\nSquare = 10-100\nTriangle = 10-99\n"
                    "Fast-forward = 10-4036,10-105,1-62\nPause = 10-4034,10-104\n")
        src = self.path("in.tar")
        with tarfile.open(src, "w") as t:
            data = controls.encode()
            info = tarfile.TarInfo("sdcard/PSP/SYSTEM/controls.ini")
            info.size = len(data)
            t.addfile(info, io.BytesIO(data))
        out = self.path("out.tar")
        self.assertOk(self.run_py(script, src, out))
        with tarfile.open(out) as t:
            got = t.extractfile("sdcard/PSP/SYSTEM/controls.ini").read().decode()
        self.assertEqual(got, "[ControlMapping]\nCircle = 10-97\nCross = 10-96\nSquare = 10-99\nTriangle = 10-100\n"
                              "Fast-forward = 10-4036,1-62\nPause = 10-4034\n")
        # Run again on its own output: nothing left to change (the mod's "already" exit).
        again = self.path("again.tar")
        proc = self.run_py(script, out, again)
        self.assertEqual(proc.returncode, 3, proc.stdout + proc.stderr)
        self.assertIn("already by position", proc.stdout)


class Profiles(util.TestCase):
    def test_seedless_analog_triggers_on(self):
        """SeedlessDS presses DS L/R from the trigger axes only with _AnalogTriggers on (its default):
        set true only when unset (owner decision D7: a user who turned it off keeps that), with Universal
        Hotkeys off too (not a hotkey). No template: with no file SeedlessDS uses its default, true."""
        with open(os.path.join(util.MODS, "hotkeys", "seedlessds.json"), encoding="utf-8") as f:
            profile = json.load(f)
        rules = [r for r in profile["provision"] if "_AnalogTriggers" in r.get("values", {})]
        self.assertEqual(len(rules), 1)
        r = rules[0]
        self.assertEqual((r["file"], r["format"], r["type"], r["mode"], r.get("always")),
                         (SEEDLESS_CONFIG, "xml_prefs", "boolean", "ifUnset", True))
        self.assertEqual(r["values"], {"_AnalogTriggers": "true"})
        self.assertNotIn("template", r)

    def test_no_profile_binds_the_trigger_keys(self):
        """No hotkey profile binds a key the triggers no longer send (104/105, PPSSPP's 10-104/10-105).
        M64Plus FZ's "Thimsy" profile (m64hk53) starts with the app's own built-in "Android Gamepad" map
        as it is (its Z on keycode 104 beside the trigger axes); only what Thimsy adds is checked."""
        from tests.unit.test_m64_hotkeys import GAMEPAD_MAP
        for path in sorted(os.listdir(os.path.join(util.MODS, "hotkeys"))):
            if not path.endswith(".json"):
                continue   # linux/: the Linux profiles, Linux key codes (no Android trigger keys there)
            with open(os.path.join(util.MODS, "hotkeys", path), encoding="utf-8") as f:
                text = f.read()
            for rule in json.loads(text).get("provision", []):
                binds = rule.get("binds", [])
                binds = list(binds.values()) if isinstance(binds, dict) else list(binds)
                values = dict(rule.get("values", {}))
                if path == "mupen64plus-fz.json" and "map" in values:
                    self.assertTrue(values["map"].startswith(GAMEPAD_MAP), path)
                    values["map"] = values["map"][len(GAMEPAD_MAP):]
                for v in list(values.values()) + binds:
                    self.assertNotRegex(str(v), r"(^|[^0-9])10[45]([^0-9]|$)", f"{path}: {v}")


class ThePadProbe(util.TestCase):
    def test_the_probe_reads_the_live_virtual_pad(self):
        """virtualPadAnalogOnly: the node with phys gammapad-virtual, its key bits, trigpins::padAnalogOnly."""
        src = shipped("NanoHotkeys.cpp")
        fn = re.search(r"\nbool virtualPadAnalogOnly\(\) \{\n.*?\n\}\n", src, re.S).group(0)
        self.assertIn("if (!nanoabxy::isGammapadPad(fd)) { close(fd); continue; }", fn)
        self.assertIn("EVIOCGBIT(EV_KEY, sizeof(keys))", fn)
        self.assertIn("return trigpins::padAnalogOnly(read, has(BTN_TL2), has(BTN_TR2));", fn)
        self.assertIn("return trigpins::padAnalogOnly(false, false, false);", fn)
        self.assertIn('#include "NanoAbxy.h"', src)
        pins = shipped("NanoTriggerPins.cpp")
        run = pins[pins.index("Result run(const Places& p) {"):]
        self.assertLess(run.index("if (!p.padAnalogOnly) return r;"), run.index("anyRunning("))
