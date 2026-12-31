"""Item romseed49: each emulator's own ROM folder setting seeded from the system folders Nano knows.

When ES-DE's ROM folder changes, a ROMs folder or the ES-DE card's systems are imported, an emulator that plays
a system gets that system's folder in its own list (ARMSX2's romsDirs, Dolphin's ISOPath, RetroArch's file
browser folder, Azahar's game folder, WatermelonDS's and SeedlessDS's folder sets), so opening it directly lists
the games. The engine and the writers are host-tested in test_nano_units (test_romseed); these are the pins that
the triggers, the grant list, the file paths, the backup rule and the docs stay as designed.
"""
import os
import re

from tests import util
from tests.unit import test_nano_units as units
from tests.unit import test_screen_arrangement as arrangement

NANO = units.NANO
GAMMAOS = "frameworks/base/services/core/java/com/android/server/gammaos"


def shipped(case, *names):
    patch = util.thimsy_patch(text=True)
    return units.sources_or_skip(case, list(names), patch)


def function_body(text, signature):
    """The text from `signature` to the function's closing brace at column 0."""
    start = text.index(signature)
    end = text.index("\n}\n", start)
    return text[start:end]


class RomSeedTriggers(util.TestCase):
    def test_every_entry_point_follows(self):
        """ES-DE's ROM folder changing, a bulk import applied (also one that found nothing new), the card's
        systems imported and scanned, the home starting, a game closing and a systems save all run the
        follower; the follower stops at once when nothing it follows changed (its key)."""
        store, xmb, menu = shipped(self, "NanoEsdeStore.cpp", "NanoMenuXmb.cpp", "NanoMenu.cpp")
        self.assertIn("romSeedFollow();", function_body(store, "void NanoMenu::esdeStoreApplySettings() {"))
        tick = function_body(store, "void NanoMenu::esdeStoreTick() {")
        after_scan = tick[tick.index("mEsdeReloadAfterScan = false;"):]
        self.assertIn("romSeedFollow();", after_scan[:after_scan.index("return;")])
        auto_add = function_body(xmb, "void NanoMenu::gsAutoAddTick() {")
        self.assertRegex(auto_add, r"buildPs3Cats\(\);\n(?:    //[^\n]*\n)*    romSeedFollow\(\);\n\n    if \(mBulkAddQuiet && added == 0")
        self.assertIn("    hakuxFoldersFollow();\n    romSeedFollow();\n    esdeStoreSaveSystems();",
                      function_body(xmb, "bool NanoMenu::saveSystemsConfig(bool quiet) {"))
        self.assertIn("\n    hakuxFoldersFollow();\n    romSeedFollow();\n", menu)   # the home's start
        # At the overlay's return to the home (malisx2up53 added its own follower beside them).
        self.assertIn("            if (mOverlayMode && sAlPrev && !sAlVal) {\n                hakuxFoldersFollow();\n"
                      "                romSeedFollow();\n", menu)

    def test_only_those_places_and_never_per_frame(self):
        names = ["NanoEsdeStore.cpp", "NanoMenuXmb.cpp", "NanoMenu.cpp", "NanoMenuRomSeed.cpp",
                 "NanoMenuSetupWizard.cpp"]
        texts = dict(zip(names, shipped(self, *names)))
        calls = {n: t.count("romSeedFollow(") for n, t in texts.items()}
        self.assertEqual({"NanoEsdeStore.cpp": 2, "NanoMenuXmb.cpp": 2, "NanoMenu.cpp": 4, "NanoMenuRomSeed.cpp": 1,
                          "NanoMenuSetupWizard.cpp": 2}, calls)
        # Nor from any other file: a call from a drawing one would run per frame.
        if os.path.isdir(units.NANO_FILES):
            callers = set()
            for folder, _, files in os.walk(units.NANO_FILES):
                for name in files:
                    if name.endswith(".cpp") and "romSeedFollow(" in util.slurp(os.path.join(folder, name), text=True):
                        callers.add(os.path.relpath(os.path.join(folder, name), units.NANO_FILES).replace(os.sep, "/"))
            self.assertEqual(set(names), callers)
        # The work runs on a worker thread and a repeat is stopped by the key before one starts.
        glue = texts["NanoMenuRomSeed.cpp"]
        body = function_body(glue, "void NanoMenu::romSeedFollow() {")
        # The same key returns before any work, unless a settings file the last run waited for is there now.
        self.assertLess(body.index("if (req.key == sDoneKey) {\n                if (sAwait.empty()) return;"),
                        body.index("std::thread("))
        self.assertLess(body.index("if (!awaitedSettingsArrived(await)) return;"), body.index("std::thread("))
        self.assertIn("nanoThreadNormalPriority();", body)
        self.assertIn("readyForSeeding()", body)
        # Nor is a request built again that waits for the worker already.
        self.assertLess(body.index("} else if (sPending && sNext.key == req.key) {"),
                        body.index("for (size_t i : which) req.systems.push_back(mXmbSystems[i]);"))

    def test_a_folder_the_scan_found_games_in_is_seeded_at_once(self):
        """PR 160 (comment 8007765178): a system's folder copied in over USB while the home is open was given to
        its emulator only after the next closed game, so the emulator opened from the home did not list it. Not
        at a system's first scan (the home's start seeds then). listmove::gained: NanoListMove_test.cpp."""
        (menu,) = shipped(self, "NanoMenu.cpp")
        gained = menu.index("(wasScanned && listmove::gained(sys.activePaths, res.activePaths));")
        self.assertLess(gained, menu.index("sys.activePaths = std::move(res.activePaths);"))
        # After the scan's lock is let go: the block that ends the scan and the lock's own are closed before it.
        done = menu.index("mXmbRomScanDone = true;", gained)
        self.assertLess(menu.index("\n                    }\n                }\n", done),
                        menu.index("if (newGameFolder) romSeedFollow();", done))

    def test_emulators_installed_by_the_first_setup_are_seeded_when_it_ends(self):
        """PR 160 (comment 8036315087): setup installs the emulators after the home's start looked for them, and
        nothing looked again before the first closed game or app: SeedlessDS and YabaSanshiro 2, whose settings
        Nano makes, listed no games the first time they were opened."""
        (wizard,) = shipped(self, "NanoMenuSetupWizard.cpp")
        body = function_body(wizard, "void NanoMenu::finishSetupWizard() {")
        self.assertLess(body.index("mSetupWizardActive = false;"), body.index("    hakuxFoldersFollow();\n    romSeedFollow();\n"))

    def test_the_last_setup_page_seeds_only_after_the_moves_and_what_they_changed_is_scanned_again(self):
        """CU-SETUP-WORK-1: on a platform that scans under the wizard, the emulators get their folders on the last
        page, where nothing moves their files any more; the moves' page and the wizard's end drop an old scan."""
        (wizard,) = shipped(self, "NanoMenuSetupWizard.cpp")
        step = function_body(wizard, "void NanoMenu::updateSetupTransition() {")
        self.assertIn("if (mSetupStep == SETUP_FINISH && setupMayScan()) romSeedFollow();", step)
        self.assertLess(step.index("mSetupStep == SETUP_SDMOVE"), step.index("if (mSetupScan.begun()) setupScanDrop();"))
        self.assertLess(step.index("if (mSetupScan.begun()) setupScanDrop();"), step.index("mSetupStep == SETUP_BIOS)"))
        # A card taken out and put back leaves the same mounts: seen while it is out, before the next scan is asked for.
        (menu,) = shipped(self, "NanoMenu.cpp")
        self.assertLess(menu.index("mSetupScan.begun() && mSetupScan.remounted(readSelfMounts())) setupScanDrop();"),
                        menu.index("mSetupScan.start(setupScanPlaces());"))
        end = function_body(wizard, "void NanoMenu::finishSetupWizard() {")
        self.assertLess(end.index("if (mSetupScan.stale(setupScanPlaces())) setupScanDrop();"),
                        end.index("forceRescanAllSystems();\n"))

    def test_an_emulator_installed_with_the_home_in_front_is_seeded(self):
        """The same for one a store installs in the background after the user went back to the home. Not at the
        app list's first load, during setup, or with a game or app open (closing it runs the follower). At any
        change: an app removed and installed again in the store is in the list before and after."""
        (menu,) = shipped(self, "NanoMenu.cpp")
        start = menu.index("apps_generation bumped, refreshing Applications")
        handler = menu[start:menu.index("// GammaOS: Late-display re-probe.", start)]
        self.assertIn("if (!prevPkgs.empty() && !mSetupWizardActive\n"
                      "                                && !property_get_bool(\"sys.gammaos.nano.app_launched\", false)) {\n"
                      "                            hakuxFoldersFollow();\n"
                      "                            romSeedFollow();\n", handler)

    def test_an_emulator_installed_again_is_not_taken_for_done(self):
        """hakuX, or YabaSanshiro 2 (no grants), removed and installed again with no run between: systems and mounts
        are as at the last finished run, so its key stopped the new one and the emulator had no folders until a
        restart. The count of app changes is in both keys, before they are compared."""
        for name, signature, compared in (
                ("NanoMenuHakux.cpp", "void NanoMenu::hakuxFoldersFollow() {", "if (!sLast.covers(req.key, settingsNow())"),
                ("NanoMenuRomSeed.cpp", "void NanoMenu::romSeedFollow() {", "if (req.key == sDoneKey")):
            (text,) = shipped(self, name)
            body = function_body(text, signature)
            self.assertLess(
                body.index('req.key += "\\n" + std::to_string(property_get_int32("sys.gammaos.nano.apps_generation", 0));'),
                body.index(compared), name)

    def test_hakux_with_its_data_cleared_is_not_taken_for_done(self):
        """hakuX's data cleared in Android's settings: its settings and grants are gone with nothing else changed, so it
        asked for a games folder until a restart. What a finished run left in the settings is looked at
        (nanohakux::LastRun, NanoHakuxSetup_test.cpp), before each run and as the run left it, on the worker."""
        (text,) = shipped(self, "NanoMenuHakux.cpp")
        body = function_body(text, "void NanoMenu::hakuxFoldersFollow() {")
        looked = body.index("if (!sLast.covers(req.key, settingsNow()) && readyForFolders()) {")
        self.assertLess(body.index("std::thread("), looked)
        self.assertLess(body.index("nanohakux::sync(env, settings);"), body.index("sLast.finished(req.key, settingsNow());"))
        self.assertEqual(2, body.count("sLast."))


class RomSeedGlue(util.TestCase):
    def test_what_the_device_does(self):
        (glue,) = shipped(self, "NanoMenuRomSeed.cpp")
        # Only an emulator that is not running; read and written the way each file is kept.
        self.assertIn("nanohakux::packageRunning(pkg)", glue)
        self.assertIn("shared ? sdReadFile(p, out) : sdReadPrefs(p, out)", glue)
        self.assertIn("sdWriteAppFile(p, updated)", glue)
        self.assertIn("nanora::raEditFile(target,", glue)
        # review51: Dolphin's Config linked to the card by Keep Emulator Files on microSD is followed, only
        # to a card's emulator_config.
        self.assertIn("const std::string r = nanora::raRawPath(real);", glue)   # /storage/<card> links too
        self.assertIn('if (r.compare(0, 14, "/mnt/media_rw/") != 0 || !nanobios::isCardMoveFolder(r))', glue)
        self.assertIn("nanora::RaConfigLock lock;", glue)
        self.assertIn("sdUriGrant(pkg.c_str(), f.volume, f.rel)", glue)
        # The edit goes in only while the file is still as read.
        self.assertIn("if (*t != original) return false;", glue)
        self.assertIn("cur == original", glue)
        # The copy of the original is kept once, in Nano Backup, never over an earlier one.
        self.assertIn('std::string(appdef::kBackupRoot) + "/emulator-seed/" + pkg', glue)
        self.assertIn("sdadopt::keepName(", glue)
        self.assertIn("atomicfile::writeFile(name, text, 0644, atomicfile::Sync::Folder)", glue)
        # The records are added to only when read whole, and replaced whole.
        self.assertIn("ok = ok && atomicfile::writeFile(file, all + lines, 0644, atomicfile::Sync::Folder);", glue)
        # One that is there and cannot be read holds the run back (the folders the user removed would come back).
        self.assertIn("if (readyForSeeding() && recordsReadable()) {", glue)
        self.assertIn("for (const char* file : {kOfferedFile, kMadeFile})\n        if (!readRecord(file, &all)) {",
                      function_body(glue, "bool recordsReadable() {"))
        # RetroArch's own config, as launches pass it, as root reaches it: the platform's Launcher
        # files (C2), which on the firmware are raRawPath of raLaunchConfigNow, as read here before.
        self.assertIn("nanoplat::get().launcher->retroarchFiles()", glue)
        self.assertIn("if (!f.ready || f.defaultConfig.empty()) return std::string();", glue)
        firmware, = shipped(self, "platform/firmware/Launcher.cpp")
        self.assertIn("f.launchConfig = nanora::raLaunchConfigNow(raDir, nullptr);", firmware)
        self.assertIn("f.raw = [](const std::string& p) { return nanora::raRawPath(p); };", firmware)
        # A record outside the emulator's files, so a folder the user removed is not added back.
        self.assertIn("env.offered = offeredOf;", glue)
        self.assertIn("env.noteOffered = noteOffered;", glue)
        self.assertIn('"/data/system/nano_romseed_offered.txt"', glue)
        # ES-DE's ROM folder's system folders count, not only the scan locations.
        self.assertIn("romSeedCandidates(s, req.romsRoot)", glue)
        # No settings file is ever created here.
        self.assertNotIn("O_TRUNC", glue)

    def test_readiness_is_the_platforms(self):
        """Review fix for #53: what the seeding waits for after a cold boot is the EmulatorPaths seam's
        romSeedReady. The shared glue names none of Android's storage or bridge keys (nothing on Linux
        writes them, so the seeding never ran there); the firmware's file holds the test the glue made
        before, unchanged; Linux's asks for its own first frame and settled drive list."""
        glue, firmware, linux, host, seam = shipped(
            self, "NanoMenuRomSeed.cpp", "platform/firmware/EmulatorPaths.cpp", "platform/linux/EmulatorPaths.cpp",
            "platform/host/EmulatorPaths.cpp", "platform/seams/EmulatorPaths.h")
        ready = function_body(glue, "bool readyForSeeding() {")
        self.assertIn("if (nanoseam::romSeedReady()) return true;", ready)
        self.assertIn("for (int i = 0; i < 120; i++) {", ready)   # the wait itself is shared, as before
        self.assertIn("sleep(1);", ready)
        for android_only in ("isPrimaryStorageReady", "nanoNetBridgeUp", "drivesServed", "sys.boot_completed",
                             "ext_storage_ready"):
            self.assertNotIn(android_only, glue)
        # The glue has these two for other things: the mounts in the key, and the link of Dolphin's Config.
        for elsewhere in ("/mnt/media_rw", "readSelfMounts"):
            self.assertNotIn(elsewhere, ready)
            self.assertEqual(1, glue.count(elsewhere), elsewhere)
        self.assertIn("bool romSeedReady();", seam)
        self.assertIn(
            'bool romSeedReady() {\n'
            '    return property_get_bool("sys.boot_completed", false) && android::isPrimaryStorageReady()\n'
            '            && android::nanosys::drivesServed("/mnt/media_rw", android::readSelfMounts())'
            ' && android::nanoNetBridgeUp();\n}', firmware)
        body = function_body(linux, "bool romSeedReady() {")
        self.assertIn('property_get_bool("sys.boot_completed", false)', body)
        self.assertIn("nanolinux::drivesSettled(*volumes)", body)
        for android_only in ("isPrimaryStorageReady", "nanoNetBridgeUp", "media_rw", "ext_storage_ready"):
            self.assertNotIn(android_only, body)
        self.assertIn("bool romSeedReady() { return false; }", host)

    def test_a_fresh_install_gets_its_folders_and_the_run_is_looked_at_again(self):
        """romlib52: ARMSX2 (and Dolphin, Azahar, Joey64) had no ROM folder on a fresh install, because the
        plan lists only folders that exist and a fresh install has none (the ROMs/ps2 folder comes with the first
        game). Now an installed emulator of its own gets its system's folder made (not a RetroArch core, not a
        folder the user chose, not one Nano offered before), and a run that found a settings file missing
        (the emulator's setup is still running, or it has not started once) is looked at again every 30 s."""
        (glue,) = shipped(self, "NanoMenuRomSeed.cpp")
        self.assertIn("s.isStandalone() && s.scanSources.empty() && !dirOff && !s.romDir.empty()", glue)
        # review52: nor a default folder the user removed from the system (Nano no longer scans it).
        self.assertIn("for (const auto& d : s.disabledDefaultFolders) if (d == lowDir) dirOff = true;", glue)
        self.assertIn("!nanoscummvm::listsGames(s.romDir, s.launchPkg) && nanoseam::romSeedInstalled(sf.pkg)", glue)
        # review52 round 2: not a folder Nano offered or made before (a made folder the user deleted stays
        # deleted even before its emulator was seeded), and only on the volume ES-DE keeps the ROMs on,
        # while it is mounted (a card that is out gets no folder made on internal storage in its place).
        # The rule itself is host-tested in NanoRomSeed_test.cpp (MakesTheFolderOnlyWhereTheRomsAreKept).
        self.assertIn("std::set<std::string> done = offeredOf(sf.pkg);\n"
                      "                        done.insert(made.begin(), made.end());", glue)
        # review52 round 3: with the system's folder names (minus those the user removed), so a folder offered
        # or made before on any volume, a card that is out included, stops the make (with no ES-DE the
        # configured root is internal). Host-tested in MakesNoInternalFolderForALibraryOfferedElsewhere.
        self.assertIn("sf.makeDir = nanoromseed::makeDirFor(req.romsRoot, req.configuredRoot, s.romDir, mounted, done,\n"
                      "                                                             aliases);", glue)
        self.assertIn("for (const auto& a : nanosys::romFolderAliases(s.romDir)) {", glue)
        self.assertIn("for (const auto& d : s.disabledDefaultFolders) if (d == la) off = true;", glue)
        self.assertIn('req.configuredRoot = esdeSettingsGet("ROMDirectory");', glue)
        # Recorded only when Nano's mkdir made the folder, and taken back when it could not be recorded.
        self.assertIn("if (mkdir(p.c_str(), 0775) == 0) {\n"
                      "                                if (!noteMade(p) && rmdir(p.c_str()) == 0) return false;", glue)
        self.assertIn('constexpr const char* kMadeFile = "/data/system/nano_romseed_made.txt";', glue)
        self.assertIn("constexpr int kLaterTries = 20;", glue)
        # review52: only for a settings file not there yet (a running emulator gets a run when its game
        # closes, not a look every 30 s while it is played), and each request has its own tries.
        # romseed53 review: a player's missing file only (another emulator never opened is looked for at the triggers).
        self.assertIn("if (r.outcome == nanoromseed::Outcome::kLater && r.note == nanoromseed::kNoSettingsYet &&\n"
                      "                        req.players.count(r.pkg))\n"
                      "                        waitSettings.emplace_back(r.pkg, r.file);", glue)
        self.assertIn("} else if (!waitSettings.empty() && laterTries < kLaterTries) {", glue)
        # Only the awaited file is looked for: every system's folders are not listed again every 30 s, perhaps
        # while a game is played.
        self.assertIn("there = !newer && awaitedSettingsArrived(waitSettings);", glue)
        self.assertIn("if (there) continue;", glue)
        self.assertLess(glue.index("req = std::move(sNext);"), glue.index("laterTries = 0;   // the next request has its own tries"))
        # A folder is made, never a settings file: ARMSX2.xml is the MaliSX2 pack's (a file made earlier would
        # stop its first-run hook from installing the driver).
        self.assertNotIn("O_CREAT", function_body(glue, "void NanoMenu::romSeedFollow() {"))

    def test_files_named_are_the_ones_nano_knows(self):
        # The files are the firmware's (EmulatorPaths' romSeedSettingsFile, CU-W40-C1); the engine names none.
        engine, files, app_files = shipped(self, "NanoRomSeed.cpp", "platform/firmware/EmulatorPaths.cpp", "NanoAppFiles.h")
        arm = re.search(r'kArmsx2Prefs = "([^"]+)"', app_files).group(1)
        azahar = re.search(r'kAzaharPrefs = "([^"]+)"', app_files).group(1)
        self.assertIn(f'"{arm}"', files)
        self.assertIn(f'"{azahar}"', files)
        self.assertIn("/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/Dolphin.ini", files)
        self.assertNotIn("shared_prefs", engine)   # Yaba2 version note behind EmulatorPaths (SYNC54 slice 2)

    def test_the_engine_stays_pure(self):
        header, engine = shipped(self, "NanoRomSeed.h", "NanoRomSeed.cpp")
        for text in (header, engine):
            self.assertNotRegex(text, r"#include <(android|cutils|utils|log)/")
            self.assertNotIn("ALOG", text)
            self.assertNotIn("fopen(", text)
            self.assertNotIn("open(", text)


class RomSeedGrantList(util.TestCase):
    def test_the_volumes_nano_asks_for_are_the_ones_android_gives(self):
        """A volume name system_server refuses holds up every other folder of the app, so both native places
        (the ROM folders, hakuX's) and NanoUriGrant.parse take the same forms: a FAT or exFAT serial, an NTFS
        one's 16 digits, 32 digits and a UUID."""
        java = arrangement.shipped_text(util.thimsy_patch(text=True), f"{GAMMAOS}/NanoUriGrant.java")
        parts = re.search(r'"primary"\) \|\| p\[1\]\.matches\((.*?)\);', java, re.S).group(1)
        given = "".join(re.findall(r'"([^"]*)"', parts))
        self.assertEqual(4, len(given.split("|")))
        engine, hakux = shipped(self, "NanoRomSeed.cpp", "NanoHakuxSetup.cpp")
        for text, function in ((engine, "bool grantVolume("), (hakux, "bool isVolumeUuid(")):
            body = function_body(text, function)
            forms = re.findall(r'form == "([x-]+)"', body)
            forms += ["x" * int(n) for n in re.findall(r"form == std::string\((\d+), 'x'\)", body)]
            self.assertEqual([9, 16, 32, 36], sorted(map(len, forms)), function)
            for form in forms:
                self.assertRegex(form.replace("x", "A"), f"^({given})$", function)

    def test_every_writer_that_needs_a_grant_is_in_the_grant_list(self):
        """NanoUriGrant.APPS holds exactly the apps Nano gives folders: hakuX, ScummVM, Joey64 (its first-run hook) and the writers with a grant;
        RetroArch (a path) is not in it. Dolphin is, so a tree URI in its ISOPath is readable."""
        patch = util.thimsy_patch(text=True)
        engine, header = shipped(self, "NanoRomSeed.cpp", "NanoRomSeed.h")
        java = arrangement.shipped_text(patch, f"{GAMMAOS}/NanoUriGrant.java")
        self.assertIsNotNone(java)
        listed = re.sub(r"//[^\n]*", "", re.search(r"APPS = \{(.*?)\};", java, re.S).group(1))
        apps = set(re.findall(r'"([a-z0-9_.]+)"', listed))
        table = engine[engine.index("static const std::vector<Writer> kWriters = {"):]
        table = table[:table.index("\n    };")]
        named = dict(re.findall(r'constexpr const char\* (k\w+Pkg) = "([^"]+)";', header))
        rows = [(pkg or named[name], grant) for pkg, name, grant in
                re.findall(r'^        \{(?:"([^"]+)"|(k\w+Pkg)), (true|false), ', table, re.M)]
        self.assertEqual(len(re.findall(r"^        \{", table, re.M)), len(rows), rows)   # every row is read
        for pkg in (named["kRetroarchPkg"], named["kFlycastPkg"], named["kPpssppPkg"]):   # plain paths
            self.assertIn((pkg, "false"), rows)
        needs = {pkg for pkg, grant in rows if grant == "true"}
        # romseed53-7: YabaSanshiro 2 reads its folders by path (All files access): no grant, not in the list.
        self.assertIn(("org.devmiyax.yabasanshioro2", "false"), rows)
        # romseed53-3: M64Plus FZ opens each game of the library Nano writes by a document URI under a grant.
        self.assertEqual({"com.armsx2", "org.dolphinemu.dolphinemu", "org.azahar_emu.azahar", "me.magnum.melondualds",
                          "com.seedlessds.app", "com.joeysretro.joey64", "org.mupen64plusae.v3.fzurita"}, needs)
        self.assertTrue(needs <= apps, needs - apps)
        self.assertEqual({"com.rfandango.haku_x", "org.scummvm.scummvm", "com.joeysretro.joey64"} | needs, apps)
        (files,) = shipped(self, "platform/firmware/EmulatorPaths.cpp")
        self.assertIn('"/data/data/com.joeysretro.joey64/files/datastore/launcher_settings.preferences_pb"', files)
        # A writer with no settings file named here never writes (RetroArch's is the launcher's).
        names = {pkg: name for name, pkg in named.items()}
        for pkg, _ in rows:
            if pkg != named["kRetroarchPkg"]:
                self.assertTrue(f'{{"{pkg}"' in files or f"package == nanoromseed::{names.get(pkg)})" in files, pkg)

    def test_flycast_is_seeded_in_its_own_emu_cfg(self):
        """flycastlib52 (owner build 51: "The dreamcast roms folder is not preset when flycast opens"): Flycast's
        game folder is [config] Dreamcast.ContentPath in emu.cfg in its home folder (home_directory of its own
        preferences, on the card when its files are kept there), plain paths, no grant. Filled only while
        empty or missing, joined with ';' from the folders of the systems Nano gives to Flycast (its table:
        plan() groups by player, so any enabled system whose player is Flycast (Standalone) adds its folder:
        offered for arcade, atomiswave, consolearcade, mame, naomi, naomi2 and naomigd, none of which uses it
        by default; a mixed arcade or MAME folder would be added in full if the player picks it), through the same plan, guards, backup, offered record
        and running check as the others. The file is never created (Flycast writes emu.cfg when it closes).
        The merge and the sync are host-tested in NanoRomSeed_test.cpp (RomSeedFlycast, RomSeedSync)."""
        header, engine, glue, app_files, firmware = shipped(
            self, "NanoRomSeed.h", "NanoRomSeed.cpp", "NanoMenuRomSeed.cpp", "NanoAppFiles.h",
            "platform/firmware/EmulatorPaths.cpp")
        self.assertIn('inline constexpr const char* kFlycastPkg = "com.flycast.emulator";', header)
        self.assertIn('inline constexpr const char* kFlycastCfgName = "emu.cfg";', header)
        self.assertIn("std::string flycastHomeAt(const std::string& root, std::string* prefs);", app_files)
        self.assertIn("{kFlycastPkg, false, true, false, mergeFlycast, nullptr, true},", engine)
        self.assertIn('"Dreamcast.ContentPath"', engine)
        # The home folder is Flycast's own (flycastHomeAt), reached through the raw mount; no file is made.
        self.assertIn("env.fileOf = seedFileOf;", glue)
        # Where it is, is the firmware's (romSeedSettingsFile); the shared glue names no storage of Android's.
        self.assertIn("return nanoseam::romSeedSettingsFile(pkg);",
                      function_body(glue, "std::string seedFileOf(const std::string& pkg) {"))
        self.assertNotIn('"/mnt/media_rw/"', function_body(glue, "std::string seedFileOf(const std::string& pkg) {"))
        body = function_body(firmware, "std::string romSeedSettingsFile(const std::string& package) {")
        self.assertIn("package == nanoromseed::kFlycastPkg", body)
        self.assertIn("flycastHomeAt(std::string(), &prefs)", body)
        # Review 52: the folder is resolved, and only shared storage or a card's raw mount is edited.
        self.assertIn("if (realpath(nanora::raRawPath(home).c_str(), real) == nullptr) return std::string();", body)
        self.assertIn('const bool shared = rs.compare(0, 14, "/data/media/0/") == 0;', body)
        self.assertIn('const bool card = rs.compare(0, 14, "/mnt/media_rw/") == 0 && rs.size() > 15;', body)
        self.assertIn('return r + "/" + nanoromseed::kFlycastCfgName;', body)
        self.assertNotIn("O_CREAT", function_body(glue, "void NanoMenu::romSeedFollow() {"))
        # The Dreamcast folder is the system's own (the same table and folder names as the other seeders): no
        # second spelling of it in the engine or the glue.
        self.assertNotIn("Sega Dreamcast", engine)
        self.assertNotIn("Sega Dreamcast", glue)


class RomSeed53(util.TestCase):
    """romseed53 (owner build 52 findings, 2026-12-16). The rules are host-tested in NanoRomSeed_test.cpp
    (RomSeedSeeders, RomSeedPpsspp, RomSeedSync.RetroarchSeedsEveryConfigItsLaunchesUse,
    RomSeedSync.AnEmulatorWithoutItsGrantsIsGivenItsListedFoldersAgain, RomSeedGrants,
    RomSeedSync.OnlyAPlayersMissingSettingsHoldTheRunOpen, RomSeedSync.ASingleSettingRecordsOnlyWhatItTook);
    these pin the device glue."""

    def test_every_installed_emulator_that_can_play_a_system(self):
        """romseed53-1 (owner): the follower takes each system's player and the other installed emulators with
        a writer that can play it; a folder is made only for the player; the key follows the emulators."""
        (glue,) = shipped(self, "NanoMenuRomSeed.cpp")
        body = function_body(glue, "void NanoMenu::romSeedFollow() {")
        self.assertIn("std::vector<std::string> seeders = seedersOf(s);", body)
        self.assertIn("req.key += systemKey(s, pkgs);", body)
        # A player installed since, and a folder the scan found games in since, change the key too.
        self.assertIn('if (nanoseam::romSeedInstalled(playerOf(s))) pkgs += "+";', body)
        self.assertIn('for (const auto& d : s.activePaths) req.key += d + ";";', body)
        # The systems are copied only after the done key (review51: a library is not copied at every trigger).
        self.assertLess(body.index("if (!awaitedSettingsArrived(await)) return;"), body.index("for (size_t i : which) req.systems.push_back(mXmbSystems[i]);"))
        self.assertIn("if (playerSeeds && s.isStandalone() && s.scanSources.empty()", body)
        self.assertIn("systems.push_back(nanoromseed::SystemFolders{s.id, other, dirs, std::string()});", body)
        seeders = function_body(glue, "std::vector<std::string> seedersOf(const NanoMenu::XmbSystem& s) {")
        self.assertIn("nanoromseed::seedersFor({s.id, s.romDir, esde}, player, raCan)", seeders)
        # A second system of a platform ("n64_2") is looked up, there and in ES-DE's commands, as the first.
        self.assertIn("const std::string first = esdesys::secondSystemOf(s.romDir);", seeders)
        self.assertIn("esdesys::esdeCanonSystemName(first.empty() ? s.romDir : first, s.shortname);", seeders)
        # CU-YABA2-LINUX-1: a writer the platform does not run (YabaSanshiro 2's on Linux, where Nano
        # is the library) is dropped; firmware answers true for every writer, so Android is unchanged.
        self.assertIn("if ((p == player || nanoseam::romSeedInstalled(p)) && nanoseam::romSeedWriterOnPlatform(p))"
                      " out.push_back(p);", seeders)
        self.assertIn('k.compare(0, 5, "core:") == 0', seeders)

    def test_retroarch_every_config_and_its_folder_in_the_key(self):
        """romseed53-5: the default config and the one launches pass are both seeded; RetroArch's folder setting
        is in the key (the boot run came before Nano set it)."""
        (glue,) = shipped(self, "NanoMenuRomSeed.cpp")
        self.assertIn("return f.raw ? f.raw(f.defaultConfig) : f.defaultConfig;", glue)
        self.assertIn("env.moreFilesOf = seedMoreFilesOf;", glue)
        self.assertIn("more.push_back(f.raw ? f.raw(f.launchConfig) : f.launchConfig);",
                      function_body(glue, "std::vector<std::string> seedMoreFilesOf(const std::string& pkg) {"))
        self.assertIn('req.key += req.romsRoot + "\\n" + raDir + "\\n" + readSelfMounts();', glue)

    def test_ppsspp_ini_on_its_memory_stick(self):
        """romseed53-2: PPSSPP's ppsspp.ini on its memory stick (memstick_dir.txt), resolved and used only on
        shared storage or a card's raw mount, plain paths, never made."""
        header, engine, glue, firmware = shipped(self, "NanoRomSeed.h", "NanoRomSeed.cpp", "NanoMenuRomSeed.cpp",
                                                 "platform/firmware/EmulatorPaths.cpp")
        self.assertIn('inline constexpr const char* kPpssppPkg = "org.ppsspp.ppsspp";', header)
        self.assertIn('inline constexpr const char* kPpssppIniRel = "/PSP/SYSTEM/ppsspp.ini";', header)
        self.assertIn("{kPpssppPkg, false, true, false, mergePpsspp, mergePpssppAt},", engine)
        self.assertIn("env.fileOf = seedFileOf;", glue)
        body = function_body(firmware, "std::string romSeedSettingsFile(const std::string& package) {")
        self.assertIn("package == nanoromseed::kPpssppPkg", body)
        self.assertIn("const std::string stick = android::ppssppMemstickAt(std::string());", body)
        self.assertIn("return r + nanoromseed::kPpssppIniRel;", body)
        self.assertNotIn("O_CREAT", function_body(glue, "void NanoMenu::romSeedFollow() {"))

    def test_grants_read_from_what_the_emulator_holds(self):
        """romseed53-4 (review): what an emulator holds is read from system_server's urigrants.xml (a reinstall
        and a data clear both drop its grants; an install id kept by Nano missed the data clear); its change
        is in the key; a file Nano cannot read gives nothing again (said once)."""
        (glue,) = shipped(self, "NanoMenuRomSeed.cpp")
        self.assertIn('constexpr const char* kUriGrantsFile = "/data/system/urigrants.xml";', glue)
        self.assertNotIn("nano_romseed_granted", glue)
        self.assertNotIn("st_ino", glue)
        body = function_body(glue, "std::set<std::string> grantedOf(const std::string& pkg) {")
        self.assertIn("if (fd < 0 && errno == ENOENT) return keys;", body)
        self.assertIn("nanoromseed::persistedGrants(text, pkg, &keys)", body)
        self.assertIn("return offeredOf(pkg);", body)
        self.assertIn("env.grantedOf = grantedOf;", glue)
        follow = function_body(glue, "void NanoMenu::romSeedFollow() {")
        self.assertIn("if (stat(kUriGrantsFile, &ug) == 0)", follow)

    def test_only_players_settings_hold_the_run_open(self):
        """romseed53 review: an emulator that is no player and never opened does not keep every trigger seeding;
        its file is looked for at the triggers (sAwait) and the run repeats once it is there."""
        (glue,) = shipped(self, "NanoMenuRomSeed.cpp")
        follow = function_body(glue, "void NanoMenu::romSeedFollow() {")
        self.assertIn("req.players.insert(playerOf(s));", follow)
        self.assertIn("if (nanoromseed::allSettled(reports, req.players)) {", follow)
        self.assertIn("sAwait = std::move(await);", follow)
        self.assertIn("if (req.key == sDoneKey && !again) return;", follow)
        self.assertIn("req.players.count(r.pkg))", follow)

    def test_docs(self):
        od = util.slurp(os.path.join(util.ROOT, "OWNER_DECISIONS_45.md"), text=True)
        for n in range(1, 7):
            self.assertIn(f"romseed53-{n}", od)
        self.assertIn("romseed-2: which folders each emulator gets (the player-only rule superseded by romseed53-1)", od)
        self.assertIn("romseed53", util.slurp(os.path.join(util.ROOT, "TODO.md"), text=True))


class RomSeedM64Library(util.TestCase):
    """romseed53-3, option (b) (owner 2026-12-16: "it takes too long. The mupen64 fz should be preseeded without
    relying on the emulator to scan and download box art"): Nano writes M64Plus FZ's romInfoCache.cfg itself.
    The rules are host-tested in NanoM64Library_test.cpp and NanoRomSeed_test.cpp (RomSeedSync.
    M64PlusGetsItsFoldersGrantedThenItsLibrary); these pin the device glue."""

    def test_the_device_side(self):
        header, engine, glue, lib = shipped(self, "NanoRomSeed.h", "NanoRomSeed.cpp", "NanoMenuRomSeed.cpp",
                                            "NanoM64Library.h")
        self.assertIn('inline constexpr const char* kM64Pkg = "org.mupen64plusae.v3.fzurita";', header)
        self.assertIn("{kM64Pkg, {\"n64\"}},", engine)
        self.assertIn('{"org.mupen64plusae.v3.fzurita", true, false, true, nullptr, nullptr, false, true},', engine)
        self.assertIn('inline constexpr const char* kCfgFile = "/data/data/org.mupen64plusae.v3.fzurita/files/romInfoCache.cfg";', lib)
        self.assertIn('inline constexpr const char* kAppArtDir = "/data/user/0/org.mupen64plusae.v3.fzurita/files/CoverArt";', lib)
        body = function_body(glue, "nanoromseed::Report m64Library(")
        # Written as the app's own file (temp + rename, its owner and label), only while still as read (a file
        # that cannot be read is never "absent": review53); covers too.
        self.assertIn("return nanom64::stillAsRead(p, original, [](const std::string& f, std::string* out) { return sdReadFile(f, out); }) &&\n"
                      "               sdWriteAppFile(p, text);", body)
        self.assertIn("le.writeArt = [](const std::string& p, const std::string& bytes) { return sdWriteAppFile(p, bytes); };", body)
        self.assertIn("le.running = emulatorRunning;", body)   # packageRunning + launcher list (SYNC54 slice 2)
        # No work while a game or app is in front; below the home's threads while it reads.
        self.assertIn("le.stop = m64SomethingInFront;", body)
        self.assertIn("setpriority(PRIO_PROCESS, tid, 10);", body)
        # and in the idle I/O class (the home's cover loading from the same card first), restored after.
        self.assertIn("syscall(SYS_ioprio_set, kIoprioWhoProcess, tid, kIoprioClassIdle << kIoprioClassShift);", body)
        self.assertIn("if (ioWas >= 0) syscall(SYS_ioprio_set, kIoprioWhoProcess, tid, (int)ioWas);", body)
        front = function_body(glue, "bool m64SomethingInFront() {")
        self.assertIn('property_get("sys.gammaos.gamepad.fg_pkg", fg, "");', front)
        self.assertIn("nanofocus::leftBehind(", front)
        # Nano's cache and record outside the app's files.
        self.assertIn('"/data/system/nano_m64_hashes.txt"', glue)
        self.assertIn('"/data/system/nano_m64_library.txt"', glue)
        follow = function_body(glue, "void NanoMenu::romSeedFollow() {")
        self.assertIn("env.library = [&req, &mounted](const nanoromseed::Seed& seed) {", follow)
        # Names and covers from what Nano knows: ES-DE's covers, Nano's scraped box, ES-DE's miximages; never downloaded.
        self.assertLess(follow.index('add("covers");'), follow.index("g.art.push_back(se->box);"))
        self.assertLess(follow.index("g.art.push_back(se->box);"), follow.index('add("miximages");'))
        self.assertIn("esdeMediaStems(rom, (int)i, &writeDir, &names, &haveDirs)", follow)
        # A new ROM (the folder's time) or a new name runs it again.
        self.assertIn('req.key += "m64:"', follow)
        self.assertIn("for (const auto& d : s.activePaths) {", follow)
        # A cover scraped later too. A network share is never asked: its server may be gone, and this is the
        # render thread.
        self.assertIn("(se ? se->box : std::string())", follow)
        self.assertLess(follow.index("if (!nanoromseed::folderOf(d, &given)) continue;"), follow.index("if (stat(d.c_str(), &dst) == 0)"))
        self.assertIn("} else if (libStopped) {", follow)
        for text in (lib,):
            self.assertNotRegex(text, r"#include <(android|cutils|utils|log)/")
            self.assertNotIn("ALOG", text)
        self.assertNotIn("curl", glue.lower().split("void nanomenu::romseedfollow() {")[1])


    def test_one_save_folder_from_nanos_start_and_the_apps_list(self):
        """review53 m64seed53 finding 1: Nano's direct start of a ROM file cannot carry the region (GameActivity
        reads 0, "(Demo)"); Nano's library gives those files countryCode 0 (listCountry, host-tested in
        M64SaveFolder.TheSameFolderFromNanoAndFromTheAppsList) and the start takes the list's header name."""
        (xmb,) = shipped(self, "NanoMenuXmb.cpp")
        meta = function_body(xmb, "static bool mupenRomMeta(")
        self.assertIn('"/data/system/nano_mupen_rom_cache2.txt"', meta)
        self.assertIn("headerName = android::nanom64::javaString(first.data() + 0x20, 20);", meta)
        start = function_body(xmb, "bool android::NanoMenu::mupenDirectIntent(")
        self.assertIn("hname = android::nanom64::launchHeaderName(cfg, md5, hname);", start)
        self.assertLess(start.index("launchHeaderName"), start.index('{"-es", {K + "ROM_HEADER_NAME", hname}},'))
        self.assertNotIn("ROM_COUNTRY_CODE", start)   # no byte extra possible: the library follows the start


class RomSeedSeedlessAndYaba(util.TestCase):
    """romseed53-7 (owner 2026-12-16: "seedless library is no preseeded", "yabasanshiro's game library is not
    preseeded"): SeedlessDS's rom_library.xml and YabaSanshiro 2's settings (pref_game_directory, with its
    app_metadata.xml version note first) are made by Nano when the app has none. The rules are host-tested in
    NanoRomSeed_test.cpp (RomSeedYaba2, RomSeedSync.Seedless*, RomSeedSync.Yaba*, RomSeedPlan.YabaGetsTheSaturnFolders);
    these pin the device glue."""

    def test_the_device_side(self):
        header, engine, glue = shipped(self, "NanoRomSeed.h", "NanoRomSeed.cpp", "NanoMenuRomSeed.cpp")
        self.assertIn('inline constexpr const char* kYaba2Pkg = "org.devmiyax.yabasanshioro2";', header)
        self.assertIn("inline constexpr int kYaba2VersionCode = 372;", header)
        self.assertIn("{kYaba2Pkg, {\"saturn\", \"saturnjp\"}},", engine)
        self.assertIn("mergeSeedless, nullptr, false, false, true},", engine)
        self.assertIn("true, kYaba2VersionCode},", engine)   # the note's path is the seam's (SYNC54 slice 2)
        self.assertIn("env.versionNoteOf", glue)
        self.assertNotIn("onlyIfThere", engine)
        # Made only when surely not there (no file, no SharedPreferences backup; anything else is not absent), only
        # an app's own settings file, and the write refuses once the file is there.
        absent = function_body(glue, "bool prefsAbsent(const std::string& p) {")
        self.assertIn("for (const std::string& f : {p, p + \".bak\"}) {", absent)
        self.assertIn("if (errno != ENOENT) return false;", absent)
        follow = function_body(glue, "void NanoMenu::romSeedFollow() {")
        self.assertIn("env.absent = [](const std::string& p, bool shared) { return !shared && prefsAbsent(p); };", follow)
        self.assertIn("if (original.empty() && prefsAbsent(p)) return sdCreateAppFile(p, updated);", follow)
        # The same writer as every app-private settings file: temp + rename, the app's owner and label, the
        # shared_prefs folder made as the app's when it never made it (nanobios::appFileWrite). review53: a
        # made file goes into place only while its name is still free (a check then a rename would replace a
        # file the app saved in between); host-tested in NanoBiosUtil_test.cpp AppFiles.Create*.
        (util_cpp,) = shipped(self, "NanoBiosUtil.cpp")
        self.assertIn("if (err == ENOENT) {   // the app never made it (never started): as its app folder", util_cpp)
        self.assertIn("create ? moveIntoPlaceIfFree(dfd, tmp, name) : renameat(dfd, tmp.c_str(), dfd, name.c_str()) == 0",
                      util_cpp)
        self.assertIn("syscall(SYS_renameat2, dfd, from.c_str(), dfd, to.c_str(), RENAME_NOREPLACE)", util_cpp)
        (sdmove,) = shipped(self, "NanoSdMove.cpp")
        self.assertIn("return nanobios::appFileCreate(path, text,", sdmove)
        # The version note is the BIOS setup's too: both at the build's versionCode.
        (worker,) = shipped(self, "NanoBiosWorker.cpp")
        self.assertIn('sdPrefsSetInt(&meta, "last_version_code", 372)', worker)

    def test_the_build_keeps_the_version_code(self):
        """The note's value is YabaSanshiro 2's versionCode; no patch changes it (a different one would still
        stop the reset, which only looks for 0, but the note should say the truth)."""
        tool = os.path.join(util.ROOT, "tools", "yabasanshiro2", "patches")   # 0011 too (build 7, 2026-12-17)
        names = os.listdir(tool)
        self.assertIn("0011-every-game-in-the-list.sh", names)
        for name in names:
            self.assertNotIn("versionCode", util.slurp(os.path.join(tool, name), text=True), name)

    def test_docs(self):
        od = util.slurp(os.path.join(util.ROOT, "OWNER_DECISIONS_45.md"), text=True)
        sec = od[od.index("### romseed53-7"):]
        sec = sec[:sec.index("\n### ")] if "\n### " in sec else sec
        for text in ("rom_library.xml", "pref_game_directory", "last_version_code", "0011-every-game-in-the-list.sh",
                     "Linux", "To change"):
            self.assertIn(text, sec)
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        self.assertNotIn("YabaSanshiro 2 is not seeded yet", readme)
        for text in ("Nano makes SeedlessDS's library file", "YabaSanshiro 2's game folders"):
            self.assertIn(text, readme)
        todo = util.slurp(os.path.join(util.ROOT, "TODO.md"), text=True)
        self.assertIn("(romseed53-7", todo)
        self.assertIn("SeedlessDS lists the DS games the first time it opens", todo)
        # Owner decision 2026-12-17 ("Yes remove the cap"): build 7 lifts YabaSanshiro 2's free limit.
        self.assertIn("it lists every Saturn game after its own short scan (every one playable from its screen, "
                      "none locked", todo)
        self.assertNotIn("three playable from its screen", todo)
        self.assertNotIn("6b. On hold until the owner decides on the limit", todo)
        self.assertIn("6b. YabaSanshiro 2 build 7 lists every Saturn game", todo)
        self.assertNotIn("Open owner question (review53), not decided: lift that limit", sec)
        self.assertIn('Owner question (review53), answered 2026-12-17: lift that limit', sec)
        self.assertIn('"Yes remove the cap"', sec)
        self.assertIn("Open owner question (review53): adding a game folder is Pro-only", sec)
        self.assertIn("RENAME_NOREPLACE", sec)


class ScummvmGone(util.TestCase):

    def test_a_locked_device_does_not_empty_scummvms_games(self):
        """/data/data's folders have no readable names until user 0 is unlocked: a scan then took ScummVM for
        uninstalled and removed its games' files."""
        (firmware,) = shipped(self, "platform/firmware/EmulatorPaths.cpp")
        body = function_body(firmware, "bool scummvmGone(const std::string& package) {")
        self.assertLess(body.index('if (!property_get_bool("sys.user.0.ce_available", false)) return false;'),
                        body.index("errno == ENOENT"))

    def test_the_last_game_removed_in_scummvm_leaves_the_list(self):
        """PR 160 (comment 8125436898): with its last game gone, ScummVM's folder looked like a card that is out,
        so the game stayed in Nano's list, over restarts too, and could not start. The rule: NanoListMove_test."""
        def read(name):
            return util.slurp(os.path.join(util.ROOT, "nano", name), text=True)
        xmb = read("NanoMenuXmb.cpp")
        body = function_body(xmb, "static bool syncScummvmList(const NanoMenu::XmbSystem& sys) {")
        self.assertIn("return whole && written;", body)
        self.assertIn("res.wholeList = syncScummvmList(sys);", xmb)
        self.assertIn("res.roms.empty(), res.wholeList)) continue;", read("NanoMenu.cpp"))


class RomSeedBuildAndDocs(util.TestCase):
    def test_android_bp_lists_the_sources_and_the_test_runs(self):
        bp = arrangement.shipped_text(util.thimsy_patch(text=True), f"{NANO}/Android.bp")
        if bp is None:
            self.skipTest("no AOSP tree with Android.bp")
        self.assertEqual(2, bp.count('"NanoRomSeed.cpp"'))   # Nano, and the unit test module
        self.assertEqual(1, bp.count('"NanoMenuRomSeed.cpp"'))
        self.assertEqual(2, bp.count('"NanoM64Library.cpp"'))   # romseed53-3: Nano and the unit test module
        self.assertIn('"test/unit/*_test.cpp"', bp)

    def read(self, name):
        return util.slurp(os.path.join(util.ROOT, name), text=True)

    def test_docs(self):
        readme = self.read("README.md")
        self.assertIn("Each emulator's own ROM folders follow the ROMs folder of ES-DE", readme)
        od = self.read("OWNER_DECISIONS_45.md")
        self.assertIn("nano_romseed_offered.txt", self.read("OWNER_DECISIONS_45.md"))
        for n in range(1, 8):
            self.assertIn(f"romseed-{n}", od)
        for n in range(1, 6):
            self.assertIn(f"romlib52-{n}", od)
        self.assertIn("romlib52", self.read("TODO.md"))
        self.assertIn("M64Plus FZ has no folder setting: Nano writes its game library", readme)
        todo = self.read("TODO.md")
        self.assertIn("romseed49", todo)
        for word in ("ARMSX2", "Dolphin", "RetroArch", "running", "card"):
            self.assertIn(word, todo[todo.index("romseed49"):])
