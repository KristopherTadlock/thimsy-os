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
    patch = util.slurp(arrangement.PATCH, text=True)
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
                      function_body(xmb, "void NanoMenu::saveSystemsConfig(bool quiet) {"))
        self.assertIn("        hakuxFoldersFollow();\n        romSeedFollow();\n", menu)
        self.assertIn("{ hakuxFoldersFollow(); romSeedFollow(); }", menu)

    def test_only_those_places_and_never_per_frame(self):
        names = ["NanoEsdeStore.cpp", "NanoMenuXmb.cpp", "NanoMenu.cpp", "NanoMenuRomSeed.cpp", "NanoSdMove.cpp",
                 "NanoMenuPS3Menu.cpp", "NanoMenuHakux.cpp"]
        texts = dict(zip(names, shipped(self, *names)))
        calls = {n: t.count("romSeedFollow(") for n, t in texts.items()}
        self.assertEqual({"NanoEsdeStore.cpp": 2, "NanoMenuXmb.cpp": 2, "NanoMenu.cpp": 2, "NanoMenuRomSeed.cpp": 1,
                          "NanoSdMove.cpp": 0, "NanoMenuPS3Menu.cpp": 0, "NanoMenuHakux.cpp": 0}, calls)
        # The work runs on a worker thread and a repeat is stopped by the key before one starts.
        glue = texts["NanoMenuRomSeed.cpp"]
        body = function_body(glue, "void NanoMenu::romSeedFollow() {")
        self.assertLess(body.index("if (req.key == sDoneKey) return;"), body.index("std::thread("))
        self.assertIn("nanoThreadNormalPriority();", body)
        self.assertIn("readyForSeeding()", body)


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
        self.assertIn('if (r.compare(0, 14, "/mnt/media_rw/") != 0 || r.find("/emulator_config/") == std::string::npos)', glue)
        self.assertIn("nanora::RaConfigLock lock;", glue)
        self.assertIn("sdUriGrant(pkg.c_str(), f.volume, f.rel)", glue)
        # The edit goes in only while the file is still as read.
        self.assertIn("if (*t != original) return false;", glue)
        self.assertIn("cur == original", glue)
        # The copy of the original is kept once, in Nano Backup, never over an earlier one.
        self.assertIn('std::string(appdef::kBackupRoot) + "/emulator-seed/" + pkg', glue)
        self.assertIn("sdadopt::keepName(", glue)
        self.assertIn("O_CREAT | O_EXCL", glue)
        # RetroArch's own config, as launches pass it, as root reaches it: the platform's Launcher
        # files (C2), which on the firmware are raRawPath of raLaunchConfigNow, as read here before.
        self.assertIn("nanoplat::get().launcher->retroarchFiles()", glue)
        self.assertIn("nanoromseed::retroarchSeedFile(f.ready, f.defaultConfig, f.launchConfig, f.raw)", glue)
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
        for android_only in ("isPrimaryStorageReady", "nanoNetBridgeUp", "/mnt/media_rw\", readSelfMounts",
                             "sys.boot_completed", "ext_storage_ready"):
            self.assertNotIn(android_only, glue)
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

    def test_files_named_are_the_ones_nano_knows(self):
        # The files are the firmware's (EmulatorPaths' romSeedSettingsFile, CU-W40-C1); the engine names none.
        engine, files, app_files = shipped(self, "NanoRomSeed.cpp", "platform/firmware/EmulatorPaths.cpp", "NanoAppFiles.h")
        arm = re.search(r'kArmsx2Prefs = "([^"]+)"', app_files).group(1)
        azahar = re.search(r'kAzaharPrefs = "([^"]+)"', app_files).group(1)
        self.assertIn(f'"{arm}"', files)
        self.assertIn(f'"{azahar}"', files)
        self.assertIn("/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/Dolphin.ini", files)
        self.assertNotIn("shared_prefs", engine)

    def test_the_engine_stays_pure(self):
        header, engine = shipped(self, "NanoRomSeed.h", "NanoRomSeed.cpp")
        for text in (header, engine):
            self.assertNotRegex(text, r"#include <(android|cutils|utils|log)/")
            self.assertNotIn("ALOG", text)
            self.assertNotIn("fopen(", text)
            self.assertNotIn("open(", text)


class RomSeedGrantList(util.TestCase):
    def test_every_writer_that_needs_a_grant_is_in_the_grant_list(self):
        """NanoUriGrant.APPS holds exactly the apps Nano gives folders: hakuX, ScummVM, Joey64 (its first-run hook) and the writers with a grant;
        RetroArch (a path) is not in it. Dolphin is, so a tree URI in its ISOPath is readable."""
        patch = util.slurp(arrangement.PATCH, text=True)
        (engine,) = shipped(self, "NanoRomSeed.cpp")
        java = arrangement.shipped_text(patch, f"{GAMMAOS}/NanoUriGrant.java")
        self.assertIsNotNone(java)
        apps = set(re.findall(r'"([a-z0-9_.]+)"', re.search(r"APPS = \{(.*?)\};", java, re.S).group(1)))
        rows = re.findall(r'\{(?:"([a-z0-9_.]+)"|kRetroarchPkg),\s*(true|false), (?:true|false), (?:true|false), merge', engine,
                          re.S)
        self.assertEqual(6, len(rows), rows)
        needs = {pkg for pkg, grant in rows if grant == "true"}
        self.assertEqual({"com.armsx2", "org.dolphinemu.dolphinemu", "org.azahar_emu.azahar", "me.magnum.melondualds",
                          "com.seedlessds.app"}, needs)
        self.assertTrue(needs <= apps, needs - apps)
        self.assertEqual({"com.rfandango.haku_x", "org.scummvm.scummvm", "com.joeysretro.joey64"} | needs, apps)


class RomSeedBuildAndDocs(util.TestCase):
    def test_android_bp_lists_the_sources_and_the_test_runs(self):
        bp = arrangement.shipped_text(util.slurp(arrangement.PATCH, text=True), f"{NANO}/Android.bp")
        if bp is None:
            self.skipTest("no AOSP tree with Android.bp")
        self.assertEqual(2, bp.count('"NanoRomSeed.cpp"'))   # Nano, and the unit test module
        self.assertEqual(1, bp.count('"NanoMenuRomSeed.cpp"'))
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
        todo = self.read("TODO.md")
        self.assertIn("romseed49", todo)
        for word in ("ARMSX2", "Dolphin", "RetroArch", "running", "card"):
            self.assertIn(word, todo[todo.index("romseed49"):])
