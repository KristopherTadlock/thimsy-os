"""Thimsy's Wii Remote layouts for Dolphin (wiictl53): Dolphin bound no Wii Remote button on Android,
so Wii games ignored the pad and the button map was blank.

- The data (mods/dolphin-wii): 21 profiles and the per-game table, written by
  tools/dolphin-wii/wii_layouts.py (--check: the files, the history of shipped hashes and the unit
  tests' copy are what it writes); every owner game in the table.
- Nano's step (NanoDolphinWii, all of test/unit/NanoDolphinWii_test.cpp, built with g++ as Soong
  builds Nano): the profiles, the 3-letter game files, Dolphin's copies of them in <ID6>.ini, the
  Wii Remote 1 fill and its repair (tied to the launched game), never over the user's files, only
  the files Dolphin never writes while it runs; its calls in provisioning and before every Dolphin
  launch, and the Wii Layouts switch.
- The image: 56-dolphin-wii.sh installs the data in /system/etc/nano_dolphin_wii.
- The files for the owner's Cube now (wii_layouts.py --apply): 21 profiles and 116 game files.
"""
import json
import os
import re
import sys

from tests import util
from tests.unit import test_nano_units as units
from tests.unit.test_dolphin import BASH, needs_bash

NANO = units.NANO
TOOL = os.path.join(util.ROOT, "tools", "dolphin-wii", "wii_layouts.py")
DATA = os.path.join(util.MODS, "dolphin-wii")
TESTS = ("DolphinWiiData.TheTableAndItsProfilesLoad", "DolphinWiiData.EveryGameNamesAShippedProfile",
         "DolphinWiiData.TheTableCoversEveryOwnerGame", "DolphinWiiData.GameFileText",
         "DolphinWiiData.HistoryHasTheShippedHashes", "DolphinWiiData.AnyPadNameHashesAsShipped",
         "DolphinWiiLint.Nunchuk", "DolphinWiiLint.Sideways", "DolphinWiiLint.Classic", "DolphinWiiLint.NsmbWii",
         "DolphinWiiLint.MarioGalaxy", "DolphinWiiLint.TwilightPrincess", "DolphinWiiLint.SkywardSword",
         "DolphinWiiData.MultiplayerGamesTakeTheirLayout", "DolphinWiiData.OthersNameTheirOwnCopies",
         "DolphinWiiData.OthersMustBeAShippedProfile", "DolphinWiiData.CompleteProfilesWithOthers",
         "DolphinWiiLint.CoStar", "DolphinWiiLint.Party", "DolphinWiiLint.Racer", "DolphinWiiLint.ExciteTruck",
         "DolphinWiiLint.ProStreet", "DolphinWiiData.MoveToOthers", "DolphinWiiLint.NunchukTilt",
         "DolphinWiiLint.ClassicNoPointer", "DolphinWiiLint.PrimeTrilogy", "DolphinWiiLint.TheMultiplayerLayouts",
         "DolphinWiiRun.ADeletedCoStarTakesTheGalaxyFiles", "DolphinWiiRun.AnEarlierGalaxyFileGetsTheCoStar",
         "DolphinWiiRun.AnEarlierGalaxyCopyGetsTheCoStar", "DolphinWiiRun.Slots56GivesAUsersGalaxyFileTheCoStar",
         "DolphinWiiRun.EveryFileIsRecorded", "DolphinWiiRun.ARunCutShortIsRecordedByTheNext",
         "DolphinWiiRun.ASwitchOffCutShortLosesNoGame", "DolphinWiiRun.AMoveKeepsTheUsersDeletions",
         "DolphinWiiRun.AGameOutOfTheTableAfterAMoveLosesItsFile",
         "DolphinWiiRun.ASwitchOffNotRecordedDeletesNothing", "DolphinWiiRun.AnUnusedCoStarCopyTakesNothing",
         "DolphinWiiLint.MetroidPrime3", "DolphinWiiLint.MetroidOtherM", "DolphinWiiLint.SuperPaperMario",
         "DolphinWiiLint.Gestures",
         "DolphinWiiLint.NunchukPlus", "DolphinWiiLint.Sluggers", "DolphinWiiLint.ThePositionRule",
         "DolphinWiiRun.AMissingProfileIsWrittenWhole", "DolphinWiiRun.AProfileTheUserSavedIsKept",
         "DolphinWiiRun.AnEarlierShippedVersionIsUpdated", "DolphinWiiRun.TheProfileFoldersAreMadeLikeConfig",
         "DolphinWiiRun.NoGameFileWithoutItsProfile", "DolphinWiiRun.AUsersOwnGameFileIsKept",
         "DolphinWiiRun.ClassicGamesUnplugTheGameCubePad", "DolphinWiiRun.TheOwnersWiiRemote1GetsTheNunchukLayout",
         "DolphinWiiRun.OneUserBindLeavesWiiRemote1Alone", "DolphinWiiRun.AChangedMotionLineIsKept",
         "DolphinWiiRun.AMissingWiimoteNewIsMadeButNotAMissingConfig", "DolphinWiiRun.ALeakedGameProfileIsPutBack",
         "DolphinWiiRun.OnlyProfilesAndGameFilesWhileDolphinRuns", "DolphinWiiRun.BothRootsAndTheCard",
         "DolphinWiiRun.AFileTheUserDeletedIsNotWrittenAgain", "DolphinWiiRun.ADeletedProfileTakesItsGameFiles",
         "DolphinWiiRun.TheSwitchRemovesAndRestoresOnlyThimsysGameFiles", "DolphinWiiRun.TheFillIsDoneOnce",
         "DolphinWiiRun.AFreshDolphinGetsEverythingAgain", "DolphinWiiRun.FilesPushedByHandAreAdopted",
         "DolphinWiiRun.TheTriggerPinStepLeavesThimsysFilesAlone", "DolphinWiiRun.ASecondRunWritesNothing",
         "DolphinWiiRun.NoDataNothingDone", "DolphinWiiRun.AFailedUpdateKeepsTheGameFiles",
         "DolphinWiiRun.AProfileFolderThatCannotBeMadeDeletesNothing", "DolphinWiiRun.AThimsyLayoutTheUserChoseIsKept",
         "DolphinWiiRun.AnEarlierFillIsUpdated", "DolphinWiiRun.TheFillMakesTheExtensionTheNunchuk",
         "DolphinWiiRun.DolphinsCopiesInId6FilesAreTakenOut", "DolphinWiiData.DropCopiedLines",
         "DolphinWiiRun.APadRenamedGetsItsProfilesUpdated",
         "DolphinWiiRun.PlayerProfilesBindTheirSlot", "DolphinWiiRun.AUsersCopyIsCompletedToFourRemotes",
         "DolphinWiiRun.Slots56RenamesTheOldPadOnce",
         "DolphinWiiRun.Slots56RenamesBeforeThePinStepSoItsTriggersMove",
         "DolphinWiiRun.ALinkedConfigIsNotedNotDone",
         "DolphinWiiRun.ControllerEnableOffKeepsTheRealPad",
         "DolphinWiiRun.ControllerEnableOffAfterTheRenameUndoesNothing",
         "DolphinWiiRun.Slots56CompletesAUsersOwnProfile", "DolphinWiiData.UserProfileCopyChangesOnlyTheDeviceLine",
         "DolphinWiiRun.ABindAddedToThimsysLayoutIsKept", "DolphinWiiRun.ALeakSavedWithTheRemotesSourceIsPutBack",
         "DolphinWiiRun.ALaunchIntoACachedDolphinIsWatched",
         "DolphinWiiRun.TheUsersOtherLinesStay",
         "DolphinWiiRun.RumbleTheUserTookOutStaysOut",
         "DolphinWiiRun.ALeakGivesTheUsersLinesBack",
         "DolphinWiiRun.BindsInASecondSectionOrAfterAByteOrderMarkAreSeen",
         "DolphinWiiData.DropCopiedLinesReadsTheFileAsDolphinDoes",
         "DolphinWiiRun.ADeletedWiimoteNewIsFilledAgain",
         "DolphinWiiRun.UnreadableRecordsBringNoDeletedFileBack",
         "DolphinWiiRun.ASwitchOffThatCannotBeRecordedWaits",
         "DolphinWiiRun.AFileDeletedBeforeTheSwitchStaysDeleted",
         "DolphinWiiRun.TheFillIsDoneOnlyOnceRecorded",
         "DolphinWiiRun.AGameOutOfTheTableLosesItsFile",
         "DolphinWiiRun.TheSwitchTakesACopyOfAnEarlierLayoutBack",
         "DolphinWiiRun.TheSwitchTakesAnEarlierCoStarCopyBack",
         "DolphinWiiData.MoveToOthersReadsTheFileAsDolphinDoes")
HEADERS = ("NanoJson.h", "NanoOwnedFiles.h", "NanoRaConfig.h", "NanoTriggerPins.h", "NanoDolphinWii.h",
           "NanoSharedFiles.h", "platform/seams/PrivatePlaces.h",
           "test/unit/nano_test_fs.h", "test/unit/nano_test_util.h")
HELPERS = ("NanoJson.cpp", "NanoOwnedFiles.cpp", "NanoRaConfig.cpp", "NanoTriggerPins.cpp", "NanoDolphinWii.cpp")
# The owner's Wii discs (their header ids, read on the Cube on 2026-12-16).
OWNER_IDS = ("RUUE01", "SF8E01", "RFEE01", "RHMEE9", "RHOE8P", "SUKE01", "SLSEXJ", "SOUE01", "RZDE01", "RMCE01",
             "R4QE01", "RMBE01", "R3OE01", "RM3E01", "RMHE08", "RKME5D", "RX9E69", "SMNE01", "RPBE01", "SOJE41",
             "R5WEA4", "R2VE01", "SNCE8P", "SPDE52", "RSTE64", "SFUE64", "RMGE01", "SB4E01", "R8PE01", "STKE08",
             "RH8E4F", "S3XE78", "SX4E01")


def shipped(rel):
    """Nano's file REL as the patch creates it, or for a GammaOS file it only changes, the lines it adds."""
    patch = util.thimsy_patch(text=True)
    text = units.nano_sources([rel], patch)[0]
    return text if text is not None else units.SdAdoptWiring.added(patch, rel)


def load_tool():
    import importlib.util
    spec = importlib.util.spec_from_file_location("wii_layouts", TOOL)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class NanoStep(util.TestCase):
    def test_dolphin_wii(self):
        """Every case of NanoDolphinWii_test.cpp (its comments have them), on the shipped data."""
        # A run writes the 84 profile files and the game files, each fsynced: minutes in a loaded VM on its
        # disk, past the runner's 300 s. The scratch folders go to tmpfs where there is one; the one test
        # that needs a disk file system (a folder made unwritable) keeps its own folder on /var/tmp.
        env = {"TMPDIR": "/dev/shm"} if os.access("/dev/shm", os.W_OK) else None
        proc = units.HostTests.build_and_run_sources(self, "dolphinwii", HEADERS, HELPERS,
                                                     "test/unit/NanoDolphinWii_test.cpp", [],
                                                     data=("test/fixtures/dolphinwii",), env_extra=env)
        for name in TESTS:
            if name in ("DolphinWiiRun.AFailedUpdateKeepsTheGameFiles",
                        "DolphinWiiRun.ASwitchOffCutShortLosesNoGame",
                        "DolphinWiiRun.ASwitchOffNotRecordedDeletesNothing") and "[  SKIPPED ] " + name + "\n" in proc.stdout:
                continue   # a file system that cannot make a folder unwritable
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_a_moved_dolphin_folder_is_followed(self):
        """Test 57 on the Cube: Dolphin's Config is itself the move's link, so every step that takes a folder
        resolves the folder too (folderThroughMoveLinks); throughMoveLinks is for files below it."""
        code = shipped("NanoHotkeys.cpp")
        for arg in ('std::string(base) + "/Config"', 'std::string(base) + "/GameSettings"', "dir"):
            self.assertEqual(code.count("= folderThroughMoveLinks(" + arg + ", isCardEmulatorFolder)"), 1, arg)
            self.assertNotIn("= throughMoveLinks(" + arg + ", isCardEmulatorFolder)", code)

    def test_built_with_nano(self):
        """Soong builds the step into Nano and its unit tests (the patch's Android.bp lines)."""
        patch = util.thimsy_patch(text=True)
        section = re.search(r"^diff --git a/%s/Android\.bp .*?(?=^diff --git )" % re.escape(NANO), patch, re.S | re.M)
        self.assertIsNotNone(section)
        added = [l for l in section.group(0).splitlines() if l.startswith("+") and "NanoDolphinWii.cpp" in l]
        self.assertEqual(len(added), 2, added)

    def test_called_from_provisioning(self):
        """Run in provisioning beside the trigger pins (whether Universal Hotkeys is on or off), with the
        running packages, both Config folders through Move Emulator Files' links, the pad's name and the
        switch; and before a Dolphin launch, without waiting on a provisioning run."""
        src = shipped("NanoHotkeys.cpp")
        self.assertIn('#include "NanoDolphinWii.h"', src)
        prov = re.search(r"\nvoid provisionWith\(const Host& host, const std::string& skipPkg\) \{\n(.*?)\n\}\n", src, re.S).group(1)
        # provision() is provisionWith the platform's Host (CU-SYNC54-4); the Android steps are gated on it.
        self.assertIn("void provision(const std::string& skipPkg) { provisionWith(platformHost(), skipPkg); }",
                      shipped("NanoHotkeysRun.cpp"))
        # In the Android steps' own block, which is there once.
        android = re.findall(r"\n    if \(host\.androidSteps\) \{\n(.*?)\n    \}\n", prov, re.S)
        self.assertEqual([("dolphinWiiLocked(runningNow());" in b) for b in android].count(True), 1, android)
        call = prov.find("dolphinWiiLocked(runningNow());")   # running looked at again (review53)
        # Before the trigger pins (padmerge56 review, Xm6): the pin step looks for "Thimsy Player 1" and
        # records itself done, so the slots56 rename of the old pad name has to be done first (the
        # engine contract is DolphinWiiRun.Slots56RenamesBeforeThePinStepSoItsTriggersMove).
        pins = prov.find("triggerPinsLocked(runningNow(), raConfig, moved);")
        self.assertGreaterEqual(call, 0)
        self.assertGreater(pins, call)
        self.assertIn("const std::set<std::string> now = host.androidSteps ? runningPackages() : runningOf(host);", prov)
        # Before the rules, whose Universal Hotkeys check is in provisionProfileRules (hkfirst53).
        self.assertLess(call, prov.find("provisionProfileRules(p, hotkeysOn, moved, raConfig, state"))
        rules = re.search(r"\nvoid provisionProfileRules\(.*?\n\}\n", src, re.S).group(0)
        self.assertIn("if (!hotkeysOn && !rule.getBool(\"always\")) continue;", rules)
        fn = re.search(r"\nvoid dolphinWiiLocked\(.*?\n\}\n", src, re.S).group(0)
        for want in ('"/storage/emulated/0/Android/data/org.dolphinemu.dolphinemu/files"',
                     '"/storage/emulated/0/dolphin-emu"', '+ "/Config", isCardEmulatorFolder)',
                     '+ "/GameSettings", isCardEmulatorFolder)',
                     "nanora::raRawPath(", "persist.gammaos.gamepad.device_name", "dolwii::kSwitchProp",
                     "nanoowned::kOwnedFile", "p.running = skip;", "dolwii::loadData(", "dolwii::run(p)"):
            self.assertIn(want, fn)
        launch = re.search(r"\nvoid dolphinWiiBeforeLaunchWith\(const Host& host, const std::string& romPath, "
                           r"const std::string& systemId\) \{\n.*?\n\}\n", src, re.S).group(0)
        self.assertIn("if (!host.androidSteps) return;", launch)
        # dolphinWiiBeforeLaunch() is it with the platform's Host (NanoHotkeysRun.cpp, CU-SYNC54).
        self.assertIn("dolphinWiiBeforeLaunchWith(platformHost(), romPath, systemId);", shipped("NanoHotkeysRun.cpp"))
        self.assertIn("raLockWithin(lock, kLaunchLockWaitMs)", launch)   # bounded (LaunchStep, test_padmerge56_fix_r6_repo)
        self.assertIn("bmap::dolphinDisc(bmap::ReaderEnv(), romPath, systemId)", launch)
        self.assertIn("dolphinWiiLocked(runningPackages(), id3);", launch)
        self.assertIn("p.launchId3 = launchId3;", fn)
        self.assertIn("void dolphinWiiBeforeLaunch(const std::string& romPath = std::string(), "
                      "const std::string& systemId = std::string());", shipped("NanoHotkeys.h"))

    def test_called_before_every_dolphin_launch(self):
        """Every launch of a Dolphin game passes the game: the game list's, the Recently Played entry's
        (both in NanoMenuXmb.cpp) and the overlay's (overlayLaunchCommand, which takes the game its
        caller recorded with setLaunchGame). Each before the launch is committed (commitLaunch, which sets
        launch_app through the launch seam on the fork), when the AOSP tree is there to see the lines
        around them."""
        patch = util.thimsy_patch(text=True)
        calls = {"NanoMenuXmb.cpp": ("nanohotkeys::dolphinWiiBeforeLaunch(fullRomPath, sys.romDir);",
                                     "nanohotkeys::dolphinWiiBeforeLaunch(re.romPath, recentSystemIndex(re) >= 0"),
                 "NanoMenuOverlay.cpp": ("if (dolphin) nanohotkeys::dolphinWiiBeforeLaunch(dolphinRom, dolphinSystem);",
                                         "const std::string dolphinRom = dolphin && game ? overlayLaunchedRomPath() : std::string();")}
        after = {"nanohotkeys::dolphinWiiBeforeLaunch(fullRomPath, sys.romDir);":
                 "commitLaunch(LaunchTuple().app(sys.launchPkg));",
                 "nanohotkeys::dolphinWiiBeforeLaunch(re.romPath, recentSystemIndex(re) >= 0":
                 "commitLaunch(LaunchTuple().app(re.launchPkg));",
                 "if (dolphin) nanohotkeys::dolphinWiiBeforeLaunch(dolphinRom, dolphinSystem);":
                 "commitLaunch(LaunchTuple().app(pkg.c_str()));"}
        for rel, wants in calls.items():
            added = shipped(rel)
            for want in wants:
                self.assertIn(want, added, rel)
            full = units.nano_sources([rel], patch)[0]
            if full is None:
                continue   # only the patch's own lines: the order is not to be seen
            for want in wants:
                if want in after:
                    at = full.find(want)
                    self.assertLess(at, full.find(after[want], at), (rel, want))
        self.assertNotIn("dolphinWiiBeforeLaunch();", shipped("NanoMenuXmb.cpp") + shipped("NanoMenuOverlay.cpp"))

    def test_the_switch(self):
        """Settings > Gamepad Settings > Buttons > Wii Layouts (on by default): a change runs the
        provisioning, which writes or removes Thimsy's game files."""
        ps3 = shipped("NanoMenuPS3Menu.cpp")
        self.assertIn('{"Wii Layouts", SettingSource::kProp, "persist.gammaos.dolphin.wii_layouts", "1", "0:Off,1:On"},',
                      ps3)
        # Guarded as every gpLeaf row with a description is (W6-caps): no row where the setting is not.
        self.assertIn('if (gpLeaf(out, "Wii Layouts", nullptr, 5))', ps3)
        self.assertIn('!strcmp(b->key, "persist.gammaos.dolphin.wii_layouts")', ps3)
        tree = shipped("NanoMenuSettingsTree.cpp")
        # Both menus, the change's handler and the step are on the one property and its default: a slip in
        # any of them leaves a switch that does nothing.
        prop = re.search(r'^inline constexpr const char\* kSwitchProp = "([^"]+)";', shipped("NanoDolphinWii.h"), re.M).group(1)
        self.assertEqual(prop, "persist.gammaos.dolphin.wii_layouts")
        self.assertRegex(tree, r'\n *b\.toggle\("gp_wii_layouts", "Wii Layouts",\n *SettingSource::kProp, "%s", "1"\);\n'
                         % re.escape(prop))
        self.assertRegex(ps3, r'\n *if \(!strcmp\(b->key, "%s"\)\)\n'
                              r' *std::thread\(\[\] \{ nanohotkeys::provision\(""\); \}\)\.detach\(\);\n' % re.escape(prop))
        self.assertRegex(shipped("NanoHotkeys.cpp"),
                         r"\n *p\.gameLayouts = property_get_bool\(dolwii::kSwitchProp, true\);\n")


class Data(util.TestCase):
    def test_tool_check(self):
        """The profiles, games.json's history and the unit tests' copy are what wii_layouts.py writes."""
        proc = util.run([sys.executable, "-I", TOOL, "--check"])
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        # The unit tests' copy in the patch is the repository's data, byte for byte.
        patch = util.thimsy_patch(text=True)
        tool = load_tool()
        games = json.loads(util.slurp(os.path.join(DATA, "games.json"), text=True))
        fx = units.nano_sources(["test/fixtures/dolphinwii/games.json"], patch)[0]
        self.assertEqual(json.loads(fx), games)
        for name, (stem, _, _) in tool.PROFILES.items():
            text = units.nano_sources(["test/fixtures/dolphinwii/profiles/%s.ini" % stem], patch)[0]
            self.assertEqual(text, util.slurp(os.path.join(DATA, "profiles", stem + ".ini"), text=True), name)

    def test_every_owner_game_is_in_the_table(self):
        games = json.loads(util.slurp(os.path.join(DATA, "games.json"), text=True))["games"]
        ids = {g["id3"] for g in games}
        for id6 in OWNER_IDS:
            self.assertIn(id6[:3], ids, id6)
        self.assertEqual(len(games), 150)   # the owner's 33 and 117 multiplayer games (2026-12-23)

    def test_actions_lint(self):
        """wiibmap53: every game has its in-game actions for Nano's Button Map, each on a control the game's
        profile binds (with its extension and the way the remote is held), 1-3 words of at most 24
        characters, no control twice, basis reason / known / estimate (action_problems); and a few that
        are concrete cases of the design."""
        tool = load_tool()
        games = json.loads(util.slurp(os.path.join(DATA, "games.json"), text=True))
        self.assertEqual(tool.action_problems(games), [])
        by = {g["id3"]: {a["control"]: a for a in g["actions"]} for g in games["games"]}
        for g in games["games"]:
            self.assertTrue(g["actions"], g["id3"])
        self.assertEqual(by["RMG"]["Shake"]["action"], "Spin")
        self.assertEqual(by["RMG"]["Options/Upright Wiimote"]["action"], "Tilt mode")
        self.assertEqual(by["RMB"]["Swing/Forward"]["action"], "Swing, pitch, throw")
        self.assertEqual(by["RMB"]["Swing/Backward"]["action"], "Charge")
        self.assertEqual(by["SOU"]["Swing/Forward"]["action"], "Thrust")
        self.assertEqual(by["RZD"]["D-Pad/Up"]["action"], "Midna")
        self.assertEqual(by["RZD"]["D-Pad"]["action"], "Items")
        # The lint catches an unbound control, a long action and a bad basis.
        bad = {"games": [{"id3": "XXX", "profile": "Thimsy Classic", "actions": [
            {"control": "Shake", "action": "Spin", "basis": "known"},
            {"control": "Classic/Buttons/A", "action": "one two three four", "basis": "known"},
            {"control": "Classic/Buttons/B", "action": "Jump", "basis": "guess"},
            {"control": "Classic/Buttons/B", "action": "Jump", "basis": "known"}]}]}
        problems = tool.action_problems(bad)
        self.assertTrue(any("Shake: not bound" in p for p in problems), problems)
        self.assertTrue(any("1-3 words" in p for p in problems), problems)
        self.assertTrue(any("basis" in p for p in problems), problems)
        self.assertTrue(any("named twice" in p for p in problems), problems)

    def test_profile_lint(self):
        """The shipped profiles have nothing a player would find dead or the wrong way round
        (profile_problems, run by --check and so by the image build too), and it sees each such mistake:
        among them Metroid Prime 3 without its missile and Super Paper Mario without a pointer, both
        shipped once."""
        tool = load_tool()
        good = {n: p[1] for n, p in tool.PROFILES.items()}
        self.assertEqual(tool.profile_problems(good), [])
        for name, key, value, want in (
                ("Thimsy Gestures", "Buttons/A", "True", "names no button"),
                ("Thimsy Gestures", "Buttons/A", None, "Buttons/A is not bound"),
                ("Thimsy Metroid Prime 3", "D-Pad/Down", None, "D-Pad/Down is not bound"),
                ("Thimsy Gestures", "IR/Dead Zone", "`Button A`", "not a value"),
                ("Thimsy Nunchuk", "Extension", "Nunchuck", "Extension = Nunchuck"),
                ("Thimsy Nunchuk", "Extension", "None", "the extension is None"),
                ("Thimsy Nunchuk", "Nunchuk/Stick/Up", "`Axis 1+`", "points another way"),
                ("Thimsy Skyward Sword", "Swing/Left", "`Axis 14-` & !`Button R1`", "points another way")):
            lines = [(k, value if k == key else v) for k, v in good[name] if k != key or value is not None]
            problems = tool.profile_problems({name: lines})
            self.assertTrue(any(want in p for p in problems), (name, key, value, problems))
        r8p = {"games": [{"id3": "R8P", "profile": "Thimsy Sideways", "actions": [
            {"control": "IR", "action": "Tippi", "basis": "reason"}]}]}
        self.assertTrue(any("never on the screen" in p for p in tool.action_problems(r8p)))

    def test_others_are_the_co_stars(self):
        """"others" (players 2-4 on a layout of their own) names a shipped profile, and the game's file
        names it for players 2-4 only; the earlier file, everyone on player 1's, stays in the history."""
        tool = load_tool()
        games = json.loads(util.slurp(os.path.join(DATA, "games.json"), text=True))
        with_others = {g["id3"]: g["others"] for g in games["games"] if "others" in g}
        self.assertEqual(with_others, {"RMG": "Thimsy Co-Star", "SB4": "Thimsy Co-Star"})
        rmg = [g for g in games["games"] if g["id3"] == "RMG"][0]
        text = tool.game_text(rmg)
        self.assertIn("WiimoteProfile1 = Thimsy Mario Galaxy\nWiimoteProfile2 = Thimsy Co-Star P2\n", text)
        before = tool.game_text({k: v for k, v in rmg.items() if k != "others"})
        self.assertIn("WiimoteProfile2 = Thimsy Mario Galaxy P2\n", before)
        shipped_hashes = {e["sha256"] for e in games["history"] if e["name"] == "GameSettings/RMG.ini"}
        self.assertLessEqual({tool.sha(text), tool.sha(before)}, shipped_hashes)

    def test_history_keeps_every_version(self):
        """A shipped hash is never dropped (Nano updates only what has a shipped hash)."""
        games = json.loads(util.slurp(os.path.join(DATA, "games.json"), text=True))
        names = {(e["name"], e["version"]) for e in games["history"]}
        self.assertEqual(len(names), len(games["history"]))
        # A version lost in a merge: its file on a device would count as the player's own and never be
        # updated again. The tool only ever adds, so the number changes with each new text, upwards.
        self.assertEqual(len(names), 242)
        for name in {n for n, _ in names}:
            mine = sorted(v for n, v in names if n == name)
            self.assertEqual(mine, list(range(1, len(mine) + 1)), name)
        tool = load_tool()
        for name, text in tool.files_of(games).items():
            self.assertIn(tool.sha(text), {e["sha256"] for e in games["history"] if e["name"] == name}, name)

    def test_profiles_are_lf_without_bom(self):
        for f in sorted(os.listdir(os.path.join(DATA, "profiles"))):
            raw = util.slurp(os.path.join(DATA, "profiles", f))
            self.assertFalse(raw.startswith(b"\xef\xbb\xbf"), f)
            self.assertNotIn(b"\r", raw, f)
            self.assertTrue(raw.startswith(b"# Thimsy profile v1\n[Profile]\nDevice = Android/1/@PAD@\n"), f)

    def test_apply_files(self):
        """The files for the owner's Cube (design 4.3): 84 profiles (21 layouts x players 1-4) and 116 game files, each with its path
        on the card, the pad's name filled in."""
        out = self.path("apply")
        proc = util.run([sys.executable, "-I", TOOL, "--apply", out, "1234-ABCD"])
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        lines = util.slurp(os.path.join(out, "manifest.txt"), text=True).splitlines()
        self.assertEqual(len(lines), 200)
        local, dev = lines[0].split("\t")
        self.assertEqual(dev, "/storage/1234-ABCD/emulator_config/dolphin/Config/Profiles/Wiimote/Thimsy Nunchuk.ini")
        # Player 1's profile names the slot device by default (the
        # pre-slots "Xbox Wireless Controller" no longer exists), and
        # player 2's its own.
        self.assertIn("Device = Android/1/Thimsy Player 1\n", util.slurp(os.path.join(out, local), text=True))
        p2 = [l.split("\t")[0] for l in lines if l.startswith("Profiles/Wiimote/Thimsy Nunchuk P2.ini")][0]
        self.assertIn("Device = Android/2/Thimsy Player 2\n", util.slurp(os.path.join(out, p2), text=True))
        self.assertNotIn("Xbox Wireless Controller", util.slurp(os.path.join(out, local), text=True))
        games = [l for l in lines if "/GameSettings/" in l]
        self.assertEqual(len(games), 116)
        for id3 in ("RUU", "RHM", "RHO", "R4Q"):
            self.assertFalse(any("/%s.ini" % id3 in l for l in games), id3)
        rmc = [l.split("\t")[0] for l in games if l.endswith("/GameSettings/RMC.ini")][0]
        self.assertTrue(util.slurp(os.path.join(out, rmc), text=True).endswith(
            "[Core]\nSIDevice0 = 0\nSIDevice1 = 0\nSIDevice2 = 0\nSIDevice3 = 0\n"))

    def test_apply_fills_the_owners_wii_remote_1(self):
        """--wiimote: the owner's WiimoteNew.ini (2026-12-16, in the unit tests' fixtures) written back as
        Nano's step fills it (NanoDolphinWii_test TheOwnersWiiRemote1GetsTheNunchukLayout): the motion
        lines gone, the pad's name, extension and rumble kept, the Nunchuk body added, the rest as it was."""
        patch = util.thimsy_patch(text=True)
        owner = units.nano_sources(["test/fixtures/dolphinwii/owner/WiimoteNew.ini"], patch)[0]
        src = self.write("WiimoteNew.ini", owner)
        out = self.path("apply")
        proc = util.run([sys.executable, "-I", TOOL, "--apply", out, "1234-ABCD", "--wiimote", src])
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        tool = load_tool()
        want = ("[Wiimote1]\nDevice = Android/1/Xbox Wireless Controller\nExtension = Nunchuk\n"
                "Rumble/Motor = `Android/0/Device Sensors:Motor 0`\n")
        want += "".join("%s = %s\n" % kv for kv in tool.PROFILES["Thimsy Nunchuk"][1]
                        if kv[0] not in ("Device", "Extension", "Rumble/Motor"))
        want += owner[owner.index("[Wiimote2]"):]
        self.assertEqual(util.slurp(os.path.join(out, "WiimoteNew.ini"), text=True), want)
        lines = util.slurp(os.path.join(out, "manifest.txt"), text=True).splitlines()
        self.assertEqual(lines[-1], "WiimoteNew.ini\t/storage/1234-ABCD/emulator_config/dolphin/Config/WiimoteNew.ini")
        # An unbound Wii Remote 1 on another extension, held sideways: the Nunchuk, upright, in place.
        other = tool.fill_wiimote1(owner.replace("Extension = Nunchuk", "Extension = None\nOptions/Sideways Wiimote = True"))
        self.assertIn("\nExtension = Nunchuk\n", other)
        self.assertNotIn("Extension = None", other)
        self.assertNotIn("Options/Sideways Wiimote", other)
        # With no Device line of its own, Wii Remote 1 is filled on
        # player 1's slot device by default.
        nodev = tool.fill_wiimote1(owner.replace("Device = Android/1/Xbox Wireless Controller\n", "", 1))
        self.assertIn("Device = Android/1/Thimsy Player 1\n", nodev)
        # A Wii Remote 1 with a bind of the user's is refused.
        bound = owner.replace("Extension = Nunchuk", "Buttons/A = `Button B`\nExtension = Nunchuk")
        self.assertIsNone(tool.fill_wiimote1(bound))
        # So is one whose bind a file edited by hand hides from a plain look (NanoDolphinWii_test
        # BindsInASecondSectionOrAfterAByteOrderMarkAreSeen): the layout would be put over it.
        for name, text in (("byte order mark", "\ufeff" + bound),
                           ("letter case", bound.replace("[Wiimote1]", "[wiimote1]").replace("Buttons/A", "buttons/a")),
                           ("second section", owner + "[Wiimote1]\nButtons/A = `Button B`\n")):
            self.assertIsNone(tool.fill_wiimote1(text), name)

    def test_apply_refuses_before_it_writes(self):
        """--wiimote with a Wii Remote 1 the player has bound: the folder of an earlier run stays whole, its
        files and its manifest, and a new one is not begun."""
        src = self.write("WiimoteNew.ini", "[Wiimote1]\nButtons/A = `Button B`\n")
        old = self.write("earlier/manifest.txt", "the earlier run's\n")
        for out in (os.path.dirname(old), self.path("new")):
            proc = util.run([sys.executable, "-I", TOOL, "--apply", out, "1234-ABCD", "--wiimote", src])
            self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
            self.assertIn("nothing written", proc.stderr)
        self.assertEqual(os.listdir(os.path.dirname(old)), ["manifest.txt"])
        self.assertEqual(util.slurp(old, text=True), "the earlier run's\n")
        self.assertFalse(os.path.exists(self.path("new")))

    def test_a_misspelled_removal_is_refused(self):
        """A layout made from another one by taking a control out: a misspelled name stops the tool, or the
        control would stay bound with every check passing."""
        tool = load_tool()
        self.assertNotIn("Shake/X", dict(tool.variant(tool.NUNCHUK, remove=["Shake/X"])))
        with self.assertRaises(AssertionError):
            tool.variant(tool.NUNCHUK, remove=["Shake/x"])


class Image(util.TestCase):
    # The mod's root commands, done as the user: install without its owner and mode, the labels logged. In
    # sudo itself, as Git's bash on Windows finds its own install before one on PATH.
    SHIMS = {
        "sudo": """#!/bin/sh
cmd=$1
shift
case "$cmd" in
  setfattr)
    [ "$1 $2 $3" = "-n security.selinux -v" ] || exit 1
    echo "$4 $5" >>"$SHIM_LOG" ;;
  install)
    dir=
    while :; do
      case "$1" in
        -d) dir=1; shift ;;
        -m|-o|-g) shift 2 ;;
        *) break ;;
      esac
    done
    if [ -n "$dir" ]; then mkdir -p "$@"; else cp "$1" "$2"; fi ;;
  *) echo "sudo $cmd: not expected" >&2; exit 1 ;;
esac
""",
        "python3": '#!/bin/sh\nexec "$THIMSY_TEST_PYTHON" "$@"\n',
    }

    def install(self, system):
        """Runs the mod on self.tmp/SYSTEM; returns the labels it set, {path: label}."""
        for name, text in self.SHIMS.items():
            self.write("shims/" + name, text.encode(), 0o755)
        # Relative, as Git's bash on Windows and Python write a full path differently.
        proc = util.run([BASH, os.path.join(util.MODS, "56-dolphin-wii.sh").replace(os.sep, "/"), system, "cache"],
                        cwd=self.tmp, path_prepend=[self.path("shims")],
                        env={"SHIM_LOG": "labels", "THIMSY_TEST_PYTHON": sys.executable.replace(os.sep, "/")})
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        if not os.path.exists(self.path("labels")):
            return {}
        return {path: label for label, path in
                (line.split(" ", 1) for line in util.slurp(self.path("labels"), text=True).splitlines())}

    @needs_bash
    def test_mod_installs_the_data(self):
        """56-dolphin-wii.sh, run: games.json and every profile it lists are in /system/etc/nano_dolphin_wii,
        where Nano reads them, labelled. One file missing and Nano's loadData refuses the whole table, so
        no Wii game would have a layout."""
        data_dir = re.search(r'^inline constexpr const char\* kDataDir = "/system/([^"]+)";',
                             shipped("NanoDolphinWii.h"), re.M).group(1)
        self.write("system/etc/gammaos/apps.list", "")   # what a GammaOS Nano base has
        labels = self.install("system")
        games = json.loads(util.slurp(os.path.join(DATA, "games.json"), text=True))
        for rel in ["games.json"] + [p["file"] for p in games["profiles"]]:
            self.assertEqual(util.slurp(self.path("system", data_dir, rel)), util.slurp(os.path.join(DATA, rel)), rel)
            self.assertEqual(labels.get("system/%s/%s" % (data_dir, rel)), "u:object_r:system_file:s0", rel)
        for folder in (data_dir, data_dir + "/profiles"):
            self.assertEqual(labels.get("system/" + folder), "u:object_r:system_file:s0", folder)

    @needs_bash
    def test_a_base_without_nano_gets_nothing(self):
        self.write("system/etc/hosts", "")
        self.assertEqual(self.install("system"), {})
        self.assertEqual(os.listdir(self.path("system", "etc")), ["hosts"])


class Drawings(util.TestCase):
    """tools/controller-art/wii_drawings.py: the Wii Remote upright and sideways and the Classic
    Controller, in the patch exactly as the generator writes them, each anchor's shape in its SVG, the
    two tones only."""

    @classmethod
    def setUpClass(cls):
        import importlib.util
        spec = importlib.util.spec_from_file_location(
            "wii_drawings", os.path.join(util.ROOT, "tools", "controller-art", "wii_drawings.py"))
        cls.tool = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(cls.tool)
        cls.patch = util.thimsy_patch(text=True)
        cls.catalog_text = units.nano_sources(["ps3xmb/controllers/controllers.json"], cls.patch)[0]
        cls.catalog = json.loads(cls.catalog_text)

    def test_patch_has_the_drawings_as_written(self):
        import shutil
        import tempfile
        work = tempfile.mkdtemp(prefix="thimsy-wii-art-")
        try:
            ctl = os.path.join(work, "ps3xmb", "controllers")
            os.makedirs(os.path.join(ctl, "svg"))
            with open(os.path.join(ctl, "controllers.json"), "w", encoding="utf-8", newline="") as f:
                f.write(self.catalog_text)
            for d in self.tool.drawings():
                svg = units.nano_sources(["ps3xmb/controllers/svg/%s.svg" % d.id], self.patch)[0]
                self.assertIsNotNone(svg, d.id)
                with open(os.path.join(ctl, "svg", d.id + ".svg"), "w", encoding="utf-8", newline="") as f:
                    f.write(svg)
            self.assertEqual([], self.tool.write(work, check=True))
        finally:
            shutil.rmtree(work, ignore_errors=True)

    def test_anchors_and_tones(self):
        self.assertEqual(["wii_remote", "wii_sideways", "wii_classic"], [d.id for d in self.tool.drawings()])
        want = {"wii_remote": {"btn-a", "btn-b", "btn-1", "btn-2", "btn-minus", "btn-plus", "btn-home", "dpad",
                               "dpad-up", "dpad-down", "dpad-left", "dpad-right"},
                "wii_classic": {"btn-a", "btn-b", "btn-x", "btn-y", "btn-zl", "btn-zr", "btn-l", "btn-r", "btn-minus",
                                "btn-plus", "btn-home", "dpad", "dpad-up", "dpad-down", "dpad-left", "dpad-right",
                                "stick-l", "stick-r"}}
        want["wii_sideways"] = want["wii_remote"]
        for d in self.tool.drawings():
            svg = d.svg()
            self.assertEqual({"#EDEDED", "#2E2E2E"}, set(re.findall(r"#[0-9A-Fa-f]{6}", svg)), d.id)
            self.assertIn('id="body"', svg)
            entry = self.catalog["drawings"][d.id]
            self.assertEqual(want[d.id], {a["id"] for a in entry["anchors"]}, d.id)
            for a in entry["anchors"]:
                self.assertIn('id="%s"' % a["id"], svg, (d.id, a["id"]))
                lx, ly = a["label"]
                body, side = entry["body"], a["side"]
                self.assertTrue((side == "w" and lx < body[0]) or (side == "e" and lx > body[2])
                                or (side == "n" and ly < body[1]) or (side == "s" and ly > body[3]), (d.id, a))
            lb = entry["labelBounds"]
            self.assertAlmostEqual((lb[2] - lb[0]) / (lb[3] - lb[1]), entry["aspectWithLabels"], places=3)
        # Held sideways, the D-pad's Up is the arrow pointing up as it is held, and 1 and 2 are on the right.
        side = {a["id"]: a for a in self.catalog["drawings"]["wii_sideways"]["anchors"]}
        self.assertLess(side["dpad-up"]["y"], side["dpad"]["y"])
        self.assertLess(side["btn-1"]["x"], side["btn-2"]["x"])
        self.assertGreater(side["btn-1"]["x"], side["btn-home"]["x"])
        self.assertGreater(side["btn-home"]["x"], side["dpad"]["x"])
        # The Wii keeps its Nunchuk drawing; the reader picks the others (no "alt").
        self.assertEqual({"name": "Wii", "drawing": "wii"}, self.catalog["systems"]["wii"])

    def test_attribution(self):
        self.assertIn("tools/controller-art/wii_drawings.py", util.slurp(os.path.join(util.ROOT, "ATTRIBUTION.md"), text=True))
