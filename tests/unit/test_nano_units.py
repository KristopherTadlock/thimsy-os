"""Nano's USB-C role helper (NanoTypec), what keeps its USB link to a computer steady under a file
transfer (NanoUsbGuard), its monitor mode helper (NanoMonitorMode), its sync of
emulator settings with the card (NanoEmuSync), its line breaking (NanoTextWrap) and dual screen
mode's screen choice (NanoScreenChoice, a header only) and display target (NanoDisplayTarget), and
what a boxart scrape asks the service for (NanoScrapePlan, a header only), and what waits while
emulator files move to the microSD card (NanoMoveGate, a header only), with their AOSP unit tests
(test/unit/*_test.cpp), built with g++ and run on the host against a small stand-in for GoogleTest:
libthimsy/testing's on the fork's linux branch (docs/linux/IMPLEMENTATION.md D.1), else
tests/fixtures/nano_gtest. Skipped where g++ is missing (Windows). So are the copy engine behind the microSD moves (NanoFileJob) with its
end-to-end test (test/e2e), and where a move takes an emulator's files from (NanoAppFiles) with its
unit test, built with tests/fixtures/nano_filejob's stand-ins for Android's log, ids, translations
and NanoScraper.h. And a card's ES-DE folder used whatever the moves do (NanoSdAdopt), with its unit
test and NanoJson, and Nano mode's pop-ups (NanoPrompt) with theirs, and the hotkey combo
(NanoHotkeyCombo.h) with its test and the devkeys cases, and multi-disc games (NanoDiscs: an .m3u's
discs, RetroArch's disc index file, Nano's record of the last disc) with theirs.
The sources are what the release ships (arrangement.shipped_text): on the fork's linux branch,
nano/ first (Nano's source as files, which the patch's Nano block is generated from,
docs/linux/IMPLEMENTATION.md A); else the files the Thimsy patch creates (an AOSP
tree's copy only where it is exactly the patch's result).
And nothing in the patch or the mods touches the
USB controller's mode file in debugfs.
"""
import atexit
import hashlib
import json
import os
import re
import shutil
import subprocess
import tempfile

from tests import util
from tests.unit import test_screen_arrangement as arrangement

NANO = "frameworks/base/cmds/gammaos-nano"
# Nano's source as files (the fork's linux branch); absent on nano-144.
NANO_FILES = os.path.join(util.ROOT, "nano")
# The GoogleTest stand-in: libthimsy's (the fork's linux branch, where Nano's host build uses it too),
# else the old one in tests/fixtures (nano-144, which has no libthimsy/).
GTEST_LIBTHIMSY = os.path.join(util.ROOT, "libthimsy", "testing")
GTEST = (GTEST_LIBTHIMSY if os.path.isfile(os.path.join(GTEST_LIBTHIMSY, "gtest", "gtest.h"))
         else os.path.join(util.TESTS, "fixtures", "nano_gtest"))
# A test built against the stand-in: GCC 13 warns -Wdangling-else at `if (c) EXPECT_EQ(...);` even
# though the stand-in's macros open with the switch that closes the else (GTEST_STANDIN_ELSE_BLOCKER_),
# as nano/test/host/Makefile's GCC_SUPPRESS knows. Clang does not warn.
TEST_WARN = ["-Wno-dangling-else"]
# The overlay's game launch, and the launch queued behind a move: with the arcade remap's core and ROM
# and a multi-disc game's disc index file, run once the game under the overlay is closed.
LAUNCH_GAME_CALL = ("    overlayLaunchCommand(pkg, cmd, true, arcade ? coreSo : std::string(), arcade ? romPath : std::string(),\n"
                    "                         discIndex, keys);\n")
QUEUED_LAUNCH_CALL = "overlayLaunchCommand(q.pkg, q.cmd, q.game, q.arcadeCore, q.arcadeRom, q.discIndex, q.keys);"
# Headers a program's helper includes besides its own, written beside it.
PROGRAM_HEADERS = {
    "launchguard": ("NanoKeepRule.h",),         # RetroArch, shared with thimsy-padd and thimsy-session
    "keeprule": ("NanoLaunchGuard.h",),         # its isEscApp is the same rule
    "scrapeplan": ("test/unit/nano_test_util.h",),
    "triggerkeys": ("NanoTriggerGate.h",),      # the press and release points, shared with thimsy-padd
    "writebuffer": ("NanoWriteBufferCap.h",),   # the sizes and sysctls, shared with thimsy-session (W40-D8f)
}
# Each program: the helper's sources and its test.
PROGRAMS = {
    "typec": ("NanoTypec.h", "NanoTypec.cpp", "test/unit/NanoTypec_test.cpp"),
    # owner54-7: the image's YabaSanshiro 2 build in place of an older one, at the home (NanoAppRefresh).
    "apprefresh": ("NanoAppRefresh.h", "NanoAppRefresh.cpp", "test/unit/NanoAppRefresh_test.cpp"),
    "usbguard": ("NanoUsbGuard.h", "NanoUsbGuard.cpp", "test/unit/NanoUsbGuard_test.cpp"),
    "writebuffer": ("NanoWriteBuffer.h", "NanoWriteBuffer.cpp", "test/unit/NanoWriteBuffer_test.cpp"),
    "monitor_mode": ("NanoMonitorMode.h", "NanoMonitorMode.cpp", "test/unit/NanoMonitorMode_test.cpp"),
    "emusync": ("NanoEmuSync.h", "NanoEmuSync.cpp", "test/unit/NanoEmuSync_test.cpp"),
    "textwrap": ("NanoTextWrap.h", "NanoTextWrap.cpp", "test/unit/NanoTextWrap_test.cpp"),
    "screenchoice": ("NanoScreenChoice.h", None, "test/unit/NanoScreenChoice_test.cpp"),
    "displaytarget": ("NanoDisplayTarget.h", "NanoDisplayTarget.cpp", "test/unit/NanoDisplayTarget_test.cpp"),
    "screenroles": ("NanoScreenRoles.h", None, "test/unit/NanoScreenRoles_test.cpp"),
    "scrapeplan": ("NanoScrapePlan.h", None, "test/unit/NanoScrapePlan_test.cpp"),
    "movegate": ("NanoMoveGate.h", None, "test/unit/NanoMoveGate_test.cpp"),
    "moveapp": ("NanoMoveApp.h", None, "test/unit/NanoMoveApp_test.cpp"),
    "launchguard": ("NanoLaunchGuard.h", None, "test/unit/NanoLaunchGuard_test.cpp"),
    "keeprule": ("NanoKeepRule.h", None, "test/unit/NanoKeepRule_test.cpp"),
    # The user's own auto save and load told from Thimsy's, and what may Quick Resume (CU-AUTOSAVE-OFF).
    "autostate": ("NanoAutoState.h", None, "test/unit/NanoAutoState_test.cpp"),
    "returnplace": ("NanoReturnPlace.h", None, "test/unit/NanoReturnPlace_test.cpp"),
    "searchhome": ("NanoSearchHome.h", None, "test/unit/NanoSearchHome_test.cpp"),
    "wifiresult": ("NanoWifiResult.h", None, "test/unit/NanoWifiResult_test.cpp"),
    "wifiradio": ("NanoWifiRadio.h", None, "test/unit/NanoWifiRadio_test.cpp"),
    "glyphpack": ("NanoGlyphPack.h", None, "test/unit/NanoGlyphPack_test.cpp"),
    "thaimarks": ("NanoThaiMarks.h", None, "test/unit/NanoThaiMarks_test.cpp"),
    "triggerkeys": ("NanoTriggerKeys.h", None, "test/unit/NanoTriggerKeys_test.cpp"),
    "padaxes": ("NanoPadAxes.h", None, "test/unit/NanoPadAxes_test.cpp"),
    "overlaygate": ("NanoOverlayGate.h", None, "test/unit/NanoOverlayGate_test.cpp"),
}
# Programs of several sources: the helpers (as Soong builds Nano, -Wextra on top) and the test.
# NanoBiosUtil needs the BIOS catalogue, which needs OpenSSL and zlib (its digests go through
# NanoDigest.h's EVP calls, which OpenSSL 3 doesn't deprecate, CU-W40-A3-4).
FILEJOB_STUBS = os.path.join(util.TESTS, "fixtures", "nano_filejob", "stubs")
ENGINE_HEADERS = ("NanoAppFiles.h", "NanoLocaleCode.h", "NanoBiosUtil.h", "NanoBiosCatalog.h", "NanoDigest.h", "NanoFileJob.h", "test/unit/nano_test_fs.h",
                  "test/unit/nano_test_util.h", "test/unit/nano_test_zip.h")
ENGINE_HELPERS = ("NanoAppFiles.cpp", "NanoBiosUtil.cpp", "NanoBiosCatalog.cpp")
# Linked into those programs: a sync() that flushes nothing. A global sync() on a build host (a WSL
# VM's 9P and FUSE mounts) can wait for good on a drive that never answers, and a test stuck in it
# can't be killed (the copy engine's own flush goes through Hooks::syncAll, which its test sets).
NO_SYNC = os.path.join(util.TESTS, "fixtures", "nano_filejob", "nosync.cpp")
MULTI = {
    "filejob": (ENGINE_HELPERS + ("NanoFileJob.cpp",), "test/e2e/NanoFileJob_e2e_test.cpp"),
    "appfiles": (ENGINE_HELPERS, "test/unit/NanoAppFiles_test.cpp"),
    # hakuX's ROM folders (NanoHakuxSetup: which folders it is given and their grants; drives52 added it
    # here for the card's folder names, "Roms/Microsoft Xbox").
    "hakuxsetup": (ENGINE_HELPERS + ("NanoHakuxSetup.cpp",), "test/unit/NanoHakuxSetup_test.cpp"),
    # An earlier build's MaliSX2 moved to the image's release in Dolphin, ARMSX2, hakuX and GPU Drivers
    # (NanoMaliSx2Upgrade; malisx2up53): zips read with the BIOS catalogue's zip reader, meta.json with NanoJson.
    "malisx2up": (ENGINE_HELPERS + ("NanoMaliSx2Upgrade.cpp", "NanoJson.cpp"), "test/unit/NanoMaliSx2Upgrade_test.cpp"),
    # The BIOS installer: its catalogue and matchers, its path helpers, and its worker end to end
    # (gammaos_nano_bios_e2e_tests: with Nano's own translations and JSON, as Soong builds it).
    "bioscatalog": (ENGINE_HELPERS, "test/unit/NanoBiosCatalog_test.cpp"),
    "biosutil": (ENGINE_HELPERS, "test/unit/NanoBiosUtil_test.cpp"),
    "biosworker": (ENGINE_HELPERS + ("NanoBiosWorker.cpp", "NanoI18n.cpp", "NanoJson.cpp"),
                   "test/e2e/NanoBiosWorker_e2e_test.cpp"),
}
# Writes in folders games write (ROOT-ORDERS-8), and the places no link may lead them into.
SHARED_FILES = ("NanoSharedFiles.h", "platform/seams/PrivatePlaces.h")
# Headers a MULTI program needs beyond ENGINE_HEADERS (the real NanoI18n.h, not the stand-in).
MULTI_HEADERS = {"biosworker": ("NanoBiosWorker.h", "NanoI18n.h", "NanoJson.h", "NanoTextDirection.h") + SHARED_FILES,
                 "filejob": SHARED_FILES, "hakuxsetup": ("NanoHakuxSetup.h",),
                 "malisx2up": ("NanoMaliSx2Upgrade.h", "NanoJson.h")}
# The button map's per-emulator readers (gammaos_nano_unit_tests' NanoButtonMapReaders_test, run here
# since review44 round 1): its helpers and headers, the arcade tables' reader among them (arcade44;
# the ES-DE tables are the AOSP tree's, which the patch leaves alone), and the data it reads, which
# the patch creates (the catalogue and the fixture trees, one of them binary), taken with git apply.
READERS_HELPERS = ENGINE_HELPERS + ("NanoButtonMap.cpp", "NanoButtonMapReaders.cpp", "NanoButtonMapArcade.cpp",
                                    "NanoButtonLabels.cpp",
                                    "NanoJson.cpp", "NanoSystemsHeal.cpp", "NanoEsdeSystemName.cpp")
READERS_HEADERS = ("NanoAppFiles.h", "NanoLocaleCode.h", "NanoBiosCatalog.h", "NanoBiosUtil.h", "NanoButtonMap.h", "NanoButtonLabels.h", "NanoDigest.h",
                   "NanoBrowserPad.h", "NanoButtonMapArcade.h", "NanoButtonMapReaders.h", "NanoDpadAxis.h", "NanoEsdeSystemName.h",
                   "NanoHotkeyCombo.h",
                   "NanoJson.h", "NanoPackageMatch.h", "NanoPadMerge.h", "NanoPadRemap.h", "NanoPadStandard.h",
                   "NanoPadTransform.h", "NanoSlots.h", "NanoSystemsHeal.h",
                   "NanoEsdeEmulators.inc", "NanoEsdeSystemNames.inc", "NanoEsdeSystemYears.inc",
                   "test/unit/nano_test_fs.h", "test/unit/nano_test_util.h")
# (wiibmap53: the dolphinwii and azahar lines were two assignments after a merge, the second dropping
# the Wii fixtures; one tuple with both.)
READERS_DATA = ("ps3xmb/controllers", "ps3xmb/buttonmap", "test/fixtures/buttonmap", "test/fixtures/dolphinwii",
                "test/fixtures/azahar")
# The button map's pad model and Nano's own pads (NanoButtonMap_test, NanoButtonMapNano_test; xboxpad52):
# the readers' program with the device keys (NanoDeviceKeys, which reads Android's properties and the
# key table through libbase: tests/fixtures/nano_buttonmap/stubs has the two libbase headers it takes).
# Soong builds NanoDeviceKeys.cpp without -Wextra's missing-field-initializers (its Key{} lists).
BMAP_HEADERS = READERS_HEADERS + ("NanoDeviceKeys.h", "NanoDeviceKeysRules.h")
BMAP_HELPERS = READERS_HELPERS + ("NanoDeviceKeys.cpp",)
BMAP_STUBS = os.path.join(util.TESTS, "fixtures", "nano_buttonmap", "stubs")
BMAP_FLAGS = {"NanoDeviceKeys.cpp": ["-Wno-missing-field-initializers"]}
BMAP_DATA = READERS_DATA + ("test/fixtures/devkeys",)
# GammaOS's browser keys, which NanoButtonMap_test holds the map's browser list to (the patch creates it).
BROWSER_MODE = "frameworks/native/services/gammapad/BrowserMode.cpp"
# Programs of several sources that need only the C++ library: their headers, helpers and test.
PLAIN = {
    # The Quick Menu Bluetooth list's rows (NanoBtRows, test 57: a disconnected controller's row was gone).
    "btrows": (("NanoBtRows.h",), (), "test/unit/NanoBtRows_test.cpp"),
    # Applications and Recently Played in the ES-DE platforms list (CU-ESDE-PLATFORMS).
    "esdeplatforms": (("NanoEsdePlatforms.h", "NanoReturnPlace.h"), (), "test/unit/NanoEsdePlatforms_test.cpp"),
    # L1 and R1 page through a game list of the ES-DE home (CU-ESDE-PAGE).
    "esdepage": (("NanoEsdePage.h",), (), "test/unit/NanoEsdePage_test.cpp"),
    # Back at the top level of a home theme (CU-BACK-GAMES).
    "backtogames": (("NanoBackToGames.h",), (), "test/unit/NanoBackToGames_test.cpp"),
    # What Nano holds about the screens, from the displays there are now (NanoDockState, dockwake52): a
    # dock removed while the device sleeps in Dual Screen is a single screen at the first look after.
    "dockstate": (("NanoDisplayTarget.h", "NanoDockState.h"), ("NanoDisplayTarget.cpp",),
                  "test/unit/NanoDockState_test.cpp"),
    # Emulators' ROM folders seeded from Nano's system folders (NanoRomSeed, item romseed49; pure).
    "romseed": (("NanoRomSeed.h", "platform/seams/StorageNames.h"), ("NanoRomSeed.cpp", "platform/firmware/StorageNames.cpp"), "test/unit/NanoRomSeed_test.cpp"),
    # M64Plus FZ's library written by Nano (NanoM64Library, romseed53-3 (b)): zlib for zipped ROMs.
    "m64library": (("NanoRomSeed.h", "NanoM64Library.h", "platform/seams/StorageNames.h", "test/unit/nano_test_fs.h",
                    "test/unit/nano_test_util.h", "test/unit/nano_test_zip.h"),
                   ("NanoRomSeed.cpp", "NanoM64Library.cpp", "platform/firmware/StorageNames.cpp"),
                   "test/unit/NanoM64Library_test.cpp"),
    "sdadopt": (("NanoJson.h", "NanoSdAdopt.h", "test/unit/nano_test_fs.h", "test/unit/nano_test_util.h"),
                ("NanoJson.cpp", "NanoSdAdopt.cpp"), "test/unit/NanoSdAdopt_test.cpp"),
    # The Button Map's edit mode (NanoButtonLabelEdit, wiibmap53; pure, the No / Yes box of NanoConfirm.h).
    "labeledit": (("NanoButtonLabelEdit.h", "NanoConfirm.h"), ("NanoButtonLabelEdit.cpp",),
                  "test/unit/NanoButtonLabelEdit_test.cpp"),
    "prompt": (("NanoJson.h", "NanoTextWrap.h", "NanoPrompt.h"), ("NanoJson.cpp", "NanoTextWrap.cpp", "NanoPrompt.cpp"),
               "test/unit/NanoPrompt_test.cpp"),
    # Multi-disc games (NanoDiscs): an .m3u's discs, RetroArch's disc index file (.ldci) and Nano's own
    # record of the disc each playlist last started on.
    "discs": (("NanoAtomicFile.h", "NanoJson.h", "NanoDiscs.h", "test/unit/nano_test_fs.h", "test/unit/nano_test_util.h"),
              ("NanoJson.cpp", "NanoDiscs.cpp"), "test/unit/NanoDiscs_test.cpp"),
    # The hotkey combo (NanoHotkeyCombo.h, a header only), on the cases PhoneWindowManager's resolver
    # is held to (test/fixtures/devkeys/cases.json, written where nano_test_util.h finds it).
    "hotkeycombo": (("NanoJson.h", "NanoHotkeyCombo.h", "NanoChordAxes.h", "test/unit/nano_test_util.h",
                     "test/fixtures/devkeys/cases.json"), ("NanoJson.cpp",), "test/unit/NanoHotkeyCombo_test.cpp"),
    # The button map's arcade tables (NanoButtonMapArcade, pure: the Linux build shares it), on excerpts of mods/buttonmap-arcade written where nano_test_util.h finds them.
    "bmaparcade": (("NanoButtonMapArcade.h", "test/unit/nano_test_fs.h", "test/unit/nano_test_util.h",
                    "test/fixtures/buttonmap/arcade/mame.tsv", "test/fixtures/buttonmap/arcade/mame2003_plus.tsv",
                    "test/fixtures/buttonmap/arcade/fbneo.tsv"),
                   ("NanoButtonMapArcade.cpp",), "test/unit/NanoButtonMapArcade_test.cpp"),
    # D1's one-time MAME.opt migration (NanoRaConfig) and the ownership sidecar (NanoOwnedFiles).
    "mameprofiles": (("NanoJson.h", "NanoRaConfig.h", "NanoOwnedFiles.h", "test/unit/nano_test_fs.h",
                      "test/unit/nano_test_util.h") + SHARED_FILES,
                     ("NanoJson.cpp", "NanoRaConfig.cpp", "NanoOwnedFiles.cpp"),
                     "test/unit/NanoMameProfiles_test.cpp"),
    # padmerge56 (player_slots_plan.md 7.8, 12, 15.2): the slots file, the Controller Enable / Merge defaults, the
    # Quick Resume runner's ports and input state, the remap chain's device types (NanoSlots, header only).
    "nanoslots": (("NanoSlots.h", "test/unit/nano_test_fs.h", "test/unit/nano_test_util.h"), (),
                  "test/unit/NanoSlots_test.cpp"),
    # padmerge56 (15.1.3, Q12): the per-game multitap files written once (NanoRaConfig writeMultitapOnce).
    "ramultitap": (("NanoJson.h", "NanoRaConfig.h", "NanoOwnedFiles.h", "test/unit/nano_test_fs.h",
                    "test/unit/nano_test_util.h") + SHARED_FILES,
                   ("NanoJson.cpp", "NanoRaConfig.cpp", "NanoOwnedFiles.cpp"),
                   "test/unit/NanoRaMultitap_test.cpp"),
    # The ownership sidecar's file records and its SHA-256 (NanoOwnedFiles, arcade phase 5).
    "ownedfiles": (("NanoJson.h", "NanoOwnedFiles.h", "test/unit/nano_test_fs.h", "test/unit/nano_test_util.h"),
                   ("NanoJson.cpp", "NanoOwnedFiles.cpp"), "test/unit/NanoOwnedFiles_test.cpp"),
    # Item dolfix: a game URI's folders spelled as the volume lists them (NanoLaunch's volumePrefixLength
    # and diskSpelling), apart from NanoLaunch_test, which needs NanoJson and the launch templates.
    "launchdisk": (("NanoLaunch.h", "platform/seams/StorageNames.h", "test/unit/nano_test_fs.h", "test/unit/nano_test_util.h"),
                   ("NanoLaunch.cpp", "platform/firmware/StorageNames.cpp"), "test/unit/NanoLaunchDisk_test.cpp"),
    # Item flycastapp52-1: opening an app itself (NanoLaunch's plainApp functions).
    "applaunch": (("NanoLaunch.h", "platform/seams/StorageNames.h"), ("NanoLaunch.cpp", "platform/firmware/StorageNames.cpp"),
                  "test/unit/NanoAppLaunch_test.cpp"),
    # The drives the folder workers wait for, and the rest of the systems' repair (NanoSystemsHeal; drives52).
    "systemsheal": (("NanoJson.h", "NanoSystemsHeal.h", "NanoEsdeSystemName.h", "NanoEsdeSystemNames.inc", "NanoEsdeSystemYears.inc", "NanoEsdeEmulators.inc",
                     "test/unit/nano_test_fs.h", "test/unit/nano_test_util.h"),
                    ("NanoJson.cpp", "NanoSystemsHeal.cpp", "NanoEsdeSystemName.cpp"),
                    "test/unit/NanoSystemsHeal_test.cpp"),
    # Thimsy's per-game arcade remaps (NanoArcadeRemap: the pure decision and its runner over a scratch
    # RetroArch folder), with the arcade tables' excerpts.
    "arcaderemap": (("NanoJson.h", "NanoArcadeRemap.h", "NanoAppFiles.h", "NanoButtonMapArcade.h", "NanoOwnedFiles.h",
                     "NanoAtomicFile.h", "NanoRaConfig.h",
                     "test/unit/nano_test_fs.h", "test/unit/nano_test_util.h",
                     "test/fixtures/buttonmap/arcade/mame.tsv", "test/fixtures/buttonmap/arcade/mame2003_plus.tsv",
                     "test/fixtures/buttonmap/arcade/fbneo.tsv") + SHARED_FILES,
                    ("NanoJson.cpp", "NanoArcadeRemap.cpp", "NanoButtonMapArcade.cpp", "NanoOwnedFiles.cpp",
                     "NanoRaConfig.cpp"), "test/unit/NanoArcadeRemap_test.cpp"),
}
# dwc3's debugfs mode file (/sys/kernel/debug/25100000.dwc3/mode): a read while the controller is
# runtime-suspended panics the kernel (usb_c_dock_plan.md R6), and a write races its state machine.
DWC3_DEBUGFS = re.compile(r"kernel/debug/[^\s\"']*(?:dwc3|%s/mode)")


def nano_sources(rels, patch_text=None):
    """The texts of Nano's files RELS as the release ships them (arrangement.shipped_text): from
    nano/ first on the fork's linux branch, else as the patch creates them, never a stale AOSP
    tree's copy (None for a file none of them gives). PATCH_TEXT: the patch, read when not given."""
    if patch_text is None:
        patch_text = util.thimsy_patch(text=True)
    return [arrangement.shipped_text(patch_text, f"{NANO}/{rel}") for rel in rels]


def nano_side(patch, rel):
    """Nano's file REL whole, as nano/ has it, for the tests that hold its text to something; without nano/
    (nano-144), what the patch's section shows of it."""
    text = arrangement.nano_file(f"{NANO}/{rel}")
    return section_new_side(patch, f"{NANO}/{rel}") if text is None else text


def sources_or_skip(case, rels, patch_text):
    """nano_sources, for a test that builds them. A file the patch does not create, with no AOSP tree
    that has it (a GammaOS file the patch only changes, such as NanoJson.cpp, in a checkout without
    the tree: the PAC build's test gate in Docker), skips the test; a tree whose copy is not what the
    patch leaves there (synced to another patch, or edited) fails it. On the fork's linux branch,
    nano/ holds all of Nano's source: a file it lacks fails the test."""
    texts = nano_sources(rels, patch_text)
    for rel, text in zip(rels, texts):
        if text is None:
            if os.path.isdir(NANO_FILES):
                case.fail(f"nano/ has no {rel}, and the patch doesn't create it")
            if not os.path.isfile(os.path.join(util.AOSP, NANO, rel)):
                case.skipTest(f"the patch only changes {rel}, and there is no AOSP tree with it at {util.AOSP}")
            case.fail(f"the AOSP tree's {rel} is not what the patch leaves there (a tree synced to another patch?)")
    return texts


# The only tests a program here may skip, and why. Any other skip fails (ran_whole): a test that no
# longer finds what it reads would pass by not running.
MAY_SKIP = {
    "ButtonMapContext.EveryShippedSystemHasAMap": "needs the base's emulator catalogue: check-unit runs it",
    "FileJob.ExplorerMoveToAFolderOfAnotherGroupCopies": "needs a user in a second group, or root",
    "FileJob.BackupToAnotherDriveIsFlushedBeforeTheOriginalGoes": "needs /dev/shm apart from the temporary folder",
    "EmuMove.AFailingCardDoesNotStopWhatGoesToAnotherDrive": "needs /dev/shm apart from the temporary folder",
    "DolphinWiiRun.AFailedUpdateKeepsTheGameFiles": "needs a folder it cannot write in (not as root)",
}
if hasattr(os, "geteuid") and os.geteuid() == 0:   # as in the build's container; GitHub's user runs it
    MAY_SKIP["FileJob.ExplorerDeleteLeavesAFolderItMayNotRemoveWhole"] = "needs a folder it cannot write in (not as root)"
# The helpers built in this run, by what goes into each: several programs link the same ones.
_OBJECTS = {}
_OBJECT_DIR = []
# What build_and_run's programs printed: several tests read one program's.
_RUNS = {}


def program_env(work, **extra):
    """The environment of a program built in WORK: every test runs (no GTEST_FILTER of the caller's), its
    fixtures are its own, and THIMSY_DIR is this repository (the mods/ lists some tests check)."""
    return dict({"GTEST_FILTER": "", "NANO_TEST_FIXTURES": os.path.join(work, "test", "fixtures"),
                 "THIMSY_DIR": util.ROOT}, **extra)


def ran_whole(case, proc, source):
    """The program ended well, ran every TEST of its SOURCE (the text) and skipped only MAY_SKIP's."""
    case.assertOk(proc)
    case.assertNotIn("FAILED", proc.stdout)
    total = re.search(r"\n(\d+) tests, 0 failed\n$", proc.stdout)
    case.assertIsNotNone(total, proc.stdout[-2000:])
    case.assertEqual(int(total.group(1)), len(re.findall(r"^TEST(?:_F)?\(", source, re.M)), "tests run")
    skipped = set(re.findall(r"^\[  SKIPPED \] (\w+\.\w+)$", proc.stdout, re.M))
    case.assertEqual(sorted(skipped - set(MAY_SKIP)), [], "skipped tests")
    return proc


# What a program may be given here and still be the one tests/run.sh cxx ran: the multitap table is the same one
# there (nano/test/host/Makefile, UNIT_ENV), and TMPDIR only says where its scratch files go.
SAME_IN_CXX = {"THIMSY_MULTITAP_TABLE", "TMPDIR"}


def ran_in_cxx(test):
    """What Nano's unit program of TEST (its path) printed in tests/run.sh cxx, whose check-unit has just built it
    from the same nano/ files with the memory checks on, when THIMSY_NANO_UNIT_LOGS names its logs (tests/run.sh
    image-*, GitHub). None where it did not run there, or skipped a test that runs here (one not in MAY_SKIP):
    then it is built here, as ever. TEST: test/unit/<program>.cpp."""
    logs = os.environ.get("THIMSY_NANO_UNIT_LOGS")
    if not logs or not test.startswith("test/unit/") or not os.path.isdir(NANO_FILES):
        return None
    path = os.path.join(logs, os.path.basename(test).removesuffix(".cpp") + ".log")
    if not os.path.isfile(path):
        return None
    out = util.slurp(path, text=True)
    if set(re.findall(r"^\[  SKIPPED \] (\w+\.\w+)$", out, re.M)) - set(MAY_SKIP):
        return None
    return subprocess.CompletedProcess([path], 0, out, "")


def object_key(rel, texts, command):
    """What the object of REL is made from: COMMAND, its text and those of the files it includes, of TEXTS."""
    seen, todo = set(), [rel]
    while todo:
        name = todo.pop()
        if name in seen:
            continue
        seen.add(name)
        for inc in re.findall(r'^[ \t]*#[ \t]*include[ \t]*["<]([^">]+)[">]', texts[name], re.M):
            todo += [n for n in (os.path.normpath(os.path.join(os.path.dirname(name), inc)).replace(os.sep, "/"), inc)
                     if n in texts]
    return hashlib.sha256(repr((command, rel, [(n, texts[n]) for n in sorted(seen)])).encode("utf-8")).hexdigest()


def object_path(key):
    """The object KEY names, in the folder tests/parallel.py's processes share (THIMSY_TEST_OBJECTS), else in
    one of this run's own. Both go with the run."""
    if not _OBJECT_DIR:
        shared = os.environ.get("THIMSY_TEST_OBJECTS")
        if shared:
            _OBJECT_DIR.append(shared)
        else:
            _OBJECT_DIR.append(tempfile.mkdtemp(prefix="thimsy-nano-objects-"))
            atexit.register(util.rmtree, _OBJECT_DIR[0])
    return os.path.join(_OBJECT_DIR[0], key + ".o")


class HostTests(util.TestCase):
    def build_and_run(self, name):
        if name in _RUNS:
            return _RUNS[name]
        proc = ran_in_cxx(PROGRAMS[name][-1])
        if proc:
            _RUNS[name] = ran_whole(self, proc, nano_sources([PROGRAMS[name][-1]])[0])
            return _RUNS[name]
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        work = tempfile.mkdtemp(prefix="thimsy-nano-")
        try:
            files = []
            rels = [rel for rel in PROGRAMS[name] if rel]
            extra = list(PROGRAM_HEADERS.get(name, ()))
            for rel, text in zip(rels + extra, sources_or_skip(self, rels + extra, util.thimsy_patch(text=True))):
                dest = os.path.join(work, rel)
                os.makedirs(os.path.dirname(dest), exist_ok=True)
                with open(dest, "w", encoding="utf-8") as f:
                    f.write(text)
                if rel in rels:
                    files.append(dest)
            exe = os.path.join(work, name)
            objs = []
            if len(files) == 3:
                # The helper as Soong builds Nano (-Wall -Werror), with -Wextra on top; the test as the
                # unit test module builds it. A header-only helper comes with its test.
                self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-c", files[1],
                                        "-o", exe + ".o"], timeout=300))
                objs.append(exe + ".o")
            self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Werror"] + TEST_WARN + ["-I", GTEST, "-I", work,
                                    files[-1]] + objs + ["-o", exe], timeout=300))
            _RUNS[name] = ran_whole(self, util.run([exe], env=program_env(work), input=""),
                                    util.slurp(files[-1], text=True))
            return _RUNS[name]
        finally:
            util.rmtree(work)

    def build_and_run_multi(self, name):
        if not all(os.path.isfile(f"/usr/include/{h}") for h in ("openssl/sha.h", "openssl/md5.h", "zlib.h")):
            self.skipTest("OpenSSL's or zlib's headers aren't installed")
        helpers, test = MULTI[name]
        return self.build_and_run_sources(name, ENGINE_HEADERS + MULTI_HEADERS.get(name, ()), helpers, test,
                                          ["-lcrypto", "-lz"])

    def build_and_run_plain(self, name, libs=()):
        headers, helpers, test = PLAIN[name]
        return self.build_and_run_sources(name, headers, helpers, test, list(libs))

    def build_and_run_sources(self, name, headers, helpers, test, libs, data=(), deprecated=(), env_extra=None,
                              includes=(), flags=None):
        """The program NAME of HEADERS, HELPERS and TEST, linked with LIBS. DATA: folders of Nano's,
        copied from nano/ (without it, put in place from the patch with git apply, binary files too),
        the test reading them as its fixtures (NANO_TEST_FIXTURES), with BROWSER_MODE beside them.
        ENV_EXTRA: more environment variables for the test. DEPRECATED: sources that call OpenSSL functions OpenSSL 3 deprecates (BoringSSL keeps
        them), built with that warning off. INCLUDES: more stand-in folders, searched before
        FILEJOB_STUBS. FLAGS: more compiler flags per helper (its path). A program with an environment or
        stand-ins of its own is always built here: it runs otherwise than in tests/run.sh cxx."""
        key = (name, test, tuple(sorted((env_extra or {}).items())))
        if key in _RUNS:
            return _RUNS[key]
        _RUNS[key] = HostTests.run_sources(self, name, headers, helpers, test, libs, data, deprecated, env_extra,
                                           includes, flags)
        return _RUNS[key]

    def run_sources(self, name, headers, helpers, test, libs, data, deprecated, env_extra, includes, flags):
        proc = None if includes or set(env_extra or {}) - SAME_IN_CXX else ran_in_cxx(test)
        if proc:
            return ran_whole(self, proc, nano_sources([test])[0])
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        if data and not os.path.isdir(NANO_FILES) and not shutil.which("git"):
            self.skipTest("git isn't on PATH")
        rels = list(headers) + list(helpers) + [test]
        work = tempfile.mkdtemp(prefix="thimsy-nano-")
        try:
            patch = util.thimsy_patch(text=True)
            texts = dict(zip(rels, sources_or_skip(self, rels, patch)))
            for rel, text in texts.items():
                dest = os.path.join(work, rel)
                os.makedirs(os.path.dirname(dest), exist_ok=True)
                with open(dest, "w", encoding="utf-8") as f:
                    f.write(text)
            env = program_env(work)
            if data:
                tree = os.path.join(work, "data")
                nano = os.path.join(tree, NANO)
                if os.path.isdir(NANO_FILES):
                    for d in data:
                        shutil.copytree(os.path.join(NANO_FILES, d), os.path.join(nano, d))
                else:
                    os.makedirs(tree)
                    self.assertOk(util.run(["git", "apply", "--whitespace=nowarn"]
                                           + [f"--include={NANO}/{d}/*" for d in data]
                                           + [util.thimsy_patch_file(work)], cwd=tree, timeout=300))
                for d in data:
                    self.assertTrue(os.listdir(os.path.join(nano, d)), d)
                browser = arrangement.shipped_text(patch, BROWSER_MODE)
                self.assertIsNotNone(browser, BROWSER_MODE)
                os.makedirs(os.path.dirname(os.path.join(tree, BROWSER_MODE)))
                with open(os.path.join(tree, BROWSER_MODE), "w", encoding="utf-8") as f:
                    f.write(browser)
                env["NANO_TEST_FIXTURES"] = os.path.join(nano, "test", "fixtures")
            env.update(env_extra or {})
            objs = []
            for rel in helpers:
                extra = (["-Wno-deprecated-declarations"]
                         if rel == "NanoBiosCatalog.cpp" or rel in deprecated else [])
                extra += (flags or {}).get(rel, [])
                if rel == "NanoDeviceKeys.cpp" and "-Wno-missing-field-initializers" not in extra:
                    extra.append("-Wno-missing-field-initializers")   # its key table (no -Wextra in Soong)
                command = ([gxx, "-std=c++17", "-Wall", "-Wextra", "-Werror"] + extra
                           + [a for i in includes for a in ("-I", i)] + ["-I", FILEJOB_STUBS])
                key = object_key(rel, texts, command)
                if key not in _OBJECTS:
                    made = object_path(key)
                    if not os.path.isfile(made):
                        # Renamed into place whole: another process may be making or reading the same one.
                        part = "%s.%d" % (made, os.getpid())
                        self.assertOk(util.run(command + ["-I", work, "-c", os.path.join(work, rel),
                                                          "-o", part], timeout=300))
                        os.replace(part, made)
                    _OBJECTS[key] = made
                objs.append(_OBJECTS[key])
            exe = os.path.join(work, name)
            extra = ["-Wno-deprecated-declarations"] if test in deprecated else []
            self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Werror"] + TEST_WARN + extra
                                   + [a for i in includes for a in ("-I", i)]
                                   + ["-I", GTEST, "-I", FILEJOB_STUBS, "-I", work,
                                      "-I", os.path.join(work, "test", "unit"), os.path.join(work, test), NO_SYNC] + objs
                                   + libs + ["-pthread", "-o", exe], timeout=300))
            return ran_whole(self, util.run([exe], env=env, input="", timeout=300), texts[test])
        finally:
            util.rmtree(work)

    def test_filejob(self):
        """The copy engine end to end (all of test/e2e/NanoFileJob_e2e_test.cpp). Move Emulator Files
        (groupsApart): an emulator with no room, a folder that cannot be read, a file that does not
        copy or a setting that cannot be changed is left as it was and the others move, each named
        with why; games are left out and not counted; the room check counts only what is copied.
        The owner's card of test 42: Azahar's folder is the card's 3DS games folder, so it is on the
        card already and the move leaves it as it was; Azahar on internal storage moves only its own
        folders. A card that fills up part way, no emulator that copies, and a folder that is missing.
        Item sdmovegate: the bytes the modal shows end at the total, and a big file counts as it is
        written (a slow card is seen before its one file ends)."""
        proc = self.build_and_run_multi("filejob")
        for name in ("FileJob.MoveKeepsTheCardsCopyAndBacksUpTheOriginal", "FileJob.ACopyThatKeepsItsSourceStillRelocatesItsGroup",
                     "FileJob.ACopyThatKeepsItsSourceIsNotPointedAtWhenCancelled", "FileJob.SpaceCheckStopsBeforeAnythingIsCopied",
                     "EmuMove.NoRoomForOneEmulatorMovesTheOthers", "EmuMove.TheNextEmulatorStillGetsTheRoomOneLeft",
                     "EmuMove.WithoutGroupsApartNoRoomStillStopsEverything", "EmuMove.NoRoomForAnyLeavesEverythingAsItWas",
                     "EmuMove.AnUnreadableEmulatorFolderLeavesTheOthersToMove",
                     "EmuMove.AFileThatDoesNotCopyLeavesOnlyItsEmulator",
                     "EmuMove.AnEmulatorThatCannotBePointedAtTheCardKeepsItsFiles", "EmuMove.GamesAreLeftOutAndNotCounted",
                     "EmuMove.AzaharsFolderOnTheCardIsLeftThere", "EmuMove.AzaharMovesOnlyItsOwnFolders",
                     "EmuMove.TheCardFillingUpPartWayKeepsWhatDidNotCopy",
                     "EmuMove.NoEmulatorThatCopiesLeavesEverythingAsItWas", "EmuMove.AMissingFolderIsNamedAsMissing",
                     "EmuMove.AnEmulatorLeftOutMakesNoFoldersOnTheCard", "FileJob.MoveCountsItsBytes",
                     "FileJob.ABigFilesBytesCountAsTheyAreWritten",
                     "VolumeRoot.WhereACardOrAShareMountsIsNeverMade"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_bios_installer(self):
        """The BIOS installer (all of test/e2e/NanoBiosWorker_e2e_test.cpp, NanoBiosCatalog_test.cpp and
        NanoBiosUtil_test.cpp). Test 43's findings: a GameCube IPL Redump never verified is recognised by
        its header and goes to the region folders Dolphin reads (Brazil's MPAL one is NTSC to Dolphin);
        Dolphin's files/GC, a link to the card after Move Emulator Files to microSD (to /storage/<card>
        or, since sdcard-speed, to the card's own mount), gets its files on the card (none with the card
        out); a file with a known name and size but unknown contents, and
        loose GameCube font files, are named in the report; a known good IPL in place is not called
        unverified, and an unknown Brazil (MPAL) one goes to the NTSC folders; hakuX's dashboard, from a
        zip or a folder (the chosen folder itself too), goes to its emulated C: drive only when that has
        none (names merged in any case), from a folder only its own parts, its xboxdash.xbe last and
        only after all its other files; a lone xboxdash.xbe (in a zip too) or an HDD image is said, and
        Xbox files with no dashboard say what hakuX takes as one. A PS2 BIOS's companion is not also
        counted as unrecognised."""
        proc = self.build_and_run_multi("biosworker")
        for name in ("BiosE2e.FilesLandWhereEachEmulatorReadsThem", "BiosE2e.XboxDumpsUnderXemuNamesLandInHakuX",
                     "BiosE2e.ManifestRecordsWhatWentWhereAndReinstallPutsItBack",
                     "GcXboxE2e.AnyGameCubeIplIsRecognisedByItsHeader", "GcXboxE2e.APalIplGoesToEurOnly",
                     "GcXboxE2e.DolphinsMovedGcFolderGetsItsFilesOnTheCard",
                     "GcXboxE2e.AMovedGcFolderWithTheCardOutInstallsNothing",
                     "GcXboxE2e.DolphinsDirectGcLinkGetsItsFilesOnTheCard",
                     "GcXboxE2e.ADirectGcLinkWithTheCardOutInstallsNothing",
                     "GcXboxE2e.AKnownNameWithUnknownContentsIsSaid", "GcXboxE2e.DashboardZipGoesToHakuXsCDrive",
                     "GcXboxE2e.DashboardFolderAndWhatIsNotOne", "GcXboxE2e.DashboardLooseInTheChosenFolderTakesOnlyItsOwnParts",
                     "GcXboxE2e.ADashboardZipWithNoDataFolderIsSaid",
                     "GcXboxE2e.APartlyInstalledDashboardHasNoXbeAndIsNotCalledInstalled",
                     "GcXboxE2e.AKnownIplInPlaceIsNotCalledUnverified", "GcXboxE2e.AnUnknownMpalIplGoesToTheNtscFolders",
                     "GcXboxE2e.XboxFilesWithoutADashboardSaySo",
                     "SaturnE2e.TheBiosGoesToYabaSanshiro2AndItsSettingNamesTheRegionsFile",
                     "SaturnE2e.ADeviceInJapanTakesTheJapaneseFile", "SaturnE2e.AVersionNoteTheAppMadeIsKept",
                     "SaturnE2e.AChoiceMadeInTheAppIsKeptAndAGoneFileIsReplaced",
                     "SaturnE2e.TheSpareNameIsTakenWhenItIsAllThereIs", "SaturnE2e.WithoutTheAppNothingIsMadeForIt"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        proc = self.build_and_run_multi("bioscatalog")
        for name in ("BiosCatalog.FilesAreConsistent", "BiosCatalog.GameCubeIplsGoWhereDolphinTakesThem",
                     "BiosCatalog.XboxDashboardGoesToHakuXsCDrive", "BiosCatalog.SaturnFilesAlsoGoToYabaSanshiro2",
                     "BiosMatchers.GcIplHeader", "BiosMatchers.GcIplCheck",
                     "BiosMatchers.ZipDashboard", "BiosMatchers.ZipMemberRead", "BiosMatchers.HashFile"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        proc = self.build_and_run_multi("biosutil")
        for name in ("BiosUtil.CardMoveFolder", "BiosUtil.ThroughMoveLinks", "BiosUtil.WriteNewNeverReplaces",
                     # review53 (romseed53-7): a settings file Nano makes goes in only where none is, to the last step.
                     "AppFiles.CreateMakesAFileOnlyWhereNoneIs", "AppFiles.CreateRefusesWhereOnlyTheBackupIs",
                     "AppFiles.CreateMakesTheFolderAnAppNeverMade", "AppFiles.MoveIntoPlaceIfFreeNeverReplaces"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_button_map_readers(self):
        """The button map's per-emulator readers (all of test/unit/NanoButtonMapReaders_test.cpp, which
        only Soong's unit test module built before review44 round 1) on the fixture trees, the move
        links to the card's emulator folders in both forms included: /storage/<id>/emulator_config and
        the card's own mount, /mnt/media_rw/<id>/emulator_config, which sdcard-speed's links name, and
        never anything else (MoveLinksLeadOnlyToTheCardsEmulatorFolders). Since arcade44 also the arcade
        layouts over FinalBurn Neo, MAME and MAME 2003-Plus (ButtonMapArcade.*), MAME's own cfg included."""
        if not all(os.path.isfile(f"/usr/include/{h}") for h in ("openssl/sha.h", "openssl/md5.h", "zlib.h")):
            self.skipTest("OpenSSL's or zlib's headers aren't installed")
        proc = self.build_and_run_sources("readers", READERS_HEADERS, READERS_HELPERS,
                                          "test/unit/NanoButtonMapReaders_test.cpp", ["-lcrypto", "-lz"],
                                          data=READERS_DATA)
        for name in ("ButtonMapRead.MoveLinksLeadOnlyToTheCardsEmulatorFolders",
                     "ButtonMapRead.EveryReaderTextIsTranslatable", "ButtonMapReaders.EmptyAndJunkRoots",
                     "ButtonMapArcade.MameSf2ProfilesOnAndOff", "ButtonMapArcade.MameCfgOverTheLayout",
                     "ButtonMapArcade.ThimsysNamesInEachCore", "ButtonMapArcade.MameDefaultCfgButtonTheGameLacks",
                     "ButtonMapArcade.DeviceTypeFromAnOverride",
                     # xboxpad52: the virtual pad's triggers are axes only
                     "ButtonMapXboxPad.RetroArchTriggersAndStateHotkeysOnTheAxes",
                     "ButtonMapXboxPad.RetroArchLeftoverPinsOnTheVirtualPad", "ButtonMapXboxPad.DolphinAxisTokens",
                     "ButtonMapXboxPad.AzaharAxisAndLeftoverKey", "ButtonMapXboxPad.AzaharZlZrMovedToTheAxesByTheTriggerPins",
                     # azahar53: Azahar 2127's binds in config.ini of its user folder
                     "ButtonMapAzahar.Config2127IniIsRead", "ButtonMapAzahar.Config2127KeyAndAxisDirections",
                     "ButtonMapAzahar.Config2127NothingBoundAndBeforeTheFirstRun",
                     "ButtonMapAzahar.Config2127AsAzaharResavesIt",
                     # bmapsize56: Azahar's SharedPreferences past 1 MB (its game list) still lead to
                     # config.ini; a settings file that is there but unread is said so, never "not mapped"
                     "ButtonMapAzahar.PreferencesWithALargeGameListStillLeadToConfigIni",
                     "ButtonMapAzahar.UnreadPreferencesAreNotNotMapped", "ButtonMapRead.SettingsFilesPastOneMegabyte",
                     # bmapsize56 review: the owner's case (user folder on the card), and a link or a
                     # folder at a settings file's path is no file (never "could not be read")
                     "ButtonMapAzahar.CardTreeUserFolderWithALargeGameList",
                     "ButtonMapRead.LinkOrFolderAtASettingsFileIsNoFile",
                     "ButtonMapXboxPad.PpssppDefaultsUseTheTriggerAxes",
                     "ButtonMapXboxPad.EmulatorsThatPressTheKeyFromTheAxis",
                     # bmapyaba53: YabaSanshiro 2's keymap_v2.json (build 52 had no reader for it), and the
                     # context over an app started outside Nano after a Nano launch of another game.
                     "ButtonMapYabaSanshiro2.OwnersBeetleLayout", "ButtonMapYabaSanshiro2.ByPositionThroughGammapad",
                     "ButtonMapYabaSanshiro2.EarlierLayout", "ButtonMapYabaSanshiro2.NoFileGammapadGetsGenericXbox",
                     "ButtonMapYabaSanshiro2.NoFileRg405vSwapsFaces",
                     "ButtonMapYabaSanshiro2.BrokenJsonAndMissingKeyGiveLoadDefault",
                     "ButtonMapYabaSanshiro2.DuplicateCodeLaterKeyWins", "ButtonMapYabaSanshiro2.Unbound65535",
                     "ButtonMapYabaSanshiro2.StartXYZMenuChord", "ButtonMapYabaSanshiro2.OverTheGameHasAReader",
                     "ButtonMapYabaSanshiro2.NumbersPastInt64Clamp",
                     # wiictl53: Dolphin's Wii Remote through Thimsy's profiles (test/fixtures/dolphinwii), the
                     # GameSettings -> profile chain, Wii or GameCube by the disc, the expression forms, and the
                     # owner's unbound Wii Remote 1 as dimmed rows instead of a blank drawing.
                     "ButtonMapDolphin.WiiUnbound", "ButtonMapDolphin.WiiNunchuk", "ButtonMapDolphin.WiiSideways",
                     "ButtonMapDolphin.WiiUpright", "ButtonMapDolphin.WiiClassic", "ButtonMapDolphin.WiiSkywardSwordLayers",
                     "ButtonMapDolphin.WiiMarioGalaxyUprightToggle", "ButtonMapDolphin.WiiMetroidOtherMFirstPerson",
                     "ButtonMapDolphin.WiiMetroidPrime3Gestures", "ButtonMapDolphin.WiiGesturesGrip",
                     "ButtonMapDolphin.WiiPartySidewaysToggle", "ButtonMapDolphin.WiiProStreetStartsSideways",
                     "ButtonMapDolphin.WiiExciteTruckTurbo", "ButtonMapDolphin.WiiPointerAlwaysHiddenIsNoRow",
                     "ButtonMapLabels.WiiPartyTurnsTheRemote", "ButtonMapLabels.WiiProStreetLabels",
                     "ButtonMapDolphin.WiiSluggersSwing", "ButtonMapDolphin.WiiNunchukPlusPulls",
                     "ButtonMapDolphin.WiiProfileThroughGameSettings", "ButtonMapDolphin.WiiSourceNoneAndReal",
                     "ButtonMapDolphin.WiiGameCubePortView", "ButtonMapDolphin.DiscMagic",
                     "ButtonMapDolphin.ExpressionForms", "ButtonMapDolphin.EveryShippedProfileParses",
                     "ButtonMapDolphin.WiiMotionSensorRow",
                     # wiibmap53: per-game labels, Thimsy's Wii actions (games.json) and arcade names
                     "ButtonMapLabels.WiiMarioGalaxyActions", "ButtonMapLabels.WiiSluggersSwingSplit",
                     "ButtonMapLabels.WiiSkywardSwordSplit", "ButtonMapLabels.WiiTwilightPrincessDpad",
                     "ButtonMapLabels.WiiActionsOnlyForTheSameKindOfLayout", "ButtonMapLabels.UserLabelsWinAndSplit",
                     "ButtonMapLabels.UnknownGameIsNotEditable", "ButtonMapLabels.ActionOnAnUnboundControlIsIgnored",
                     "ButtonMapLabels.GameCubeRowsHaveTheirOwnIds", "ButtonMapLabels.ArcadeNamesAreDefaults",
                     "ButtonMapLabels.PpssppKeyFromTheDisc",
                     "ButtonMapLabels.DpadFoldsOnlyWithOneLabelAndNoLabelsChangeNothing"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_button_labels(self):
        """wiibmap53: per-game Button Map labels (all of test/unit/NanoButtonLabels_test.cpp): each game's key,
        a label's cleaning, the labels file (a damaged or newer file never written over, atomic 0600 writes,
        unknown fields kept), the order of the user's and Thimsy's labels and where the file is; and the
        edit mode's state machine (NanoButtonLabelEdit_test.cpp)."""
        if not all(os.path.isfile(f"/usr/include/{h}") for h in ("openssl/sha.h", "openssl/md5.h", "zlib.h")):
            self.skipTest("OpenSSL's or zlib's headers aren't installed")
        proc = self.build_and_run_sources("labels", READERS_HEADERS, READERS_HELPERS,
                                          "test/unit/NanoButtonLabels_test.cpp", ["-lcrypto", "-lz"],
                                          deprecated=("NanoButtonMapReaders.cpp",))
        for name in ("ButtonLabels.GameKeys", "ButtonLabels.CleanLabel", "ButtonLabels.GroupsAndPriority",
                     "ButtonLabels.Store", "ButtonLabels.UnknownFieldsKeptAndNewerAndDamagedFilesLeftAlone",
                     "ButtonLabels.ApplyEditOnText", "ButtonLabels.Path",
                     # the wiibmap53 review: an empty file is no file, no file made for nothing, one row's
                     # edit clears what would still show over it, a newer file not moved to the card
                     "ButtonLabels.EmptyFileIsNoFile", "ButtonLabels.NoFileMadeForNothing",
                     "ButtonLabels.RowEditsClearWhatWouldShow", "ButtonLabels.FileMovable",
                     # a label never on another game, nor an older one back after an edit
                     "ButtonLabels.GenericFileNamesGoByTheirFolder", "ButtonLabels.AnArchivesMemberIsTheArchive",
                     "ButtonLabels.LabelsSavedUnderAGenericNameStayTheirGames",
                     "ButtonLabels.LabelsSavedUnderAnOldSystemOrMemberStayTheirGames", "ButtonLabels.ItemKey",
                     "ButtonLabels.DoubledControlsAndGamesEditWhatIsShown",
                     "ButtonLabels.OneFileFromItsListAndFromAQuickResumeBoot",
                     "ButtonLabels.AnItemHasItsListsKeyWhereverItIsEdited",
                     "ButtonLabels.ASaveThatFailsKeepsTheFile"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        proc = self.build_and_run_plain("labeledit")
        for name in ("ButtonLabelEdit.SelectStopsAtTheEnds", "ButtonLabelEdit.RowCommands",
                     "ButtonLabelEdit.ResetAllAsksAndOpensOnNo", "ButtonLabelEdit.Taps",
                     "ButtonLabelEdit.SelectionKeptByControlAfterARebuild"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def build_and_run_bmap(self, name, test, data):
        if not all(os.path.isfile(f"/usr/include/{h}") for h in ("openssl/sha.h", "openssl/md5.h", "zlib.h")):
            self.skipTest("OpenSSL's or zlib's headers aren't installed")
        return self.build_and_run_sources(name, BMAP_HEADERS, BMAP_HELPERS, test, ["-lcrypto", "-lz"], data=data,
                                          deprecated=("NanoButtonMapReaders.cpp",), includes=(BMAP_STUBS,),
                                          flags=BMAP_FLAGS)

    def test_button_map_pad_model(self):
        """The button map's pad model (all of test/unit/NanoButtonMap_test.cpp, which only Soong's unit
        test module built before xboxpad52). xboxpad52: gammapad's virtual pad has the triggers as axes
        only, LTRIGGER/BRAKE and RTRIGGER/GAS with no key 104/105, Nano's BTN_TL2/BTN_TR2 kept
        (VirtualPadTriggersAreAxesOnly); persist.gammaos.gamepad.digital_triggers non-zero, read as
        gammapad reads it, brings the keys back, and only the default 045e:0b13 identity loses them
        (DigitalTriggersProperty); the hotkey settings' BUTTON_L2/BUTTON_R2 still name the triggers
        (TriggerNamesOnAnAxesOnlyPad). And its core (bmapyaba53): what the chord is over and build().
        YabaSanshiro 2 over its game is the Saturn; Nano's launch record (launch_system, launch_game)
        counts only for the app Nano launched (or another package of its emulator), so an app started
        outside Nano after a Nano launch of another game gets its own console. And the catalogue against
        what the image ships: its cores and arcade tables (mods/) and gammapad's browser keys."""
        proc = self.build_and_run_bmap("bmap", "test/unit/NanoButtonMap_test.cpp", BMAP_DATA)
        for name in ("ButtonMapPad.VirtualPadTriggersAreAxesOnly", "ButtonMapPad.DigitalTriggersProperty",
                     "ButtonMapSetting.TriggerNamesOnAnAxesOnlyPad", "ButtonMapPad.AxesHatAndTriggers",
                     "ButtonMapPad.SpecParsesTheCubesTable", "ButtonMapHotkeys.ChordRowsFollowTheProfileAndProperties",
                     "ButtonMapContext.OverAnApp", "ButtonMapContext.YabaSanshiro2IsTheSaturn",
                     "ButtonMapContext.StaleLaunchSystemIgnoredForOtherApp",
                     # wiibmap53 review: the labels' key from Game Options and over the game agree
                     "ButtonMapContext.LabelsKeyHasTheRomsOwnSystem", "ButtonMapContext.QuickMenuMapRow",
                     # these need THIMSY_DIR and BROWSER_MODE: a skip is not enough
                     "ButtonMapCatalog.EveryShippedCoreHasATable", "ButtonMapCatalog.EveryPerGameCoreHasAnArcadeTable",
                     "ButtonMapBrowser.CoversEveryCaseOfBrowserModeOnButton"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_button_map_held_direction(self):
        """A direction held in the button map ends where what it moves changes (all of
        test/unit/NanoButtonMapNav_test.cpp): Down held as Reset all's box opens does not move it to Yes, and
        a stick held through that acts again only once it came back."""
        if not all(os.path.isfile(f"/usr/include/{h}") for h in ("openssl/sha.h", "openssl/md5.h", "zlib.h")):
            self.skipTest("OpenSSL's or zlib's headers aren't installed")
        proc = self.build_and_run_sources(
            "bmapnav", BMAP_HEADERS + ("NanoButtonMapNav.h", "NanoButtonLabelEdit.h", "NanoConfirm.h"),
            BMAP_HELPERS + ("NanoButtonMapNav.cpp", "NanoButtonLabelEdit.cpp"), "test/unit/NanoButtonMapNav_test.cpp",
            ["-lcrypto", "-lz"], deprecated=("NanoButtonMapReaders.cpp",), includes=(BMAP_STUBS,), flags=BMAP_FLAGS)
        for name in ("ButtonMapNavDrop.TheResetBoxStaysOnNo", "ButtonMapNavDrop.AHeldStickWaitsUntilItComesBack",
                     "ButtonMapNavDrop.AStickAtRestDoesNotWait"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_button_map_nano_pads(self):
        """Nano's own pads in the button map (all of test/unit/NanoButtonMapNano_test.cpp): the built-in
        pad's table, the model per device, the chord keys PhoneWindowManager and Nano take (the devkeys
        cases), the hotkeys that take a button from the map, and the map over apps with no game."""
        proc = self.build_and_run_bmap("bmapnano", "test/unit/NanoButtonMapNano_test.cpp", BMAP_DATA)
        for name in ("ButtonMapPads.TableIsTheBuiltInPad", "ButtonMapPads.ModelPerDevice",
                     "ButtonMapPads.ChordKeycodeSameCasesAsPhoneWindowManager", "ButtonMapPads.ChordEvdevForNano",
                     "ButtonMapTake.FollowsGammapadAndTheSwap", "ButtonMapOverApp.StandalonesBrowsersAndTheRest"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_appfiles(self):
        """Where a move takes an emulator's files from (all of test/unit/NanoAppFiles_test.cpp): the
        volume of every spelling of a folder (/storage/<id>, /mnt/media_rw/<id>, a folder picked through
        Android), a card id in any case, whether a folder is on the card a move goes to (left there) or
        in its emulator_config (moved before), Azahar's own folders and each emulator's game extensions."""
        proc = self.build_and_run_multi("appfiles")
        for name in ("SdSourceRoot.AcceptsEverySpellingOfSharedStorageAndCards", "SdVolume.EverySpellingOfACard",
                     "SdVolume.SameVolume", "SdVolume.AFakeRootsCard", "SdCardPlace.AFolderOnTheCardIsLeftThere",
                     "SdCardPlace.AFakeRootsCard", "AzaharMove.OnlyItsOwnFolders",
                     "AzaharMove.GameExtensions"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_hakux_setup(self):
        """hakuX's ROM folders (all of test/unit/NanoHakuxSetup_test.cpp; drives52): a folder of internal storage
        or a card by any name a user gives one (spaces, its own case: the RG Cube's "Roms/Microsoft Xbox"), in
        ROMs or outside it, never ".", "..", a control character, ':', '|' or '\\', nor in a folder system_server
        never gives; its URI and back; which folders are given and taken; settings hakuX changed while a folder
        was being given are never written over."""
        proc = self.build_and_run_multi("hakuxsetup")
        for name in ("HakuxSetup.FolderOf", "HakuxSetup.LongFolderNamesAndTheCubesCardAreGiven", "HakuxSetup.Uris",
                     "HakuxSetup.FolderOfAFolderOutsideRoms", "HakuxSync.AChosenFolderOutsideRomsIsGiven",
                     "HakuxSync.AFolderOnTheCardsRootIsFollowed",
                     "HakuxSync.SettingsChangedWhileAFolderIsGivenAreKept"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertNotIn("[  FAILED  ]", proc.stdout)

    def test_malisx2_upgrade(self):
        """Owner 2026-12-16, "update to the latest MaliSX2" (all of test/unit/NanoMaliSx2Upgrade_test.cpp): an install
        updated from an earlier build has its MaliSX2 0.6.1 (or ARMSX2's 0.4.0) moved to the image's 0.7.1 in place:
        Dolphin's driver (GFX.ini untouched, a pick of the system driver kept), ARMSX2's folders under their old
        names (so the picks that name them keep working), hakuX's list and the driver in use when it came from that
        package, and the copy in /sdcard/GPU Drivers. A fresh install has nothing to move; a driver the user chose
        (PanVK, a MaliSX2 release Thimsy never shipped, a zip of the same name with other contents, their own build
        of an earlier release with that release's meta.json) is left; a
        second run changes nothing; a running app (Dolphin, ARMSX2 or hakuX) is left for the next run; a game
        starting stops the run before its next write; a run cut off part way is finished and the temp files it left
        are removed (only appFileWrite's for the driver's files); a write that fails is tried again; hakuX's driver in
        use is moved only with the new zip in its list (copied there when the list's old zip was missing or not
        Thimsy's; left when another malisx2-0.7.1.zip is there); a 0.4.0 zip in /sdcard/GPU Drivers is replaced;
        the three real releases' meta.json texts parse and match the CRC-32s in the release table."""
        proc = self.build_and_run_multi("malisx2up")
        for name in ("MaliSx2Meta.VersionOnlyOfMaliSx2sOwnMeta", "MaliSx2Meta.EarlierReleasesAreThimsysShippedOnes",
                     "MaliSx2Package.TheImagesOneNewRelease", "MaliSx2Upgrade.FreshInstallHasNothingToMove",
                     "MaliSx2Upgrade.DolphinsThimsyDriverMovesInPlaceAndStaysPicked",
                     "MaliSx2Upgrade.DolphinTheUsersChoiceStays",
                     "MaliSx2Upgrade.Armsx2ThimsyFoldersMoveInPlaceKeepingTheirNames",
                     "MaliSx2Upgrade.HakuxListAndTheDriverInUse", "MaliSx2Upgrade.HakuxOnAnotherDriverKeepsIt",
                     "MaliSx2Upgrade.GpuDriversCopyIsReplaced", "MaliSx2Upgrade.ASecondRunChangesNothing",
                     "MaliSx2Upgrade.ARunningAppIsLeftForTheNextRun", "MaliSx2Upgrade.ARunCutOffPartWayIsFinished",
                     "MaliSx2Upgrade.AWriteThatFailsIsTriedAgain", "MaliSx2Meta.RealReleasesMetaText",
                     "MaliSx2Meta.LeftoverTempNames", "MaliSx2Upgrade.LeftoverTempFilesAreRemoved",
                     "MaliSx2Upgrade.Armsx2RunningIsLeftForTheNextRun", "MaliSx2Upgrade.GpuDriversOlderZipIsReplaced",
                     "MaliSx2Upgrade.AGameStartingStopsTheRun",
                     "MaliSx2Upgrade.HakuxInUseMovesOnlyWithTheNewZipInItsList",
                     "MaliSx2Upgrade.AUsersOwnBuildOfAnEarlierReleaseStays"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertNotIn("[  FAILED  ]", proc.stdout)

    def test_malisx2_upgrade_runs_at_home_start(self):
        """The move runs when the home starts and each time the overlay home is back at the home after a game
        (review of malisx2up53: the overlay process starts at the first game launch and stays the home until
        reboot), beside hakuX's folders and the ROM-folder seeding, with Nano's restorecon and running-app check;
        it never starts while a game is starting (app_launched) and a run stops writing when one starts; Soong
        builds it into Nano and its unit tests."""
        patch = util.thimsy_patch(text=True)
        menu = nano_side(patch, "NanoMenu.cpp")
        self.assertIn('#include "NanoMaliSx2Upgrade.h"', menu)
        self.assertIn("    hakuxFoldersFollow();\n    romSeedFollow();\n    malisx2up::maliSx2UpgradeFollow();",
                      menu)
        # Back at the home in the overlay (app_launched 1 -> 0): the same three.
        self.assertIn("            if (mOverlayMode && sAlPrev && !sAlVal) {\n                hakuxFoldersFollow();\n"
                      "                romSeedFollow();\n                malisx2up::maliSx2UpgradeFollow();\n"
                      "                nanoseam::apps::refreshImageApps();\n            }\n",
                      menu)
        # owner54-7's refresh through the Apps seam (CU-SYNC56-5): the firmware's answer is NanoMenuAppRefresh's.
        self.assertIn("    nanoseam::apps::refreshImageApps();  // owner54-7", menu)
        self.assertNotIn("nanoapprefresh::", menu)
        glue = arrangement.shipped_text(patch, f"{NANO}/NanoMenuMaliSx2.cpp")
        self.assertIsNotNone(glue)
        for want in ("nanohakux::packageRunning(pkg)", "runArgv(args, out, timeoutMs)", "isPrimaryStorageReady()",
                     "nanoThreadNormalPriority();", "if (sBusy || sSettled || sFailures >= kMaxFailures) return;",
                     'return property_get_bool("sys.gammaos.nano.app_launched", false);',
                     "if (gameStarting()) return;", "env.stop = gameStarting;"):
            self.assertIn(want, glue)
        bp = SdAdoptWiring.added(patch, "Android.bp")
        self.assertEqual(bp.count('"NanoMaliSx2Upgrade.cpp"'), 2)   # gammaos-nano and gammaos_nano_unit_tests
        self.assertEqual(bp.count('"NanoMenuMaliSx2.cpp"'), 1)

    def test_drives_served(self):
        """The wait for the drives (NanoSystemsHeal drivesServed / driveNotServed; drives52): a drive named like a
        volume, or anything mounted under /mnt/media_rw, is waited for until apps see it; the RG Cube's bare
        vendor folder (usbdisk) is not, so the ROM-folder seeding, hakuX's folders and the split-folder repair
        run there."""
        proc = self.build_and_run_plain("systemsheal")
        for name in ("NanoSystemsSplitHeal.DrivesServed", "NanoSystemsSplitHeal.BareVendorMountPointIsNoDrive"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertNotIn("[  FAILED  ]", proc.stdout)

    def test_romseed(self):
        """Item romseed49 (all of test/unit/NanoRomSeed_test.cpp): which folders each emulator is seeded with
        (a system's folders on a mounted volume, each once, internal storage first; RetroArch one start
        folder), and what each settings file becomes: ARMSX2's romsDirs list, Dolphin's ISOPaths, RetroArch's
        file browser folder, Azahar's game folder, WatermelonDS's and SeedlessDS's folder sets. The user's
        entries stay byte for byte, nothing is added twice, a single folder setting the user has is not
        changed, and a file that is not what it should be is left alone. The sync grants first, copies the
        original once, writes only while the emulator is not running and never creates a settings file."""
        proc = self.build_and_run_plain("romseed")
        for name in ("RomSeedFolders.SpellingsOfOneFolder", "RomSeedFolders.RefusedPlaces",
                     "RomSeedPlan.FoldersOfTheSystemsEachEmulatorPlays", "RomSeedPlan.RetroArchGetsTheRomsFolderOrTheOneTheyShare",
                     "RomSeedArmsx2.AddsToTheListAndKeepsTheUsersFolders", "RomSeedArmsx2.NoListYet",
                     "RomSeedDolphin.AppendsAfterTheUsersPaths", "RomSeedDolphin.GapsAndLineEnds",
                     "RomSeedRetroarch.StartFolderOnlyWhileUnset", "RomSeedAzahar.GameFolderOnlyWhileEmpty",
                     "RomSeedSets.WatermelonAndSeedless", "RomSeedSync.SeedsGrantsBacksUpAndIsIdempotent",
                     "RomSeedSync.AnEmulatorThatRunsIsLeftAndTriedAgain", "RomSeedSync.NothingIsWrittenWhenAStepFails",
                     "RomSeedSync.NotInstalledNoFileAndBadFiles",
                     "RomSeedPlan.MakesTheSystemsFolderOnAFreshInstall", "RomSeedJoey64.AddsToTheSetAndKeepsEveryOtherSetting",
                     "RomSeedJoey64.FilesItDoesNotUnderstandAreLeftAlone", "RomSeedSync.Joey64GetsItsNewFolderAndTheGrant",
                     "RomSeedFolders.VolumeOfAPath", "RomSeedPlan.MakesTheFolderOnlyWhereTheRomsAreKept",
                     "RomSeedPlan.MakesNoInternalFolderForALibraryOfferedElsewhere",
                     "RomSeedFlycast.ContentPathOnlyWhileEmpty", "RomSeedFlycast.ThePlayersFoldersAreNeverTouched",
                     "RomSeedFlycast.KeyOrSectionMissingAndLineEnds",
                     "RomSeedSync.FlycastGetsItsContentPathFromItsOwnEmuCfg",
                     "RomSeedSync.FlycastWithAFolderOfTheirsIsLeftAlone", "RomSeedPlan.FlycastPlaysEverySystemAssignedToIt",
                     # romseed53: every emulator that can play a system, PPSSPP, RetroArch's launch config, grants
                     # given again to a reinstalled emulator.
                     "RomSeedSeeders.ThePlayerThenEveryOtherEmulatorThatCanPlayIt",
                     "RomSeedPlan.EveryEmulatorOfASystemGetsItsFolders",
                     "RomSeedPpsspp.TheOwnersFileGetsTheFolderPinnedAndOpened", "RomSeedPpsspp.AFolderThePlayerBrowsedToStays",
                     "RomSeedPpsspp.PpssppsOwnDefaultPlacesCountAsUnset", "RomSeedPpsspp.PinsInAnySpellingGapsAndLineEnds",
                     "RomSeedPpsspp.FilesItDoesNotUnderstandAreLeftAlone", "RomSeedSync.PpssppIsSeededInTheIniOnItsMemoryStick",
                     "RomSeedSync.RetroarchSeedsEveryConfigItsLaunchesUse",
                     "RomSeedSync.AnEmulatorWithoutItsGrantsIsGivenItsListedFoldersAgain", "RomSeedWriters.TheTable",
                     # romseed53 review: grants read from urigrants.xml, ES-DE's folder first, non-player emulators
                     # never opened do not hold the run open, a single setting records only what it took.
                     "RomSeedGrants.PersistedGrantsOfAPackage", "RomSeedPlan.TheFolderInEsdesRomFolderComesFirst",
                     "RomSeedSync.OnlyAPlayersMissingSettingsHoldTheRunOpen",
                     "RomSeedSync.ASingleSettingRecordsOnlyWhatItTook",
                     # romseed53-3: M64Plus FZ, a library writer: its N64 folders granted, then its library.
                     "RomSeedSync.M64PlusGetsItsFoldersGrantedThenItsLibrary", "RomSeedPlan.M64PlusGetsTheN64Folders",
                     # romseed53-7 (owner 2026-12-16: "seedless library is no preseeded", "yabasanshiro's game
                     # library is not preseeded"): SeedlessDS's library file and YabaSanshiro 2's game folders,
                     # made when the app has none; the owner's own rom_library.xml kept exactly; the version note.
                     "RomSeedYaba2.FoldersAddedAtTheEndTheAppsAndTheUsersKept",
                     "RomSeedYaba2.FilesItDoesNotUnderstandAreLeftAlone", "RomSeedYaba2.VersionNoteOnlyWhileUnset",
                     "RomSeedSync.SeedlessNeverOpenedGetsItsLibraryFile", "RomSeedSync.SeedlessKeepsTheOwnersFolders",
                     "RomSeedSync.SeedlessDataClearedGetsItsFoldersAgainAUserRemovalStays",
                     "RomSeedSync.SeedlessRunningOrUnreadableIsLeftAlone",
                     "RomSeedSync.YabaNeverOpenedGetsItsFoldersAndItsVersionNote",
                     "RomSeedSync.YabaKeepsTheUsersFoldersAndSettings",
                     "RomSeedSync.YabaWithoutItsVersionNoteGetsItFirstOrNothing", "RomSeedSync.YabaRunningIsLeftAlone",
                     "RomSeedPlan.YabaGetsTheSaturnFolders", "RomSeedSets.WatermelonAndSeedless",
                     "RomSeedSync.OnlyAPlayersMissingSettingsHoldTheRunOpen",
                     # PR 160: a folder Nano could not record is not done.
                     "RomSeedSync.AFolderNotRecordedIsNotDone", "RomSeedSync.M64PlusWaitsForNanosRecord"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertNotIn("[  FAILED  ]", proc.stdout)

    def test_m64library(self):
        """romseed53-3, option (b) (owner 2026-12-16: "it takes too long. The mupen64 fz should be preseeded
        without relying on the emulator to scan and download box art"): Nano writes M64Plus FZ's library,
        files/romInfoCache.cfg, itself (all of test/unit/NanoM64Library_test.cpp). The header and the MD5 as
        the app computes them for .z64, .v64 and .n64 files and zipped ROMs; the cache that reads a file once;
        the owner's own romInfoCache.cfg read as the app reads it and kept byte for byte; Nano's sections
        follow their files and keep what the app added (lastPlayed), a section the app or the user changed is
        theirs, one the app removed is never added back, one whose file is gone goes; covers copied from what
        is on the device only, one the app downloaded kept; nothing while the app runs or a game is in front."""
        if not os.path.isfile("/usr/include/zlib.h"):
            self.skipTest("zlib's headers aren't installed")
        proc = self.build_and_run_plain("m64library", libs=("-lz",))
        for name in ("M64Header.TheSameGameInEveryByteOrder", "M64Header.CountryCodesAsTheAppWritesThem",
                     "M64Header.NamesAsJavaReadsThem", "M64Header.DisksShortFilesAndOthers",
                     "M64Scan.RomFilesZipsAndTheRest", "M64Scan.ZippedRoms", "M64Scan.StopsWhenAGameComesToTheFront",
                     "M64Cache.ReadBackAsWritten", "M64Cfg.TheOwnersFileAsTheAppReadsIt",
                     "M64Cfg.ValuesAndLinesTheReaderStopsAt", "M64Names.FromEsdeOrTheFileName",
                     "M64Merge.NewGamesJoinTheOwnersAndTheirsAreKept",
                     "M64Merge.NanosSectionsFollowTheFileAndKeepWhatTheAppAdded",
                     "M64Merge.WhatTheAppRemovedStaysRemovedAndGoneFilesGo", "M64Merge.ZippedGamesAndRecords",
                     "M64Run.AFreshInstallGetsEveryGameNamedWithItsCover",
                     "M64Run.TheOwnersLibraryKeepsItsGamesAndANewRomJoins", "M64Run.NotWhileTheAppRunsOrAGameIsInFront",
                     "M64Run.ACardThatIsOutKeepsItsGamesAndAFileTheAppCannotReadIsLeftAlone",
                     "M64Run.CoversTheAppDownloadedAreKept",
                     # review53 m64seed53: one save folder from Nano's start and the app's list; an independent
                     # MD5 reference; a library that cannot be read; a file that cannot be read now; several of
                     # Nano's games gone at once; the pending record; a section the app took over.
                     "M64Header.Md5sAnIndependentReferenceWorkedOut",
                     "M64SaveFolder.TheSameFolderFromNanoAndFromTheAppsList",
                     "M64Merge.SeveralOfNanosGamesGoneAtOnceAreAddedAgain",
                     "M64Merge.ASectionTheAppTookOverLetsNanosCoverGoOnlyWhenItNamesAnother",
                     "M64Merge.APendingRecordAfterAWriteThatDidOrDidNotHappen",
                     "M64Run.ALibraryThatIsThereButCannotBeReadIsNeverWrittenOver",
                     "M64Run.StillAsReadTellsAbsentFromUnreadable", "M64Run.AFileThatCannotBeReadNowKeepsItsGame",
                     "M64Run.NanoStoppedBetweenTheLibraryAndItsRecordLosesNothing",
                     # The review of PR 160: nothing of the user's is lost or comes back (a cover put over Nano's
                     # copy, a game removed in the app, a card that shows nothing now, the app started meanwhile).
                     "M64Scan.ADamagedRomInAZipIsLeftToTheApp", "M64Scan.AFileTooBigForAGameIsNotReadToItsEnd",
                     "M64Scan.ZippedNamesTheAppWouldReadAsAnotherAreLeftToIt",
                     "M64Cache.AnEntryNameWithALineBreakIsReadAgain",
                     "M64Merge.WhatAnEarlierBuildRecordedIsStillKnown",
                     "M64Merge.AGameOfTheAppsOwnTheUserRemovedStaysOut",
                     "M64Merge.SeveralGamesRemovedTwiceStayRemoved",
                     "M64Merge.ACoverALaterSectionOfTheSameGameNamesStays",
                     "M64Merge.TheSameFileUnderAnotherGrantIsNotAddedTwice",
                     "M64Run.TheAppStartedWhileACoverIsCopiedKeepsItsLibrary",
                     "M64Run.AGameLostToTheAppStartingDuringTheWriteIsAddedAgain",
                     "M64Run.AGameRemovedAfterAnUpdateThatFailedStaysRemoved",
                     "M64Run.AGameWhoseRemovalFailedGoesAtTheNextRun",
                     "M64Run.AFolderThatCannotBeOpenedKeepsItsGames",
                     "M64Run.ACardThatShowsNothingForAMomentKeepsItsGames",
                     "M64Run.AZipThatCannotBeReadAnyMoreKeepsItsGame",
                     "M64Run.AZipWithADamagedRomKeepsTheGamesListedFromIt", "M64Run.ACoverPutOverNanosCopyIsKept",
                     "M64Run.ACopyOfAGameDoesNotMoveItsSaveFolder",
                     "M64Run.AGameWithNoHeaderNameKeepsItsSaveFolderWhenItsTitleChanges",
                     "M64Run.TheRomsOfOneZipAreNamedEachByItsOwnName"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertNotIn("[  FAILED  ]", proc.stdout)

    def test_sdadopt(self):
        """A card's ES-DE folder used whatever the moves do (all of test/unit/NanoSdAdopt_test.cpp): a
        damaged file is set aside beside itself (index.json.damaged-<date>), never over another; Nano's
        item files merge with the card's, the card's entries winning; a damaged index is set aside and
        started again, one only unread (the card going out) is kept, and the titles' names.json the same,
        once when two Nano processes load it. Keep ES-DE on the microSD card
        waits for its card, is done once (or each time the card comes back after a failed move), and
        setup and the home use the card's folder as it is when their move does not go through; a
        cancel is never tried again. A device set up before build 43 takes its card's folder as it is.
        The owner's card of test 42 (damaged index, empty names, the Roms systems): build 43 takes it
        by itself, nothing moved, and nothing on it is written over. A safety copy (WatermelonDS's
        layouts.json.bak) never goes over an earlier one that holds something else."""
        proc = self.build_and_run_plain("sdadopt")
        for name in ("SdAdopt.ButtonLabelsMergeByGame",   # wiibmap53
                     "SdAdopt.EntriesOfOneNameAndTwoGamesAreBothKept",
                     "SdAdopt.SetAsideNameIsBesideTheFile", "SdAdopt.SetAsideKeepsTheBytesAndNeverWritesOverAFile",
                     "SdAdopt.SetAsideLeavesWhatIsNotAFile", "SdAdopt.SetAsideIfSameLeavesAFileWrittenSince",
                     "SdAdopt.MergeKeepsTheCardsEntries", "SdAdopt.ADamagedCardCopyIsNotMerged", "SdAdopt.IndexVerdict",
                     "SdAdopt.SetupUsesTheCardsFolderWhenItsMoveFails", "SdAdopt.TheChoiceWaitsForItsCard",
                     "SdAdopt.ADeviceSetUpBeforeTakesOnlyACardOfNanosStore",
                     "SdAdopt.AHomeMoveThatDoesNotGoThroughUsesTheCardsFolder", "SdAdopt.OwnersCardOfTest42",
                     "SdAdopt.AMoveThatFailsIsTriedAgainWhenTheCardComesBack",
                     "SdAdopt.KeepNameNeverWritesOverAnEarlierCopy",
                     "SdAdopt.ADamagedNamesFileIsSetAsideAndTitlesCanBeSaved",
                     "SdAdopt.ANamesFileThatReadsIsLeftAsItIs", "SdAdopt.ANamesFileThatCannotBeReadNowIsKept",
                     "SdAdopt.ADamagedNamesFileThatCannotBeSetAsideIsKept",
                     "SdAdopt.TwoNanosSetADamagedNamesFileAsideOnce"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_prompt(self):
        """Nano mode's pop-ups (all of test/unit/NanoPrompt_test.cpp): the request and its checks, the
        replies, Allow only by a fresh press after arming with focus starting on Deny, B and timeouts
        deny, and the layout at 640x480 with the longest values (nano_systemui_plan.md 5.2.5). Phases 2-5:
        the USB permission request (a real package name, no box), Battery Saver's Turn on pressed as Allow,
        the brightness bar (steps, no grant), one button and a bar in the layout, and the banners (their
        property and file, one at a time with a 2 s gap, duplicates dropped, long toasts cut)."""
        proc = self.build_and_run_plain("prompt")
        for name in ("Prompt.RefusesABadRequest", "Prompt.UntrustedTextIsCleanedAndCut",
                     "Prompt.AllowNeedsAPressAndReleaseAfterArming", "Prompt.BAndDenyAnswerAtOnce",
                     "Prompt.TouchNeedsPressAndLiftAfterArming", "Prompt.ArmingAndExpiry",
                     "Prompt.LayoutFits640x480WithLongestValues", "Prompt.LongValuesAreCutFirst",
                     "Prompt.RepliesFitTheProperty", "Prompt.OnlyANanoProcessOwnsThePopUps",
                     "Prompt.ReadsAUsbPermissionRequest", "Prompt.ReadsBatterySaverAndBrightness",
                     "Prompt.ReadsTheBatterySaverSchedule", "Prompt.TheBrightnessBarByTouch",
                     "Prompt.TurnOnNeedsTheSamePressAsAllow", "Prompt.TheBrightnessBarStepsAndCloses",
                     "Prompt.OneButtonAndABar", "Prompt.UsbPermissionFits640x480WithLongestValues",
                     "Prompt.ReadsBanners", "Prompt.OneBannerAtATime", "Prompt.BannersFitAndLongToastsAreCut"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_launch(self):
        """Game launches (all of test/unit/NanoLaunch_test.cpp; NanoLaunch.cpp and the test as the
        patch leaves them): every bundled launch template through the intent builders, shell and
        intent-file quoting, the Storage Access Framework URIs, Recently Played records and launch
        IDs. Needs an AOSP tree (AOSP=) for NanoJson, which the patch only changes, and the launch
        templates (ps3xmb/daijishou): skipped without one. The disk spelling tests of item dolfix
        don't need either and run in test_launch_disk_spelling."""
        templates = os.path.join(util.AOSP, NANO, "ps3xmb", "daijishou")
        if not os.path.isdir(templates):
            self.skipTest(f"no AOSP tree with Nano's launch templates at {util.AOSP}")
        proc = self.build_and_run_sources(
            "launch", ("NanoJson.h", "NanoLaunch.h", "platform/seams/StorageNames.h", "test/unit/nano_test_fs.h", "test/unit/nano_test_util.h"),
            ("NanoJson.cpp", "NanoLaunch.cpp", "platform/firmware/StorageNames.cpp"), "test/unit/NanoLaunch_test.cpp", [],
            env_extra={"NANO_DAIJISHOU_DIR": templates})
        for name in ("NanoLaunchUri.SafSubfoldersAndVolumes", "NanoLaunchEquivalence.BundledTemplatesFound",
                     "NanoLaunchFileId.ScummvmTemplatePassesTheId"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_open_app_itself(self):
        """Item flycastapp52-1 (all of test/unit/NanoAppLaunch_test.cpp, with NanoLaunch.cpp as the patch
        leaves it; no AOSP tree needed): opening an app itself is started by the component its games are
        started with where the app has an entry (Flycast: the MainActivity alias), as an intent file and as
        the shell lookup the overlay and the second screen use; every other app keeps the lookup of its
        launcher activity."""
        proc = self.build_and_run_plain("applaunch")
        for name in ("NanoPlainApp.FlycastIsOpenedByTheComponentItsGamesUse", "NanoPlainApp.OtherAppsKeepTheLauncherLookup",
                     "NanoPlainApp.TheShellCommandNamesTheComponentWithoutALookup",
                     "NanoPlainApp.TheStartCommandStartsWhatTheLookupNames",
                     # review52: a YabaSanshiro 2 choice saved before build 52 takes FileNameEx where it is read.
                     "NanoYaba2Intent.AnOldFreeAppChoiceTakesFileNameEx", "NanoYaba2Intent.TheProAppAndOtherEmulatorsStay"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertRegex(proc.stdout, r"\n6 tests, 0 failed\n$")

    def test_launch_disk_spelling(self):
        """Item dolfix (all of test/unit/NanoLaunchDisk_test.cpp, with NanoLaunch.cpp as the patch
        leaves it; no AOSP tree needed, so every tests/run.sh quick runs it): a game's URI spells its
        folders as the volume lists them (the owner's card: "ROMs/gamecube" is "Roms/GameCube"), the
        exact name first, the file name as given, and from the first folder that can't be found the
        rest as given; the volume part of a path (internal storage, /storage/<card>/,
        /mnt/media_rw/<card>/) is never touched."""
        proc = self.build_and_run_plain("launchdisk")
        for name in ("NanoLaunchUri.VolumePrefixLength", "NanoLaunchUri.DiskSpellingFollowsTheFolders",
                     "NanoLaunchUri.DiskSpellingPrefersTheExactName"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertRegex(proc.stdout, r"\n3 tests, 0 failed\n$")

    def test_launches_spell_folders_as_the_volume(self):
        """Item dolfix: every game launch that hands an app a content URI (the home screen's list and
        Recently Played, and the overlay's) builds it from diskSpelling of the game's path. The whole
        files where an AOSP tree has them as the patch leaves them, else the patch's sections of them
        (each call is in one)."""
        patch = util.thimsy_patch(text=True)
        calls = []
        for rel in ("NanoMenuXmb.cpp", "NanoMenuOverlay.cpp", "NanoMenu.cpp", "NanoMenuPS3Menu.cpp"):
            text = (arrangement.shipped_text(patch, f"{NANO}/{rel}")
                    or arrangement.section_post(patch, f"{NANO}/{rel}") or "")
            calls += [(rel, m) for m in re.findall(r"safContentUri\(([^;]*)\);", text)]
        self.assertEqual(len(calls), 3, calls)
        for rel, args in calls:
            self.assertTrue(args.startswith("nanolaunch::diskSpelling("), (rel, args))

    def test_discs(self):
        """Multi-disc games (all of test/unit/NanoDiscs_test.cpp): an .m3u's discs in order, whatever
        the playlist holds (a byte order mark, CR LF, blank and # lines, ./ and ../, Windows separators,
        absolute lines), each with the playlist's own path prefix and as RetroArch's cores name it;
        RetroArch's save folder and disc index file (<save folder>/<name>.ldci, its 0-based
        image_index, a disc named as RetroArch named its folder after a game) with the shipped
        retroarch.cfg and others; Nano's own record of the last disc, one key for every spelling of a
        path, capped, with the time of each; the disc the chooser starts on (the newer of RetroArch's file
        and Nano's record)."""
        proc = self.build_and_run_plain("discs", ["-lz"])   # the states are RZIP (zlib)
        for name in ("Discs.PlaylistByExtension", "Discs.ExtensionListsAcceptTheFile", "Discs.ParsesEveryKindOfLine",
                     "Discs.KeepsThePlaylistsPrefix", "Discs.AnEmptyOrOneDiscPlaylist", "Discs.ReadsThePlaylistFile",
                     "Discs.SaveFolderAsRetroArchRedirectsIt", "Discs.DiscIndexFileRoundTrip",
                     "Discs.DiscIndexPathFollowsRetroArchsSpelling",
                     "Discs.RecordKeysAreOneForEverySpelling", "Discs.RecordKeepsEachPlaylistsDisc",
                     "Discs.RecordIsCapped", "Discs.RecordFile", "Discs.PreselectTheNewerOfRetroArchAndNano",
                     "Discs.RecordKeepsWhenEachDiscWasRecorded", "Discs.StateFolderAndPaths",
                     "Discs.StashNamesKeepAutoLast", "Discs.StateDiscFromRecordAndDiscIndexFile",
                     "Discs.StateContentOfRzipAndOfOtherFiles", "Discs.StateContentIsBounded",
                     "Discs.StateNamesItsDiscByTheDiscFilePath", "Discs.StateFileDiscReadsTheFile",
                     "Discs.StatePlanTable", "Discs.SwapStateRenamesAndNeverDeletes",
                     "Discs.SwapStateTrustsWhatTheStateHolds", "Discs.SwapStateDoesNotRestoreAStashHoldingAnotherDisc", "Discs.SwapStateNeverOverwritesARelabelledOrAPutAsideState",
                     "Discs.SwapStateMovesAStateOfAnotherDiscOutOfThePlaceItTakes",
                     "Discs.RecordKeepsTheStateDiscAcrossDiscWrites", "Discs.PickerRowsAreAFingertipTall",
                     "Discs.PickerWindowFollowsTheSelection", "Discs.AMovedGamesDiscIndexFileNamesItsNewPlace",
                     "Discs.AReplacedStatesThumbnailGoesWithIt", "Discs.ADiscInAFolderBelowKeepsItsPath",
                     "Discs.ALineWithALabelIsForTheCore", "Discs.AHashInADiscsNameIsNotAnArchivesMember",
                     "Discs.AWindowsPlaylistsDiscsAreNamedByPathsThatExist", "Discs.AsShippedTheStateIsInThePlaylistsEntry",
                     "Discs.SortedByCoreEachCoreResumesItsOwnDisc",
                     "Discs.WithSavesSortedAloneAnotherCoresStateIsKeptAside",
                     "Discs.WithStatesSortedAloneTheOtherCoresSessionTellsNothing",
                     "Discs.WithStatesSortedAloneTwoCoresInTurnEachResume",
                     "Discs.AStateSavedAsTheGameClosesIsNotOnTheDiscOfTheOneBefore",
                     "Discs.ASortedStatesDiscByWhenItWasSaved",
                     "Discs.AnOlderEntrySaysNothingAboutASortedState",
                     "Discs.AnOlderEntryHoldsInRetroArchsOwnFolders",
                     "Discs.SortingTriedOnceKeepsTheStateSetAsideBefore",
                     "Discs.SortingSwitchedOffAndOnAgainForgetsTheStatesDisc"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_app_settings_files_have_one_limit(self):
        """bmapsize56 review: the menu reads retroarch.cfg (the disc save and state folders) to Nano's one
        settings limit, appdef::kMaxSettingsFile, as the button map does (4 MB before); hotkey provisioning
        reads Azahar's SharedPreferences (its game list past 1 MB) bounded and through no link
        (readSettingsFile, Provision.AppSettingsReadIsBoundedAndFollowsNoLink), never with Nano's
        unbounded own-file read."""
        patch = util.thimsy_patch(text=True)   # the series (CU-SYNC54-18)
        xmb = nano_side(patch, "NanoMenuXmb.cpp")
        for fn in ("readSaveSettings", "readStateSettings"):
            self.assertIn(f"nanodiscs::{fn}(discReadText(nanora::raRawPath(retroarchConfigFile()), "
                          "appdef::kMaxSettingsFile), &dir);", xmb)
        self.assertNotIn("retroarchConfigFile()), 4u << 20)", xmb)
        hotkeys, = sources_or_skip(self, ["NanoHotkeys.cpp"], patch)
        self.assertEqual(hotkeys.count("readSettingsFile(appdef::kAzaharPrefs, &prefs)"), 1)
        self.assertEqual(hotkeys.count("readSettingsFile(p.azaharPrefs, &prefs)"), 1)
        self.assertNotRegex(hotkeys, r"\breadFile\((appdef::kAzaharPrefs|p\.azaharPrefs)")

    def test_bmap_arcade(self):
        """The arcade tables (all of test/unit/NanoButtonMapArcade_test.cpp, arcade_controls_plan.md phases
        1-3): a binary search with bounded reads that follows one "=parent" step, refuses malformed and
        unsorted tables, a cut last line and an over-long one; the zip name as the key; and each core's
        layout: MAME's button profiles on and off (sf2, kof98, samsho2, samsho4, mk2, tekken3, pacman,
        OutRun's gear on button 3 and its pedals), MAME 2003-Plus's device types, FinalBurn Neo's table per
        device (no .rmp is Classic; sf2, kof98, mk, kinst, outrun, robotron); the label clean-up, the
        extras, and the installed core's size against the table's. And every line of the shipped tables
        (mods/buttonmap-arcade) is one the reader takes, with the fixtures' buttons for the fixtures' games."""
        proc = self.build_and_run_plain("bmaparcade")
        for name in ("ArcadeKey.NormalisesTheZipName", "ArcadeTable.EveryShippedLineIsRead",
                     "ArcadeTable.ShippedGamesHaveTheFixturesButtons",
                     "ArcadeLookup.HitMissAndHeader",
                     "ArcadeLookup.CloneTakesItsParentsLine", "ArcadeLookup.ParentChainFollowedOneStepOnly",
                     "ArcadeLookup.MalformedLinesAreRefused", "ArcadeLookup.UnsortedTableIsRefused",
                     "ArcadeLookup.LastBlockIsClampedToTheFile", "ArcadeLookup.OverlongLineIsBounded",
                     "ArcadeLayout.MameProfilesOnAndOff", "ArcadeLayout.Mame2003PlusDeviceTypes",
                     "ArcadeLayout.FbneoDevicesAndMacros", "ArcadeLayout.ClassWords", "ArcadeLayout.FbneoTablePerDevice",
                     "ArcadeLabel.CleanUp", "ArcadeLayout.ExtrasAndKeyboard", "ArcadeCore.MadeForAnotherCore",
                     # phases 4 and 5: the class drawings, the header's notes, MAME's own cfg
                     "ArcadeDrawing.EachClassItsPanel", "ArcadeDrawing.HeaderNotes", "MameCfg.Folder",
                     "MameCfg.ParsesTheGamesButtons", "MameCfg.MalformedAndLargeChangeNothing",
                     "MameCfg.InvertedThroughTheActiveLayout", "MameCfg.TheButtonAlreadyThereStays",
                     "MameCfg.EveryAlternativeOfASequence", "MameCfg.HeldTogetherAndNot",
                     "MameCfg.CommentsAndASecondPort"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_owned_files(self):
        """The ownership sidecar's file records (all of test/unit/NanoOwnedFiles_test.cpp, arcade_controls_plan.md
        6.2): SHA-256 on FIPS 180-4's examples and the padding's edges; a record read back, matched only by
        the text Nano wrote, listed by owner, forgotten; members it does not know kept; mode 0600."""
        proc = self.build_and_run_plain("ownedfiles")
        for name in ("OwnedFiles.Sha256", "OwnedFiles.RecordReadForget", "OwnedFiles.ManyRecordsAtOnce", "OwnedFiles.KeepsWhatItDoesNotKnow",
                     # prov2: an unreadable sidecar fails closed (migrationFiles said "nothing" for it)
                     "OwnedFiles.BadOrFullSidecarIsNeverReplaced", "OwnedFiles.MigrationFilesReadsTheRecordedListsByPrefix",
                     "OwnedFiles.MigrationFilesFailsClosedOnASidecarItCannotRead",
                     "OwnedFiles.MigrationDoneSaysWhetherItCouldRead"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_arcade_remap(self):
        """Thimsy's per-game arcade remaps (all of test/unit/NanoArcadeRemap_test.cpp, phase 5): the
        button remap is a permutation; the decision per core and setting (D2 mini or Classic, Auto, Core
        default, Fight pad; a device-only file has no button keys); the runner never writes over the
        player's game, folder or core remap, deletes its own game file once theirs appears, leaves a file
        whose text is no longer its own, writes nothing while RetroArch runs or remaps are off, and a reset
        takes only its own files."""
        proc = self.build_and_run_plain("arcaderemap")
        for name in ("ArcadeRemap.ButtonRemap", "ArcadeRemap.Facts", "ArcadeRemap.Wanted", "ArcadeRemap.Plan",
                     "ArcadeRemap.WritesOnceAndKeeps", "ArcadeRemap.NeverOverThePlayersFiles",
                     "ArcadeRemap.OwnedGameFileGoesWhenThePlayersAppears", "ArcadeRemap.HashMismatchLeavesTheFile",
                     "ArcadeRemap.NeoGeoLayoutSetting", "ArcadeRemap.NothingWhileRetroArchRunsOrRemapsAreOff",
                     "ArcadeRemap.LargeRetroArchConfigIsRead",   # bmapsize56
                     "ArcadeRemap.ArcadeLayoutChoice", "ArcadeRemap.ResetRemovesOnlyOwnedFiles",
                     # review44 round 3: the record follows the remap folder to the card, the player's
                     # device type wins over an Auto one, written once RetroArch has closed
                     "ArcadeRemap.RecordFollowsTheRemapFolder", "ArcadeRemap.PlayersDeviceTypeWins",
                     "ArcadeRemap.WrittenOnceRetroArchHasClosed",
                     # RetroArch's own save of the file, and a write that could not be recorded
                     "ArcadeRemap.RetroArchSaveValues", "ArcadeRemap.StillThimsysAfterRetroArchSavesItAgain",
                     "ArcadeRemap.RetroArchSaveWithTheSettingsInForce", "ArcadeRemap.UnrecordedWriteIsTakenBack",
                     "ArcadeRemap.MortalKombatUnderMame2003PlusIsLeftAsItIs", "ArcadeRemap.GlobalCoreOptionsFile",
                     # review 8023016630
                     "ArcadeRemap.GameInAFolderOfItsOwnName", "ArcadeRemap.ThimsysFileOfTheFoldersGameIsNotThePlayers",
                     "ArcadeRemap.ThimsysFileOfTheFoldersGameInAnotherLetterCase",
                     "ArcadeRemap.TheFoldersGamesFileIsNotUsedForAnother",
                     "ArcadeRemap.PlayersDeviceTypeAndButtonKeys", "ArcadeRemap.HandEditedRetroArchConfig",
                     "ArcadeRemap.AHandEditedRemapIsThePlayers", "ArcadeRemap.UnreadSettingsWriteNothing",
                     "ArcadeRemap.DefaultFolders"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_mame_profiles_once(self):
        """D1 (all of test/unit/NanoMameProfiles_test.cpp): MAME.opt's "disabled" made "enabled" once, in
        the default config's and the launch config's folders, other lines kept, never a per-game or folder
        .opt, not while RetroArch runs, nothing written without a MAME.opt; recorded in the sidecar, so a
        player who turns profiles off afterwards keeps that."""
        proc = self.build_and_run_plain("mameprofiles")
        for name in ("MameProfiles.TextOnlyDisabledBecomesEnabled", "MameProfiles.OptFileFromTheConfigFolder",
                     "MameProfiles.NoFileWritesNothing", "MameProfiles.DisabledBecomesEnabledOnceAndIsRecorded",
                     "MameProfiles.AlreadyEnabledIsRecordedWithNothingWritten", "MameProfiles.SkippedWhileRetroArchRuns",
                     "MameProfiles.LaunchConfigOnTheCardToo", "MameProfiles.WaitsForAConfigThatCannotBeRead",
                     "OwnedFiles.SidecarKeepsWhatItDoesNotKnow"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_nano_slots(self):
        """padmerge56's pure readers (all of test/unit/NanoSlots_test.cpp, T-N2..T-N4, T-N18, T-N34): the slots
        file, the Controller Enable and Merge defaults, the runner's port per fd and its input state (writes
        follow the drained fd, the core's reads never do), retro_set_controller_port_device only for ports that
        differ from RetroPad, and the remap chain found by the core's library name (not its .so name)."""
        headers, helpers, test = PLAIN["nanoslots"]
        table = os.path.join(util.ROOT, "mods", "retroarch-multitap", "games.json")
        proc = self.build_and_run_sources("nanoslots", headers, helpers, test, [], env_extra={"THIMSY_MULTITAP_TABLE": table})
        for name in ("NanoSlots.ParsesTheSlotsFile", "NanoSlots.RunnerPorts", "NanoSlots.RunnerInputWritesGoToTheDrainedPort",
                     "NanoSlots.RunnerInputReadsAreNeverRedirected", "NanoSlots.RunnerInputPortOneIsItself",
                     "NanoSlots.RunnerInputRangesAndReleases", "NanoSlots.RunnerInputAnalogButtonFallsBackToTheDigitalState",
                     "NanoSlots.ALostReleaseIsLetGoWhenTheDevicesAreReadAgain",
                     "NanoSlots.AStickLetGoOrHeldDuringLostEventsReadsAsItIsNow",
                     "NanoSlots.AnAxisThatNeverSentAnEventIsNotFullLeft",
                     "NanoSlots.APadAtRestLetsGoOfNothingAnotherPadHolds",
                     "NanoSlots.ALostBackReleaseIsNoHold",
                     "NanoSlots.DeviceTypesAreAppliedOnlyWhereTheyDiffer",
                     "NanoSlots.ChainFindsTheFoldersByTheLibraryNameNotTheSoName",
                     "NanoSlots.ChainPrefersGameThenFolderThenCoreRemapAndStacksOverrides",
                     "NanoSlots.ChainHonoursTheSwitchesAndTheRawPathHook"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_ra_multitap(self):
        """The per-game multitap files (all of test/unit/NanoRaMultitap_test.cpp, T-N19, review XM4): the game's
        file holds the adapter keys over the user's core-level keys, never touches a user's game file, waits
        for RetroArch and the user's switches, writes once and a new table only its new games, fails (and is
        retried) on a row it cannot write; the whole shipped table (mods/retroarch-multitap/games.json) writes
        cleanly into a scratch RetroArch folder."""
        table = os.path.join(util.ROOT, "mods", "retroarch-multitap", "games.json")
        self.assertTrue(os.path.isfile(table))
        headers, helpers, test = PLAIN["ramultitap"]
        proc = self.build_and_run_sources("ramultitap", headers, helpers, test, [], env_extra={"THIMSY_MULTITAP_TABLE": table})
        for name in ("RaMultitap.GameFileMergesCoreLevelKeys", "RaMultitap.AUsersRemapOrOptionsFileIsNeverTouched",
                     "RaMultitap.AZeroLengthLeftoverIsRewrittenButAnyContentIsTheUsers",
                     "RaMultitap.TheUsersSwitchesWinAndAreRetried", "RaMultitap.ANewTableWritesOnlyItsNewGames",
                     "RaMultitap.AnUnwritableRowFailsAndIsNotRecorded",
                     "RaMultitap.FilesGoWhereRetroArchLooksForThemByLibraryName", "RaMultitap.TheShippedTableWritesCleanly",
                     # prov2: an unreadable sidecar writes nothing; the done check costs no table read
                     "RaMultitap.AnUnreadableSidecarWritesNothing",
                     "RaMultitap.ADeletedFileStaysDeletedWhenAnEarlierRecordIsDamaged",
                     "RaMultitap.TheDoneCheckCostsNoTableReadOnceMemoised",
                     "RaMultitap.AFreshlyTouchedFileIsNotTrustedByTheMemo",
                     "RaMultitap.TheMemoNeverSkipsAWriteAChangedInputNeeds",
                     # PROV-1: the batch in passes, and the lock with a bounded wait
                     "RaMultitap.PassesWriteTheWholeTableAndRecordEachOne",
                     "RaMultitap.APassEndsWhenItsTimeIsUp",
                     "RaMultitap.ThePassesOfTheShippedTableEnd",
                     "RaMultitap.ALockWaitedForIsBounded"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertNotIn("SKIPPED", proc.stdout)   # the shipped table's test ran

    def test_hotkey_combo(self):
        """The hotkey combo (all of test/unit/NanoHotkeyCombo_test.cpp, hotkey_combo_plan.md): what the
        setting and the old Start + Select Hotkeys switch resolve to, Off by default and L3 + R3 only with
        stick clicks; the chord over a game (both buttons from one controller, no time window, hotkeys, the tap, the
        hold, a lost key-up, a combo that changed); and RetroArch's menu combo, moved off L3 + R3 and
        put back only where Nano moved it."""
        proc = self.build_and_run_plain("hotkeycombo")
        for name in ("HotkeyCombo.ResolveSharedCases", "HotkeyCombo.ButtonsAndSlots", "HotkeyCombo.ChordSharedCases",
                     "HotkeyCombo.ResetKeepsThePair", "HotkeyCombo.StartSelectTooSharedCases",
                     "HotkeyCombo.ChordAxesSharedCases", "HotkeyCombo.RetroArchMenuComboSharedCases",
                     "HotkeyCombo.TapSharedCases"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_app_refresh(self):
        """Owner 2026-12-18, "use the newest yabasanshiro build": an installed YabaSanshiro 2 that is not the image's
        file is replaced in place with pm install -r (Thimsy's builds keep its versionCode, so Android never takes
        a new one as newer, and an Update does not run setup's install); the image's own build, an app not
        installed or not listed is left; a running app or a game starting waits; a newer or differently signed
        app is the user's for good; only a plain image path reaches pm's command line."""
        proc = self.build_and_run("apprefresh")
        for name in ("AppRefresh.TheImagesApkAndTheInstalledBase", "AppRefresh.AnOlderBuildIsReplacedInPlace",
                     "AppRefresh.TheImagesBuildOrNoneIsLeft", "AppRefresh.RunningOrAGameStartingWaits",
                     "AppRefresh.ANewerOrDifferentlySignedAppIsTheUsers",
                     "AppRefresh.ThePackageServiceNotAnsweringWaits", "AppRefresh.TheLaunchIsToldWhileItInstalls"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertNotIn("[  FAILED  ]", proc.stdout)
        # A launch of the app waits while Nano installs it (pm freezes the package meanwhile).
        patch = util.thimsy_patch(text=True)   # the series (CU-SYNC54-18)
        launch = arrangement.shipped_text(patch, f"{NANO}/NanoSdMove.cpp")
        start = launch.index("void NanoMenu::emuSettingsSyncLaunch(const std::string& pkg, bool beside) {")
        sync = launch[start:launch.index("\n}\n", start)]
        # Through the Apps seam (CU-SYNC56-5): the firmware waits in NanoMenuAppRefresh, Linux never does.
        # Before anything is prepared in the app's files.
        wait = sync.index("    nanoseam::apps::waitWhileAppRefreshes(pkg);\n")
        for prepares in ("emuSettingsSync(card", "nanohotkeys::provisionBeforeLaunch(", "nanodsl::beforeLaunch("):
            self.assertLess(wait, sync.index(prepares), prepares)
        apps = arrangement.shipped_text(patch, f"{NANO}/platform/firmware/Apps.cpp")
        self.assertIn("void refreshImageApps() { android::nanoapprefresh::appRefreshFollow(); }", apps)
        self.assertIn("void waitWhileAppRefreshes(const std::string& package) "
                      "{ android::nanoapprefresh::waitWhileInstalling(package); }", apps)
        glue = arrangement.shipped_text(patch, f"{NANO}/NanoMenuAppRefresh.cpp")
        self.assertIn("sInstalling = pkg;", glue)

    def test_typec(self):
        """And the dock notices (item docknotice, build 43): a dock the Cube powers that sets up
        DisplayPort but gives no picture, and one that lost its PD contract, each once per plug-in.
        Since build 44 (item docknotice2) a notice stays on screen while it is true: until the dock is
        out for as long as an unplug takes (5 s), the dock powers the Cube, the picture comes (the
        charger notice) or the PD contract is back (the plug-in-again notice)."""
        proc = self.build_and_run("typec")
        for name in ("Typec.LeavesDocksAlone", "Typec.ADockBackDuringTheTryEndsIt",
                     "Typec.FindsThePdPortByWhatItCanDo", "Typec.PicksThePortThatNegotiates",
                     "Typec.ANewPartnerGetsTimeToEnumerateFirst", "Typec.AComputerWaitsForTheUsbMode",
                     "Typec.TheUsbModeHoldsTheTryBack", "Typec.NothingIsTriedWhileAsleep",
                     "Typec.AFullBatteryLeavesAChargerAlone", "Typec.SwapAsksAPoweredDockOnce",
                     "Typec.SwapIsNotAskedOtherwise", "Typec.SwapEndsInTheRoles", "Typec.SwapOffUntilARestart",
                     "Typec.SwapOncePerPlugInAndNotTooOften", "Typec.SwapNeverLoopsWithADockThatFails",
                     "Typec.SwapReadsTheIdentityAndTheAdbLink", "Typec.NoticeReadsTheDisplayPortMode",
                     "Typec.NoticeTheDockNeedsItsCharger",
                     "Typec.NoticeNotShownOtherwise", "Typec.NoticeWaitsForTheScreen",
                     "Typec.NoticePlugTheDockInAgain", "Typec.NoticeOncePerPlugIn",
                     "Typec.NoticeStaysWhileTrue", "Typec.NoticeLastsUntilTheDockChanges"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_usbguard(self):
        """MTP writes that failed partway (owner bug 1, build 43): a blip of the cable flag is no
        unplug, the watchdog wants two checks and leaves a moving transfer alone, a transfer counts
        as activity until 20 s after it, and the clocks stay up with the screen off meanwhile. And
        (item nanousb): a copy to the Cube that stopped for good is reset once, never a slow card or
        a finished copy; card scans wait while a computer writes; File Transfer is set up only on a
        steady device port, never docked; a dock plugged in while asleep wakes the Cube, and a
        controller's button wakes a docked one. And (item mtpproc, build 44): the MTP host is the
        process with the MTP function's endpoints open (android.process.media on the Cube), else
        that process or the media module by name; Downloads traffic there is no transfer; and the
        stall's file checks look below FUSE. And (item usbhostloop, build 44): adbd's USB side waits
        while the port has no gadget, and goes on at once when it is a device again. And (test 48):
        a copy the card throttles is never told as stopped; a real stop is told once, 5 s after the
        card goes idle; a stop the card keeps busy is told once as busy, a minute in. And (the scaled
        write buffer): a slow copy under a 4 MB cap, the backlog under kPendingKb but the card busy,
        is never told as stopped nor reset; and only the copy's own storage counts as busy, however
        old the watched file grows, so other storage's writes never hold off a stuck copy's reset."""
        proc = self.build_and_run("usbguard")
        for name in ("UsbGuard.ABlipOfTheCableFlagIsNoUnplug", "UsbGuard.AComputerStillOnTheLinkIsNoUnplug",
                     "UsbGuard.TheWatchdogWantsTwoChecks", "UsbGuard.TheWatchdogLeavesAMovingTransferAlone",
                     "UsbGuard.ATransferIsActivity", "UsbGuard.ActivityEndsAtOnceWhenTheLinkGoes",
                     "UsbGuard.TheClocksStayUpWhileMtpIsInUse", "UsbGuard.AStuckReceiveIsResetOnce",
                     "UsbGuard.ASlowCardIsNoStall", "UsbGuard.ACardThrottledCopyIsNotToldAsStopped",
                     "UsbGuard.AStopIsToldOnce", "UsbGuard.AStopAfterABigBacklogIsToldWhenTheCardIsDone",
                     "UsbGuard.AStopTheCardKeepsBusyIsToldOnceAsBusy",
                     "UsbGuard.ASlowCopyUnderASmallWriteBufferIsNoStall",
                     "UsbGuard.AStopIsResetThoughOtherStorageIsBusy",
                     "UsbGuard.AFinishedCopyIsNoStall",
                     "UsbGuard.AStallNeedsTheLinkAndOneHost", "UsbGuard.AResetIsNotRepeatedSoon",
                     "UsbGuard.CardScansWaitWhileAComputerWrites", "UsbGuard.OnlyMtpsThreadsCount",
                     "UsbGuard.AppsStorageTrafficIsNoTransfer", "UsbGuard.ReadsTheProcFiles",
                     "UsbGuard.FunctionsWaitForASteadyDevicePort", "UsbGuard.ADockWakesTheCube",
                     "UsbGuard.AControllerWakesADockedCube", "UsbGuard.TheMtpHostHasTheEndpointsOpen",
                     "UsbGuard.TheMtpHostIsLookedForSparingly", "UsbGuard.TheMtpAppsProcessIsMeasured",
                     "UsbGuard.StallFilesAreLookedAtBelowFuse", "UsbGuard.AdbsUsbSideWaitsWhileDocked",
                     "UsbGuard.TheAlternateModeFlagIsPublishedWhenItChanges"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_writebuffer(self):
        """The kernel's write buffer sized for the storage being written (owner 2026-12-07, wbuf-1 to
        wbuf-4 in OWNER_DECISIONS_45.md): 32 MB at the first look and whenever nothing is written;
        light looks once a second, every 100 ms only while something is written; a card starts at
        4 MB, grows 4 MB a look while it waits for data with the buffer full and settles, shrinks at
        once to half a second of its rate when busy; internal storage starts at 32 and stays within
        32..64; always 4..64 MB; the sysctls written only on a change; two devices written at once
        follow the slower (the smaller cap wanted), and the other's again once it stops; a save on the
        card holds nothing; storage read hard while it writes a little steers nothing, and a card
        only read after its copy stops counting as written (io_ticks and in_flight count reads; only
        a write rate or writes in flight say written); the stall watch hears a busy card; a partition
        whose io_ticks stay still reads its disk's."""
        proc = self.build_and_run("writebuffer")
        for name in ("WriteBuffer.ReadsTheStatFile", "WriteBuffer.StartsAndSteps", "WriteBuffer.TheFirstLookAsksFor32MB",
                     "WriteBuffer.AFastCardGrowsQuicklyFromFourAndSettles",
                     "WriteBuffer.ASlowCardShrinksStraightToHalfASecondOfItsRate", "WriteBuffer.AStarvedCardAtFourGrows",
                     "WriteBuffer.ACardInAStallIsGivenNoMoreData",
                     "WriteBuffer.ASlowCardWithAnEmptyLookNowAndThenGrowsAtEveryLook",
                     "WriteBuffer.InternalStorageStartsAt32AndStays32To64", "WriteBuffer.TheCapStaysWithin4And64",
                     "WriteBuffer.TheSysctlsAreWrittenOnlyWhenTheCapChanges", "WriteBuffer.AllWritingEndedIs32Again",
                     "WriteBuffer.LooksAreLightUntilSomethingIsWritten", "WriteBuffer.TwoDevicesFollowTheSlowest",
                     "WriteBuffer.ASaveOnTheCardDoesNotHoldTheCap",
                     "WriteBuffer.StorageReadHardWhileItWritesALittleDoesNotSteer",
                     "WriteBuffer.ACardOnlyReadAfterItsCopyIsWrittenNoMore", "WriteBuffer.TheStallWatchHearsABusyCard",
                     "WriteBuffer.APartitionWhoseIoTicksStayStillUsesItsDisk", "WriteBuffer.ARemovedCardIsForgotten",
                     "WriteBuffer.LooksFarApartMeasureNothing"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_monitor_mode(self):
        proc = self.build_and_run("monitor_mode")
        self.assertIn("[       OK ] MonitorMode.ReadsTheList\n", proc.stdout)
        self.assertIn("[       OK ] MonitorMode.ListsAutosModeOnce\n", proc.stdout)

    def test_emusync(self):
        """Emulator settings kept on the card: the Cube's 36-character card id is a volume id and is
        repointed, and a card win on scummvm.ini keeps the games only ScummVM's copy has (with their
        comments), but not those of a copy another card's sync wrote. WatermelonDS's layouts are
        kept too (not its backgrounds), and a card copy older than WatermelonDS's keeps the layouts
        only WatermelonDS has (merged by id); one that is not a JSON list never empties
        WatermelonDS's."""
        proc = self.build_and_run("emusync")
        for name in ("EmuSync.VolumeIds", "EmuSync.TheCubesCardIdIsRepointed", "EmuSync.OnlyScummvmIniMergesGames",
                     "EmuSync.ACardWinKeepsTheGamesOnlyScummvmHas", "EmuSync.MergedGamesKeepTheCardsLineEnds",
                     "EmuSync.CommentsGoWithTheSectionBelowThem", "EmuSync.OnlyThisDevicesScummvmCopyKeepsItsGames",
                     "EmuSync.MergedGamesTheCardMissedGoThereNextTime",
                     "EmuSync.SettingsNamingACardThatIsOutNameThisOne",
                     "EmuSync.WatermelonDsLayoutsAreKept",
                     "EmuSync.ACardOlderThanTheAppKeepsTheAppsLayouts",
                     "EmuSync.MergeByIdReadsTheListAsJson", "EmuSync.OnlyThisDevicesLayoutsAreKept",
                     "EmuSync.ABrokenCardCopyNeverEmptiesTheAppsLayouts",
                     "EmuSync.ABrokenSettingsFileOnTheCardStaysOut", "EmuSync.PreferencesWithASlipStayOut",
                     "EmuSync.PreferencesWithAValueAndroidCannotReadStayOut",
                     "EmuSync.ARefusedCardCopyDeletedGetsTheApps",
                     "EmuSync.ARefusedCardCopyPutBackKeepsWhatTheEmulatorChanged",
                     "EmuSync.ARefusedCardCopyMendedIsAnEditOnTheCard",
                     "EmuSync.ARefusedCardCopyOfANewInstallLeavesNoRecord",
                     "EmuSync.DolphinsSysVersionNeverComesFromTheCard", "EmuSync.DolphinKeepsItsOwnSysVersionThroughASync",
                     "EmuSync.ASysVersionWithNoSysFolderIsStale",
                     "EmuSyncInternalOnly.HakuxHardDiskStaysInternalAndStatesFollowTheCard",
                     "EmuSyncInternalOnly.EveryEntryHasItsFoldersAndNoName",
                     "EmuSyncInternalOnly.PlanForAFolderThatIsALink",
                     "EmuSyncInternalOnly.PlanForARealFolderAndAFreshInstall",
                     "EmuSyncInternalOnly.AzaharAndVita3kKeepAllOfTheirUserFolderInternal",
                     "EmuSyncInternalOnly.TheirSettingsFilesStillFollowTheCard",
                     "EmuSyncInternalOnly.PlanWholeBringsAnEarlierMoveBackOnlyWithTheCardIn",
                     "EmuSyncInternalOnly.PlanWholeLeavesTheUsersOwnFoldersAndInternalOnesAlone",
                     "EmuSyncInternalOnly.ReturnFolderNeverReplacesWhatIsThere"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_textwrap(self):
        """Descriptions in Chinese, Japanese and Thai break without spaces (kinsoku rules, never inside
        a Thai cluster or next to a leading or following vowel), the "..." cut, and as many lines as the
        screen has room for (REFACTORING-124)."""
        proc = self.build_and_run("textwrap")
        for name in ("TextWrap.ChineseAndJapaneseBreakBetweenCharacters", "TextWrap.KinsokuRules",
                     "TextWrap.ThaiWiderThanALineBreaksOutsideClusters", "TextWrap.ClipCutsTheLastLineWithAnEllipsis",
                     "TextWrap.DescriptionLinesWhileTheNextItemStaysOnTheScreen"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_screen_choice(self):
        """Dual screen mode: Controller Screen is gone (only its old setting's name is left, cleared
        at boot), where an app opens, and Second Screen App > Back injects Back for the second
        screen's display (dual_screen_43_plan.md 4.3, 4.4). External Display's Main Screen and
        Controller Focus is gone (ctlfocus-1: the controller never has focus on the second screen; the pure
        answer is screenchoice's controllerDisplayFor); Main Screen shows only in Dual Screen with a monitor in, and what it asks
        system_server and says back (item dualscreen2)."""
        proc = self.build_and_run("screenchoice")
        for name in ("ScreenChoice.ControllerScreenIsGone", "ScreenChoice.WhereAnAppOpens",
                     "ScreenChoice.NoticeChangesEachTime", "ScreenChoice.BackNamesTheSecondScreen",
                     "ScreenChoice.DualScreenRowsNeedDualScreenAndAMonitor",
                     "ScreenChoice.MainScreenAsksSystemServer", "ScreenChoice.RefusalsHaveTheirOwnWords",
                     "ScreenChoice.TheControllerNeverGoesToTheSecondScreen",
                     "ScreenChoice.TheNoticeNamesTheMainScreen"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_move_app(self):
        """Move to Other Screen (dual_screen_43_plan.md section 6): what Nano asks system_server
        (`cmd window gammaos-move-task`, packages checked so nothing reaches the shell), how it reads
        the answer, what it says for each refusal, the restart kept for an app in the home task only
        when it closes nothing a swap was to keep, when the Quick Menu offers the rows (the two apps
        swap), and what Nano's records do after a move (the hand-over)."""
        proc = self.build_and_run("moveapp")
        for name in ("MoveApp.PackageNames", "MoveApp.AsksSystemServer", "MoveApp.ReadsTheAnswer",
                     "MoveApp.RefusalsHaveTheirOwnWords", "MoveApp.RestartsOnlyWhenNothingIsLost",
                     "MoveApp.RowsAreForAppsNotTheHome", "MoveApp.TheOtherAppSwaps",
                     "MoveApp.HandOverToTheMainScreen", "MoveApp.HandOverToTheSecondScreen",
                     "MoveApp.HandOverAfterTheRecordsChanged"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_launch_guard(self):
        """Item launchhang (2026-12-09): what a launch does about the app that runs (NanoLaunchGuard, a header
        only, shared with the Linux build): the same live session is resumed, a different game of a responsive
        emulator is asked to save first, an instance that never drew a window is stopped at once, a kept app
        does not block another launch, a plain app is stopped, the Dual Screen panel app follows the keep rule,
        and a launch that draws no window in 30 s is given up."""
        proc = self.build_and_run("launchguard")
        for name in ("LaunchGuard.NothingRunningNothingToDo", "LaunchGuard.TheSameLiveSessionIsResumedNotKilled",
                     "LaunchGuard.ADifferentGameOfTheRunningEmulatorSavesFirst",
                     "LaunchGuard.AnInstanceThatNeverDrewAWindowIsStoppedAtOnce",
                     "LaunchGuard.KeepRunningAppsDoNotBlockAnotherLaunch", "LaunchGuard.AStandaloneAppIsStoppedUnlessKept",
                     "LaunchGuard.TheDualScreenPanelAppIsNeverEscClosedAndKeepsItsRule", "LaunchGuard.WhatTheOldAppDrew",
                     "LaunchGuard.TheLaunchedAppIsUsedOnlyWhereTheOverlayHasNoRecord",
                     "LaunchGuard.AStuckLaunchIsGivenUpAfterTwelveSeconds", "LaunchGuard.TheOverlayDropsOnlyOnAnAppThatDrew"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_calibration_right_stick_codes(self):
        """padaxes53 + padmerge56 Q3: the calibration wizard saves the right stick under the codes a slot
        sends it on (ABS_Z/ABS_RZ, the fixed identity; the 0x02fd layout is gone); it used to save
        ABS_RX/ABS_RY always, so the right stick's calibration never took effect."""
        proc = self.build_and_run("padaxes")
        for name in ("PadAxes.TheSlotIdentitysRightStickIsZAndRz", "PadAxes.TheWizardsDeadZoneStartsAtZero"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        texts = sources_or_skip(self, ["NanoMenuPS3Menu.cpp"], util.thimsy_patch(text=True))
        menu = texts[0]
        save = menu[menu.index("void NanoMenu::gpCalibSave() {"):menu.index("void NanoMenu::renderGamepadCalib()")]
        self.assertIn("save(mGpCalRsx, mGpCalCen[2], mGpCalMin[2], mGpCalMax[2]);", save)
        self.assertIn("save(mGpCalRsy, mGpCalCen[3], mGpCalMin[3], mGpCalMax[3]);", save)
        self.assertNotIn("save(ABS_RX", save)
        self.assertIn("nanopadaxes::rightStickAxes()", menu)
        # Review finding: the wizard's dead zone no longer stacks 8% on gammapad's own round dead zone.
        self.assertIn("mGpCalDead = nanopadaxes::kCalibDeadzoneDefault;", menu)
        self.assertNotIn("mGpCalDead = 8;", menu)

    def test_trigger_keys(self):
        """Xbox-style triggers (xbox_triggers_plan.md step 2, 2026-12-16): the L2/R2 press Nano's menus and the Quick
        Resume runner make from a trigger axis (NanoTriggerKeys.h, a header only, shared with the
        Linux build): one press at 50% and one release below 37.5% (16384 / 12288 of 32767, 128 / 96 of 255),
        only for a side whose pad has no trigger key, never from a bipolar Z/RZ (the virtual pad's right stick)
        or a unipolar one on a pad without RX/RY, the analog pull for libretro, the key right after its axis
        event and before the SYN, and gammapad's policy keys never read as buttons."""
        proc = self.build_and_run("triggerkeys")
        for name in ("TriggerKeys.OneThresholdEverywhere",
                     "TriggerKeys.AnAxisOnlyPadPressesOnceAtHalfAndLetsGoBelowThreeEighths",
                     "TriggerKeys.TheSidesAreIndependent", "TriggerKeys.APadThatSendsTheKeyItselfGetsNoSecondPress",
                     "TriggerKeys.OnlyTheSideWithoutItsKeyIsMade",
                     "TriggerKeys.TheVirtualPadsBipolarRightStickIsNeverATrigger",
                     "TriggerKeys.AUnipolarZIsATriggerWhenTheRightStickIsElsewhere",
                     "TriggerKeys.AUnipolarZOnAPadWithoutRxIsItsRightStick", "TriggerKeys.BrakeAndGasWinOverZ",
                     "TriggerKeys.AnEmptyOrBrokenRangeMakesNothing", "TriggerKeys.TheAnalogPullForLibretro",
                     "TriggerKeys.TheKeyKeepsTheAxisEventsTime", "TriggerKeys.ForgetStartsOver",
                     "TriggerKeys.ReadEventPutsTheKeyRightAfterTheAxisAndBeforeTheSyn",
                     "TriggerKeys.ADeviceIsProbedOnlyOnItsFirstTriggerLikeAxis",
                     "TriggerKeys.ThePolicyKeysAreNotButtons",
                     # Review finding: a drain's thrown-away release is not still held; SYN_DROPPED resyncs.
                     "TriggerKeys.AReleaseThrownAwayByADrainIsNotStillHeld",
                     "TriggerKeys.APullThrownAwayByADrainIsNotAPressLater",
                     "TriggerKeys.ObserveTouchesOnlyTriggerAxesAndKeepsWaitingKeys",
                     "TriggerKeys.ResyncReadsTheTriggerAgainWithTheSamePoints",
                     "TriggerKeys.ResyncOnADeviceThatCannotBeReadLetsGo",
                     # The device's own answers, and a queue that overflowed while nobody read it.
                     "TriggerPad.AnXbox360PadsTriggersPressThroughTheReader",
                     "TriggerPad.EachTriggerHasItsOwnKeyBitAndRange",
                     "TriggerPad.ATriggerHeldThroughALostQueueDoesNotPressAsItIsLetGo",
                     "TriggerPad.ATriggerLetGoInALostQueuePressesAgain",
                     "TriggerPad.ATriggerHeldAsItsPadOpensDoesNotPressAsItIsLetGo",
                     "TriggerPad.ATriggerHeldAsItsPadOpensIsDownForTheGameAtItsNextMove",
                     "TriggerPad.APadThatSendsTheKeyLeavesTheButtonToIt"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_overlay_gate(self):
        """single53 (owner decision 2026-12-16, "only a single overlay should be allowed at a time"): over a game
        the chord of another overlay does nothing while one is up (the Quick Menu, Applications, the button map,
        the keyboard, a pop-up), each overlay's own chord still closes it, a dialog belongs to its menu, a pop-up
        still yields to the Quick Menu, Nano's home is unchanged, a new pop-up waits for Applications, another
        category and the map over a game. The OverlaySequences tests drive the gate table through a model of
        raises and closes kept in the test (the suspend/resume counts are the model's own, not overlayPauseApp
        and overlayHide): Quick Menu then Button Map then close (the owner's report), every order of two chords,
        rapid toggles, the Back hold, Dual Screen. The real wiring is OverlayGateWiring's source checks and
        NanoSuspendPlan's RequestQueue tests; the real sequences are the Cube checks."""
        proc = self.build_and_run("overlaygate")
        self.assertRegex(proc.stdout, r"\n23 tests, 0 failed\n$")
        for name in ("OverlayGate.NothingUpOpensEveryChord", "OverlayGate.EachOverlaysOwnChordClosesIt",
                     "OverlayGate.TheQuickMenuTakesNoOtherOverlay", "OverlayGate.ApplicationsTakesNoOtherOverlay",
                     "OverlayGate.TheButtonMapTakesNoOtherOverlay", "OverlayGate.TheKeyboardTakesNoOverlay",
                     "OverlayGate.APopUpYieldsToTheQuickMenuOnly", "OverlayGate.ACloseGameDialogIsPartOfTheQuickMenu",
                     "OverlayGate.TheSameOverlayMovedToAnotherCategory", "OverlayGate.ThePriorityOfWhatIsUp",
                     "OverlayGate.NanosOwnHomeIsUnchanged", "OverlayGate.ALayerUpForAPopUpAloneHasNoMenu",
                     "OverlayGate.SummonsMapToChords", "OverlayGate.NamesForTheLogs",
                     "OverlayGate.APopUpWaitsForEveryOverlayOverAGame",
                     "OverlaySequences.QuickMenuThenButtonMapThenCloseBoth",
                     "OverlaySequences.ButtonMapThenQuickMenuThenCloseBoth",
                     "OverlaySequences.ApplicationsOverTheQuickMenuNeverOpens",
                     "OverlaySequences.EveryOrderOfTwoChordsEndsRunningAfterOneClose",
                     "OverlaySequences.RapidTogglesNeverStackAndAlwaysEndRunning",
                     "OverlaySequences.BackHoldClosesWhateverIsUp",
                     "OverlaySequences.DualScreenSameRuleAndTheGameKeepsRunning",
                     "OverlaySequences.ThePopUpStillYieldsToTheQuickMenu"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_return_place(self):
        """Item searchret (2026-12-09): finding a launched game again in the current lists (NanoReturnPlace, a
        header only, shared with the Linux build): the exact path in its own system, the same file under
        another spelling, a playlist (.m3u) like any game, the system id keeping a same-named file in two
        systems apart, a game gone from its system giving the system's top, a system gone giving nothing, a
        Recently Played hit (no system id) searching every system but never guessing, and the one-shot
        property's encode and decode with malformed input refused."""
        proc = self.build_and_run("returnplace")
        for name in ("ReturnPlace.TheExactPathInItsOwnSystem", "ReturnPlace.AMultiDiscPlaylistIsAGameLikeAny",
                     "ReturnPlace.AnotherSpellingOfTheSameFile", "ReturnPlace.ASystemIdKeepsTheSameNameInTwoSystemsApart",
                     "ReturnPlace.TheGameGoneFromItsSystemFallsBackToTheSystemTop",
                     "ReturnPlace.TheGameIsNeverFoundInAnotherSystem", "ReturnPlace.TheSystemGoneMeansNothingToDo",
                     "ReturnPlace.NoSystemIdSearchesEverySystemButNeverGuesses", "ReturnPlace.AnEmptySystemListsNothing",
                     "ReturnPlace.TheExactPathBeatsAnEarlierSameFile", "ReturnPlace.EncodeDecodeRoundTrip",
                     "ReturnPlace.MalformedInputIsRefused", "ReturnPlace.TheEsdeHomeIsEitherFlag",
                     "ReturnPlace.ThePropertyIsOnlyForAHomeWithNoPlaceOfItsOwn",
                     "ReturnPlace.TheHitsOwnGameWhateverTheListItWasOpenedFromHeld",
                     "ReturnPlace.ManyGamesAreFoundAsEachIsAlone"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_search_home(self):
        """Item searchhome (2026-12-10): the rows of the search view's home (NanoSearchHome, a header only,
        shared with the Linux build): five recents newest first, a sixth "See more..." row only when more
        playable games exist, a game whose file is gone skipped before counting, a repeated game once, the
        full "See more..." list newest first, then every favorite ALPHABETICAL (case-insensitive), a game in
        both sections shown in both."""
        proc = self.build_and_run("searchhome")
        for name in ("NothingInNothingOut", "TheLimitIsFive", "FewerThanFiveRecentsAllShownNewestFirstAndNoSeeMore",
                     "ExactlyFiveRecentsShowNoSeeMore", "OnlyTheFiveNewestRecentsAreShownThenSeeMoreAsTheSixthRow",
                     "SixPlayableRecentsShowSeeMore", "SeeMoreComesBeforeTheFavorites",
                     "AMissingGameIsSkippedBeforeCounting", "SeeMoreCountsOnlyPlayableGames",
                     "ARepeatedRecentKeyShowsOnceTheNewestWins", "TheRepeatedKeyDoesNotUseUpARecentSlot",
                     "TheSeeMoreListHoldsEveryPlayableRecentNewestFirst", "TheSeeMoreListHasNoSeeMoreRowAndNoFavorites",
                     "FavoritesComeAfterTheRecentsAlphabetically", "FavoritesAreSortedByNameNotByTheOrderGiven",
                     "FavoritesWithTheSameNameKeepTheOrderGiven", "TheSortDoesNotTouchTheRecents",
                     "CompareNamesIsCaseInsensitiveAndLocaleFree", "FavoritesAreNotLimited",
                     "AGameInBothSectionsShowsInBoth", "ARepeatedFavoriteKeyShowsOnce",
                     "AFavoriteWhoseSystemIsGoneIsLeftOut", "ARecentKeyAndAFavoriteKeyDoNotCountAsRepeats",
                     "TheRecentLimitCanBeChanged",
                     "TheSearchViewDrawsTheSameFromThePlatformListAndFromAGameList", "WithoutTheSearchTheOldRuleIsKept"):
            self.assertIn("[       OK ] SearchHome." + name + "\n", proc.stdout)

    def test_display_target(self):
        """The display Nano draws on (NanoDisplayTarget): a monitor as display 0 takes over, a second
        screen is another panel, and with the panel as dual screen mode's main screen the monitor is
        the second screen, where Nano draws nothing (item dualscreen2). And (item docknotice2, build
        44) Nano asks for the panel for a dock notice only docked, at the home, with its target a
        monitor, and keeps asking until the notice goes."""
        proc = self.build_and_run("displaytarget")
        for name in ("DisplayTarget.DualScreenPanelBesideTheMonitor", "DisplayTarget.DualScreenPanelAsTheMainScreen",
                     "DisplayTarget.DualScreenWaitsForThePanel", "DisplayTarget.PanelForADockNotice",
                     "DisplayTarget.ALaunchWaitsForTheArrangement"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_second_screen_surface_follows_its_display(self):
        """Item dualcrash52: the second screen's surface is made again once its display shows another
        size on two looks in a row (the monitor given the built-in screen's id while the screens
        exchange roles was drawn square in a corner), and never at a size that is not known."""
        proc = self.build_and_run("displaytarget")
        self.assertIn("[       OK ] DisplayTarget.TheSecondScreensSurfaceFollowsItsDisplaysSizeOnceItHasSettled\n",
                      proc.stdout)

    def test_a_game_is_held_while_the_main_screen_changes(self):
        """Item dualcrash52, hold52 (owner decision 2026-12-14): a running game is suspended as the main
        screen swap is asked for and the hold ends at the settling (kSwapAfterTryMs after the answer,
        as Keep does); the game then runs through the countdown and is held again kSwapRefreezeLeadMs
        before the prompt ends and before Nano's revert (swapRefreezeAtTryResult,
        swapRevertHoldAtTryResult, swapPromptEndMs), a revert holds for its late swap back, never
        longer than the hold's cap, a game that runs is held again only while a swap back may still come
        (swapSuspendWanted), and a menu that pauses a game keeps the pause."""
        proc = self.build_and_run("screenchoice")
        for name in ("AGameIsHeldWhileTheScreensChangeAndOnlyThen",
                     "KeepWaitsOnlyForTheSwapsOwnSettlingAndARevertForTheLateSwapBack",
                     "TheHoldIsSetWhereTheSwapIsAnsweredNotWhereTheOverlayDraws",
                     "TheGameIsHeldStillAgainBeforeThePromptEndsAndTheSwapBack",
                     "ARunningGameIsHeldAgainOnlyWhileASwapBackMayStillComeAndALeftOpenTrialIsClosed",
                     "WhenTheHoldEndsAMenuThatPausesTheGameKeepsThePause"):
            self.assertIn("[       OK ] ScreenChoice." + name + "\n", proc.stdout)

    def test_a_touch_only_menu_waits_for_the_second_screen_over_a_swap(self):
        """review52b: while the screens swap (a swap or revert out, or answered less than its fixed change time and a
        grace ago, screensSwapping) a touch-only menu waits for the second screen (touchOnlyWaitsForSecond, bounded)
        instead of taking the controller."""
        proc = self.build_and_run("screenchoice")
        for name in ("TheScreensAreSwappingFromTheAskToTheSettling",
                     "ATouchOnlyMenuWaitsForTheSecondScreenOnlyWhileTheScreensSwap"):
            self.assertIn("[       OK ] ScreenChoice." + name + "\n", proc.stdout)

    def test_swapped_second_screen(self):
        """Dual Screen with the built-in screen as the main screen (swaproles49): the monitor beside it
        is the second screen and takes Nano's surfaces (the second screen is the panel beside a monitor,
        or the monitor beside the panel), the CPU Quick Menu follows Nano's UI there, and the built-in
        touchscreen is the game's while the UI is on the monitor; the roles (NanoScreenRoles.h): a menu
        over a game is touch-only with a mouse, with the controller and no pause without one; an app
        opens beside a game only where the second screen can be operated; pop-ups and the home stay on
        the main screen."""
        proc = self.build_and_run("displaytarget")
        for name in ("DisplayTarget.SecondScreenIsThePanelBesideAMonitorAndTheMonitorBesideThePanelWhileItIsMain",
                     "DisplayTarget.TheCpuQuickMenuGoesToTheMonitorWhileNanosUiIsThereAsTheSecondScreen",
                     "DisplayTarget.TheBuiltInTouchscreenIsTheGamesWhileTheUiIsOnTheMonitorAsTheSecondScreen"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        proc = self.build_and_run("screenroles")
        for name in ("ScreenRoles.AMouseMakesTheMenuTouchOnlyOnTheMonitor",
                     "ScreenRoles.WithNoMouseTheMenuStaysOnTheMainScreenAsOnASingleScreen",
                     "ScreenRoles.TheSecondScreenIsOperableWhenItIsTheTouchscreenOrAMouseIsThere",
                     "ScreenRoles.AnAppOpensWhereChosenElseBesideAGameOnlyWhereItCanBeOperated",
                     "ScreenRoles.ThePanelAsTheSecondScreenIsTheUsualRuleThroughOpenOnSecond",
                     "ScreenRoles.PopUpsAndTheHomeStayOnTheMainScreenWhenTheSecondIsAMonitor",
                     "ScreenRoles.TheBuiltInTouchscreenIsTheGamesWhileTheMenuIsOnTheMonitor"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_dock_removed_while_asleep(self):
        """A dock removed while the device sleeps in Dual Screen (dockwake52, owner build 51 finding):
        SurfaceFlinger still lists the monitor after the wake with its connector disconnected. It is
        neither a panel nor a monitor in use, never Nano's target or a second screen, so Nano draws on
        the built-in screen and the second screen's state is cleaned up (NanoDisplayTarget ghost,
        NanoDockState)."""
        proc = self.build_and_run("displaytarget")
        for name in ("AMonitorThatIsGoneButStillListedIsNeitherAPanelNorAMonitor",
                     "TheMonitorUnpluggedAsleepInDualScreenLeavesThePanelAsTheScreen",
                     "TheMonitorUnpluggedAsleepWithThePanelAsTheMainScreen",
                     "ADisplayThatIsGoneIsNeverTheTargetEvenWhileTheScreensAreOff",
                     "ThePanelThatIsBlankedWhileTheMonitorIsGoneIsNotChosenAsDisplay0",
                     "TwoPanelsAMonitorThatIsGoneLeavesThePrimaryPanel",
                     "TheCpuMenuNeverGoesToAMonitorThatIsGone"):
            self.assertIn("[       OK ] DisplayTarget." + name + "\n", proc.stdout)
        proc = self.build_and_run_plain("dockstate")
        for name in ("DualScreenWithTheMonitorAsTheMainScreen", "DualScreenWithThePanelAsTheMainScreen",
                     "TheDockRemovedWhileAsleepIsASingleScreenAtTheFirstLookAfterTheWake",
                     "TheDockRemovedWhileAsleepWithThePanelAsTheMainScreen",
                     "TheMonitorGoneForGoodIsTheSameAfterSurfaceFlingerHearsOfIt",
                     "ThePanelBlankedAroundSleepDoesNotEndDualScreen", "ADockPluggedBackInIsDualScreenAgain"):
            self.assertIn("[       OK ] DockState." + name + "\n", proc.stdout)

    def test_scrape_plan(self):
        """Boxart scraper (build 44): no lookup for a cover or fan art already at its ES-DE name with
        Overwrite off, only for what is left; a game whose metadata is missing (in Nano's index and
        its ES-DE gamelist) is looked up for it, keeping its art; a game the service did not know (a
        real "not found") waits 24 hours unless Overwrite or Scrape This Game asks, or the service,
        search name, platform or ROM file changed; a match clears the note; kept art joins an entry
        without wiping it, also after a failed lookup for the metadata alone; a hand-picked cover
        stays manual; Overwrite asks for everything as before. Item scrapewait: extra media the service
        did not have waits 24 hours too, and the scrape service's wakelock is timed and armed again. An
        Android game's app icon shows only where box art would, after Nano's own cover and fan art."""
        proc = self.build_and_run("scrapeplan")
        for name in ("ScrapePlan.ADeviceWithNoConnectionIsToldApart",
                     "ScrapePlan.WiFiLostWithTheAddressKeptIsNoConnection",
                     "ScrapePlan.AProxyThatCannotBeFoundIsNoConnection",
                     "ScrapePlan.AServiceThatFailsIsNotAMissingConnection",
                     "ScrapePlan.AServiceItsRouterCallsUnreachableIsNotAMissingConnection",
                     "ScrapeReason.WiFiOffFromTheStart", "ScrapeReason.AServiceThatDoesNotAnswerKeepsItsOwnWords",
                     "ScrapeReason.WiFiLostHalfway", "ScrapeReason.WiFiLostDuringTheVideos",
                     "ScrapeReason.AWrongLoginAfterWiFiCameBack",
                     "ScrapeReason.AWrongLoginAfterARequestWithNoAnswer",
                     "ScrapeReason.AUsedUpQuotaStaysWhenWiFiGoes",
                     "ScrapeReason.OneGameWithoutAConnectionAndTheRestNotFound",
                     "ScrapeReason.OneAnswerAfterManyGamesWithoutOne",
                     "ScrapeReason.TheServiceGoesDownAfterGamesItDidNotKnow",
                     "ScrapeReason.WhyNoMoreGamesAreAskedForComesFirst",
                     "ScrapeReason.APictureThatDoesNotComeAfterAnAnswerIsNoMissingConnection",
                     "ScrapePlan.ArtAlreadyThereIsNotAskedFor", "ScrapePlan.OnlyThePartsTheScrapeWantsCount",
                     "ScrapePlan.ExtraMediaStillMissingNeedsTheLookup", "ScrapePlan.OverwriteAsksForEverythingAsBefore",
                     "ScrapePlan.AJobAskingForNothingGoesOnAsBefore", "ScrapePlan.OnlyARealNotFoundIsRemembered",
                     "ScrapePlan.ANotFoundGameWaits24Hours", "ScrapePlan.OverwriteAndScrapeThisGameAskAgain",
                     "ScrapePlan.AnotherServiceOrSearchNameAsksAgain", "ScrapePlan.AnotherPlatformOrFileAsksAgain",
                     "ScrapePlan.AClockSetBackAsksAgain", "ScrapePlan.AMatchClearsTheNotFoundNote",
                     "ScrapePlan.KeptArtJoinsTheEntry", "ScrapePlan.AGameWithoutMetadataIsLookedUp",
                     "ScrapePlan.OverwriteIgnoresMissingMetadata", "ScrapePlan.WhatCountsAsMetadata",
                     "ScrapePlan.MetadataCountsWhereverItIs", "ScrapePlan.KeptArtJoinsAfterAFailedMetadataLookup",
                     "ScrapePlan.AHandPickedCoverStaysManual", "ScrapePlan.MissingExtraMediaWaits24Hours",
                     "ScrapePlan.TheScrapeServiceStaysAwake", "ScrapePlan.ACoverThatDidNotArriveIsAskedForAgain",
                     "ScrapePlan.WhatAGameLacksIsAskedForUnderTheNameItWasFoundBy",
                     "ScrapePlan.ACoverFetchedLaterKeepsTheWaitForExtraMedia",
                     "ScrapePlan.ATitleTypedOrACoverResetTakesTheSearchNameBack",
                     "ScrapePlan.MissingExtraMediaWaitsOnlyForTheSameGame",
                     "ScrapePlan.AnAppIconBelongsToAnAndroidGame",
                     "ScrapePlan.AnAppFileIsAnAndroidGame", "ScrapePlan.AnAppIconShowsWhereBoxArtWould",
                     "ScrapePlan.NanosOwnArtBeforeAnAppIcon"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertNotIn("FAILED", proc.stdout)

    def test_move_gate(self):
        """Item sdmovegate (build 44), all of test/unit/NanoMoveGate_test.cpp: while emulator files move,
        Android Settings, browsers and plain apps start; only the emulators whose files this Nano moves
        wait (every emulator for the other Nano's move or a sync), and a game for any move. The look
        after a game moves up to 64 MB silently and offers the rest. A launch waiting 30 s with nothing
        moved, or that move past 2 minutes, counts as a slow card. A launch waits up to 15 s, once, for
        the card emulator files are kept on to mount."""
        proc = self.build_and_run("movegate")
        for name in ("MoveGate.SettingsAndPlainAppsNeverWait", "MoveGate.OnlyTheEmulatorsWhoseFilesMoveWait",
                     "MoveGate.GamesWaitForAnyMove", "MoveGate.NothingWaitsWithoutAMove", "MoveGate.EveryEmulatorIsKnown",
                     "MoveGate.ABigQuietMoveIsOffered", "MoveGate.SmallGroupsMoveWhileTheTotalFits",
                     "MoveGate.AStalledMoveIsSlowOnlyWhileALaunchWaits", "MoveGate.ALongQuietMoveIsSlowEvenWhileItMoves",
                     "MoveGate.ALaunchWaitsForTheCardToMount", "MoveGate.TheCardWaitEndsAfter15Seconds",
                     "MoveGate.AWaitThatBeganIsKnownUntilItEnds", "MoveGate.NoCardExpectedNoWait"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_wifi_result(self):
        """Item wifipw (owner reports 2026-12-08), all of test/unit/NanoWifiResult_test.cpp: the reason Android
        gives for a saved network in `dumpsys wifi` (that network's own entry only, never a counter row or
        another network), the verdict from what the watch saw (connected wins; a reason ends the wait; 25 s
        for a new network, 45 s for one that connected before; not found when it is not in the scan
        results), what is forgotten and what asks for the password again, the words, the keys Android
        refuses before a try, wpa_supplicant's events for the Linux build, and the Wireless Debugging
        switch's network check."""
        proc = self.build_and_run("wifiresult")
        for name in ("AWrongPasswordIsRead", "EveryReasonAndroidGivesMapsToOneCause", "AnEnabledNetworkHasNoReason",
                     "ANetworkMissingFromTheDumpIsNotFound", "AnotherNetworksFailureIsNotThisOnes",
                     "ACounterRowAloneIsNoReason", "AScanResultOrStatusLineIsNoEntry", "TheSecondCopyOfANetworkIsRead",
                     "ANameWithQuotesAndSpacesIsMatchedWhole", "ConnectedWinsOverAStaleReason",
                     "AReasonEndsTheWaitAtOnce", "NothingYetKeepsWaiting", "ASilentSystemTimesOut",
                     "ANetworkOutOfRangeIsNotFoundAtTheEnd", "ARefusedConnectCommandIsCouldNotConnect",
                     "ANetworkThatConnectedBeforeGetsTheLongerWait", "ThePageNeverWaitsForever",
                     "OnlyANewNetworkWithAWrongKeyIsForgotten", "OnlyAKeyProblemAsksForThePasswordAgain",
                     "EveryFailureHasItsOwnWords", "APasswordAndroidWouldRefuseIsCaughtBeforeTheTry",
                     "WpaSupplicantEventsMapToTheSameCauses",
                     "AnAuthRejectIsAWrongPasswordOnlyWhenItProvesTheKey", "WirelessDebuggingNeedsANetworkToTurnOn"):
            self.assertIn("[       OK ] WifiResult." + name + "\n", proc.stdout)

    def test_wifi_radio(self):
        """The setup's Wi-Fi scan with the radio off (RG ARC-D, first start, 2026-12-26), all of
        test/unit/NanoWifiRadio_test.cpp: what the screens show while the radio follows its switch, when the
        scan page goes on, when the scan thread scans again, and how long a connect waits for the radio."""
        proc = self.build_and_run("wifiradio")
        for name in ("ASwitchedRadioIsShownAsAskedUntilItsTimeIsUp", "NothingAskedShowsWhatIsReported",
                     "TheScanPageWaitsForTheFirstNetworksOfARadioItTurnedOn", "TheScanPageEndsWhenNothingComes",
                     "ARadioThatWasOnKeepsTheShortDwell", "AScanWithTheRadioOnRunsAsBefore",
                     "NetworksEndTheScanAfterOneRound", "ARadioThatComesOnIsScannedAtOnce",
                     "SavedNetworksDoNotReplaceTheFirstScan", "SavedNetworksOfARadioStillOffDoNotEndTheScan",
                     "AConnectWaitsForARadioStillComingOn", "AConnectWithTheRadioOnDoesNotWait",
                     "AConnectsWaitEnds", "ARadioThatNeverComesEndsTheScan",
                     "ARadioThatComesAndGoesEndsTheScan"):
            self.assertIn("[       OK ] WifiRadio." + name + "\n", proc.stdout)

    def test_glyph_pack(self):
        """Item text (2026-12-10, hairlines around menu glyphs at 1440p): the glyph atlas arithmetic (NanoGlyphPack, a
        header only): the transparent ring around each bitmap, the UVs of the bitmap inside it, blocks that never
        overlap (including a one-texel glyph and row wraps), a full atlas, raster size and magnification of regular
        and colour glyphs, and whole-pixel snapping of glyphs and shadow offsets."""
        proc = self.build_and_run("glyphpack")
        for name in ("TheBlockIsTheBitmapPlusARingOnEverySide", "UvsCoverTheBitmapNotTheRing",
                     "NoTwoGlyphsShareATexelEvenAcrossRowsAndASingleTexelGlyph",
                     "AGlyphThatDoesNotFitTheRowStartsTheNextOneBelowTheTallestBlock",
                     "AFullAtlasAndAnOversizedGlyphDoNotFit", "AGlyphAtTheFirstSlotStartsInTheCorner",
                     "RasterSizeIsTheNearestWholeSizeWithinTheCap",
                     "RegularTextIsDrawnOneToOneUpToTheCapAndScaledOnlyBeyondIt",
                     "ColourGlyphsStayOnTheMasterStrike", "SnappingGoesToTheNearestPixelEdge",
                     "ShadowOffsetsAreWholePixelsOfAtLeastOne"):
            self.assertIn("[       OK ] GlyphPack." + name + "\n", proc.stdout)

    def test_thai_marks(self):
        """Where a Thai tone mark goes over a vowel, and a mark beside a tall consonant's stem (NanoThaiMarks)."""
        proc = self.build_and_run("thaimarks")
        for name in ("AToneMarkStandsClearOfTheVowelUnderIt", "AToneMarkBeforeSaraAmStandsOverItsRing",
                     "AMarkAfterATallConsonantStandsBesideItsStem", "BothAtOnceAndAVowelUnderTheConsonantBetween",
                     "WhatDoesNotCollideStaysWhereTheFontPutsIt", "AFontWhoseToneMarksAreHighAlreadyKeepsThem",
                     "TheBoxesOfAFontWithoutThaiStayInTheirRow", "FindsTheToneMarksOfAText"):
            self.assertIn("[       OK ] ThaiMarks." + name + "\n", proc.stdout)

    def test_bluetooth_rows(self):
        """The Quick Menu's Bluetooth list (test 57: a disconnected controller could only be paired again)."""
        proc = self.build_and_run_plain("btrows")
        for name in ("ADisconnectedPadKeepsItsRow", "ConnectedFirstInTheOrderGiven",
                     "TwoPadsOfOneModelShowTheirAddressEnd", "AnUnnamedDeviceShowsItsAddressAndNoDeviceNoRow"):
            self.assertIn("[       OK ] NanoBtRows." + name + "\n", proc.stdout)

    def test_esde_platforms(self):
        """Applications and Recently Played in the ES-DE platforms list (CU-ESDE-PLATFORMS): their place, the step
        from one game list to the next, and the games of Recently Played in the library."""
        proc = self.build_and_run_plain("esdeplatforms")
        for name in ("ApplicationsThenRecentlyPlayedAfterTheSystems", "NeverWithoutASystemOfTheLibrary",
                     "AnOpenGameListPassesOverApplicationsBothWays", "RecentGamesNewestFirstEachInItsOwnSystem",
                     "AFileInTwoSystemsIsTheOneItWasPlayedIn", "ARowIsNeverAnotherGame", "NothingChangedNothingRead",
                     "AListSortedAgainOrAMovedSystemIsRead"):
            self.assertIn("[       OK ] EsdePlatforms." + name + "\n", proc.stdout)

    def test_esde_page(self):
        """L1 and R1 in a game list of the ES-DE home (CU-ESDE-PAGE): a page, the ends, a grid's column."""
        proc = self.build_and_run_plain("esdepage")
        for name in ("AListGoesByTheRowsItShows", "NearAnEndItLandsOnTheEndAndStaysThere", "AListShorterThanAPage",
                     "AGridKeepsItsColumn", "AGridWhoseLastRowIsNotFull", "OneVisibleRowOrGame",
                     "OnlyWholeEntriesCount", "AGridsFirstAndLastRow"):
            self.assertIn("[       OK ] EsdePage." + name + "\n", proc.stdout)

    def test_back_to_games(self):
        """Back at the top level of each home theme (CU-BACK-GAMES)."""
        proc = self.build_and_run_plain("backtogames")
        for name in ("TheXmbMovesToGameAndStaysThere", "DsiAndMinimaEnterGameFromEveryCategory",
                     "TheEsdeRootMenuLeadsToThePlatforms", "BelowTheTopLevelBackIsUntouched",
                     "OverAnAppBackStillReturnsToIt", "AHiddenGameIsNotOpened",
                     "ASummonedQuickMenuKeepsItsBack", "BackHeldForTheWayHomeLeavesTheHomeWhereItIs",
                     "ThePromptNamesWhereBackLeads", "GameIsFoundByItsName"):
            self.assertIn("[       OK ] NanoBackToGames." + name + "\n", proc.stdout)

    def test_gtest_stand_in_reports_failures(self):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        src = self.write("t.cpp", '#include <gtest/gtest.h>\n'
                         'TEST(A, Passes) { EXPECT_EQ(1, 1); ASSERT_TRUE(true) << "x"; }\n'
                         'TEST(A, Fails) { ASSERT_EQ(1, 2) << "one"; EXPECT_TRUE(false); }\n'
                         'TEST(A, Expects) { EXPECT_STREQ("a", "b"); EXPECT_STREQ(nullptr, nullptr); }\n'
                         'TEST(A, Traced) { for (int i = 0; i < 2; i++) { SCOPED_TRACE(i); if (i) EXPECT_EQ(i, 0); '
                         'else EXPECT_EQ(i, 0); } }\n')
        self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Werror", "-I", GTEST, src, "-o",
                                self.path("t")], timeout=300))
        proc = util.run([self.path("t")])
        self.assertEqual(proc.returncode, 1)
        self.assertIn("[       OK ] A.Passes\n", proc.stdout)
        self.assertIn("[  FAILED  ] A.Fails\n", proc.stdout)
        self.assertIn("[  FAILED  ] A.Expects\n", proc.stdout)
        self.assertIn("[  FAILED  ] A.Traced\n", proc.stdout)
        self.assertIn("4 tests, 3 failed", proc.stdout)
        # The failed check's trace, while it lasts: libthimsy's stand-in prints GoogleTest's own
        # "Google Test trace:" block, the old one in tests/fixtures a "  trace: " line.
        trace = "Google Test trace:\n" if GTEST == GTEST_LIBTHIMSY else "  trace: "
        self.assertEqual(proc.stderr.count(trace), 1)
        self.assertIn(": 1\n", proc.stderr)
        self.assertIn("one", proc.stderr)
        self.assertNotIn("!(false)", proc.stderr)   # the ASSERT returned before it
        self.assertEqual(proc.stderr.count("streq"), 1)


class Dwc3Debugfs(util.TestCase):
    def test_nothing_touches_the_dwc3_mode_file(self):
        """No line the patch adds, and no file under mods/ or what the Linux image and the installer are
        built from, names a dwc3 file in debugfs, in one string or in pieces the compiler joins."""
        hits = []
        for n, line in enumerate(util.thimsy_patch(text=True).split("\n"), 1):
            if line.startswith("+") and DWC3_DEBUGFS.search(line):
                hits.append(f"patch line {n}: {line}")
        for tree in ("mods", "nano", "linux", "libthimsy", "scripts", "installer"):
            for top, _dirs, names in os.walk(os.path.join(util.ROOT, tree)):
                for name in names:
                    path = os.path.join(top, name)
                    if not os.path.isfile(path):   # a dangling link
                        continue
                    data = util.slurp(path)
                    if b"debug" not in data:
                        continue
                    text = re.sub(r'"\s*"', "", data.decode("utf-8", "replace"))
                    hits += [f"{path}: {m.group(0)}" for m in DWC3_DEBUGFS.finditer(text)]
        self.assertEqual(hits, [])

    def test_pattern(self):
        for text in ("echo host > /sys/kernel/debug/25100000.dwc3/mode", "cat /sys/kernel/debug/*dwc3*/mode",
                     '"/sys/kernel/debug/usb/25100000.dwc3/mode"', 'snprintf(p, n, "/sys/kernel/debug/%s/mode", dev)'):
            self.assertRegex(text, DWC3_DEBUGFS)
        for text in ("/sys/kernel/debug/sprd_tcpm", "dwc3-sprd.ko", "/sys/class/typec/port0/data_role"):
            self.assertNotRegex(text, DWC3_DEBUGFS)


class SdAdoptWiring(util.TestCase):
    @staticmethod
    def body(text, signature):
        start = text.index(signature)
        return text[start:text.index("\n}\n", start)]

    def test_the_cards_esde_folder_is_used_whatever_the_moves_do(self):
        """The ES-DE move sets aside a damaged card copy (Nano's item files, a gamelist) instead of
        stopping, and stops on one it cannot read at all (read twice first), keeping it; setup and the
        home use the card's folder as it is when their move does not go through; the home does Keep
        ES-DE on the microSD card before the emulator adoption, whatever that did; setup records its
        choice; a damaged scrape index is set aside at a load and a new one saved, one the other
        process set aside first is read again, and one that cannot be opened is never saved over;
        and NanoSdAdopt is built into Nano and its unit tests."""
        patch = util.thimsy_patch(text=True)
        move, bios = nano_sources(["NanoSdMove.cpp", "NanoBiosUi.cpp"], patch)
        # The files the patch changes rather than creates: what it adds to them.
        scraper, wizard, bp = (nano_side(patch, rel) for rel in ("NanoMenuScraper.cpp", "NanoMenuSetupWizard.cpp",
                                                                   "Android.bp"))
        self.assertNotIn("on the card cannot be read; nothing moved", move)
        esde = self.body(move, "void NanoMenu::esdeMoveStart()")
        self.assertIn("sdadopt::mergeItems(", esde)
        self.assertEqual(esde.count("sdadopt::setAside("), 2)   # a gamelist, an item file: read whole, damaged
        self.assertEqual(esde.count("sdReadFileTwice(card + \"/\" + rel"), 3)
        self.assertIn("if (cardHas && !sdLoadXmlTwice(doc, there)) {", esde)
        self.assertNotIn("Act::Want", move)
        sdtick = self.body(move, "bool NanoMenu::esdeSdTick()")
        self.assertIn("if (act == sdadopt::Act::UseAsIs || !sdHasFiles(kEsdeInternal, {})) {", sdtick)
        self.assertIn("    esdeHomeMoveEnd(false);\n", sdtick)
        tick = self.body(move, "void NanoMenu::emuSdTick()")
        self.assertLess(tick.index("if (esdeSdTick()) return;"), tick.index("if (!emuSdMode())"))
        self.assertLess(tick.index("if (mEmuSdAdoptStalled) return;"), tick.index("if (esdeSdTick()) return;"))
        self.assertIn('property_set(kEmuSdAdoptFailedProp, "")', tick)   # tried again when the card comes back
        finish = self.body(move, "void NanoMenu::sdMoveFinish(")
        self.assertLess(finish.index("if (esdeRetry)"), finish.index("feInfoDialog(\"ES-DE Moved\""))
        # A home move that does not go through: the card's folder as it is, before any other line.
        failed = finish[finish.index("if (cancelled || !committed) {   // the card got back"):]
        self.assertLess(failed.index("esdeHomeMoveEnd(cancelled);"), failed.index("if (!summary.empty())"))
        self.assertIn("esdeUseCard(sd + \"/ES-DE\");", self.body(move, "void NanoMenu::esdeHomeMoveEnd(bool cancelled)"))
        self.assertEqual(self.body(bios, "void NanoMenu::setupSdMoveTick()").count("esdeSetupAfterMove();"), 2)
        self.assertIn("if (mSetupStep == SETUP_INSTALLING) esdeSdWant(std::string());", wizard)
        self.assertIn("else if (mSetupStep == SETUP_SDCARD) esdeSdWant(mSetupSdEsde ? sdCardRoot() : std::string());",
                      wizard)
        self.assertIn("if (sdadopt::setAsideIfSame(indexPath, st, time(nullptr), &aside)) {", scraper)
        self.assertIn("                saveScrapeIndex();\n", scraper)
        self.assertIn("                loadScrapeIndex(true);\n", scraper)
        self.assertIn("    if (fd < 0 && errno != ENOENT) {\n", scraper)
        # The titles' names.json: refused saves only while it is unread, not once it was set aside.
        titles = self.body(scraper, "void NanoMenu::loadRomNameOverrides()")
        load = titles[titles.index("switch (sdadopt::loadItems(namesPath, "):]
        aside = load[load.index("case sdadopt::Load::SetAside:"):load.index("case sdadopt::Load::Unread:")]
        self.assertNotIn("mRomNamesLoadErr = true;", aside)
        self.assertIn("mRomNamesLoadErr = true;", load[load.index("case sdadopt::Load::Unread:"):])
        # A Boxart Folder that already holds an index: its journal stays when it is the later one, and only
        # one it said itself (scraperJournalAtEnd's is this device's own progress).
        adopt = self.body(scraper, "bool NanoMenu::scraperAdoptMove(")
        self.assertLess(adopt.index("loadScrapeIndex();"), adopt.index(
            "if (!mScrapeJournalRead || !sdadopt::journalLater(mScrapeJournalRun, mScrapeJournalOffset, run, offset)) {"))
        self.assertEqual(adopt.count("mScrapeJournalRun = run;"), 1)
        self.assertEqual(bp.count('"NanoSdAdopt.cpp"'), 2)

    @staticmethod
    def added(patch, rel):
        """The lines PATCH adds to Nano's file REL, joined."""
        head = f"diff --git a/{NANO}/{rel} b/{NANO}/{rel}\n"
        start = patch.index(head)
        end = patch.find("\ndiff --git ", start + len(head))
        section = patch[start:end if end >= 0 else len(patch)]
        return "".join(line[1:] + "\n" for line in section.split("\n")
                       if line.startswith("+") and not line.startswith("+++"))


class EmuSyncLocalKeys(util.TestCase):
    def test_a_card_copy_never_brings_dolphins_sys_version(self):
        """Test 43: a card copy of Dolphin's preferences carried sysDirectoryVersion into a fresh Dolphin,
        which then had no Sys folder (no GameCube fonts). The sync drops a stale one from the app's copy
        before it compares anything (never in a running app), takes the card's copy into the app
        without it (keeping the app's own while its Sys folder is there, so an intact Dolphin does not
        unpack Sys again after every sync), and compares a never-synced pair without it."""
        move = nano_sources(["NanoSdMove.cpp"], util.thimsy_patch(text=True))[0]
        start = move.index("for (const auto& it : emusync::items()) {")
        loop = move[start:move.index("// An app folder made again counts as this card's", start)]
        self.assertLess(loop.index("emusync::staleLocalKey(it.pkg, rel, ta,"), loop.index("struct File {"))
        repair = loop[loop.index("if (!emusync::hasLocalKeys(it.pkg, rel)) continue;"):loop.index("struct File {")]
        self.assertIn("if (sdPkgRunning(it.pkg) || !sdAppPathSafe(appRoot, a)) continue;", repair)
        self.assertIn("nanobios::appFileWrite(a, emusync::dropLocalKeys(it.pkg, rel, ta), run)", repair)
        self.assertIn("std::string t = emusync::dropLocalKeys(it.pkg, rel, sdRepointFor(it.pkg, cardText, cardId));",
                      loop)
        self.assertIn("std::string tc = sdRepointFor(it.pkg, cardText, cardId);", loop)
        self.assertIn("if (emusync::dropLocalKeys(it.pkg, rel, ta) == emusync::dropLocalKeys(it.pkg, rel, tc)) "
                      "act = emusync::Act::None;", loop)
        self.assertNotIn("ta == emusync::repoint(", loop)
        into = loop[loop.index("std::string t = emusync::dropLocalKeys(it.pkg, rel, sdRepointFor("):]
        keep = into.index("t = emusync::keepLocalKeys(it.pkg, rel, t, appNow);")
        self.assertLess(into.index("!emusync::staleLocalKey(it.pkg, rel, appNow,"), keep)
        # What goes into the app is that text, never the card's as it is.
        self.assertLess(keep, into.index("nanobios::appFileWrite(f.a, t, run)"))
        self.assertNotIn("appFileWrite(f.a, cardText", loop)

    def test_a_broken_card_copy_holds_nothing_else_up(self):
        """A settings file on the card that is empty, cut or broken is refused before the emulator is
        stopped or written, and its record says so (NanoEmuSync_test has what follows from that). Its app
        folder is not held: held, an emulator installed again would take every other file from the card at
        each sync, over the player's later changes."""
        move, = nano_sources(["NanoSdMove.cpp"], util.thimsy_patch(text=True))
        at = move.index("emusync::settingsBroken(rel, cardText)) {")
        refused = move[at:move.index("continue;", at)]
        self.assertIn("emusync::cardRefused(&base, f.key, haveBase);", refused)
        self.assertNotIn("held", refused)
        self.assertIn("&& emusync::recordCounts(b->second, f.sc);", move[:at])
        self.assertLess(at, move.index("nanoseam::apps::forceStopWithin(it.pkg, 15000);", at))

    def test_a_file_deleted_on_the_card_is_looked_at_before_the_emulators_goes(self):
        """Deleted on the card: the emulator's copy is read before decide, so one only written again is deleted
        and one with other contents goes back (NanoEmuSync_test), and either only when the card's is gone for
        sure. A side emptied whole, or a folder gone from the card, loses its records before the first file is
        filled again: a sync cut off there would else have the rest deleted by the next one. They are blanked, not
        erased: for RetroArch's profiles the key alone says which are the player's. And whatever is done to a file,
        the card is still the one the sync began with, asked after its copy was read: another card put in
        meanwhile has the same path on the RG Cube, and its settings would go into the emulator unasked."""
        move, = nano_sources(["NanoSdMove.cpp"], util.thimsy_patch(text=True))
        loop = move[move.index("struct File {"):move.index("// An app folder made again counts as this card's")]
        look = loop.index("emusync::appContents(&b->second, f.sa, emusync::dropLocalKeys(it.pkg, rel, ta));")
        act = loop.index("emusync::Act act = emusync::decide(")
        self.assertLess(loop.index("const bool goneThere = haveBase && f.sc < 0 && b->second.card >= 0;"), look)
        self.assertLess(look, act)
        gate = loop.index("if (act == emusync::Act::DeleteApp || (act == emusync::Act::ToCard && goneThere)) {")
        self.assertIn("if (!missing(f.c) || !cardThere()", loop[gate:gate + 300])
        self.assertLess(gate, loop.index("switch (act) {"))
        there = loop.index("if (act != emusync::Act::None && !cardThere()) {")
        self.assertLess(loop.index("emusync::settingsBroken(rel, cardText)) {"), there)
        self.assertLess(there, loop.index("nanoseam::apps::forceStopWithin(it.pkg, 15000);"))
        self.assertIn("st.hash = emusync::hash(emusync::dropLocalKeys(it.pkg, rel, cardText));", loop)
        forget = loop.index("if (!forget.empty() && cardThere()) {")
        blank = loop.index("base[k] = emusync::State{};", forget)
        self.assertLess(blank, loop.index("saveBase();", forget))
        self.assertLess(loop.index("saveBase();", forget), loop.index("bool haveBase = "))


class MonitorModeDialogs(util.TestCase):
    def test_dialogs_clear_what_an_earlier_one_left(self):
        """Output Resolution, Main Screen and their two trials clear what a dialog closed without an
        answer (a raise of the overlay, a power hold) leaves set: the Dual-Screen App prompt's flag and a
        shader parameter's slider, which would take X's answer, and an information page's flags, which
        would draw that page instead."""
        text, = nano_sources(["NanoMenuMonitorMode.cpp"])
        self.assertIsNotNone(text)

        def body_of(name):
            start = text.index(f"void NanoMenu::{name}(")
            return text[start:text.index("\n}\n", start)]
        for name in ("monitorModeChooser", "monitorModeAsk", "mainScreenOpen", "mainScreenAsk"):
            body = body_of(name)
            self.assertLess(body.index("screenDialogClear();"), body.index("mPs3DlgThemeKey = "), name)
            self.assertLess(body.index("mPs3DlgThemeKey = "), body.index("mPs3DlgActive = true;"), name)
        clear = body_of("screenDialogClear")
        for left in ("mPs3DlgDualScreen = false; mPs3DlgDualScreenPkg.clear();", "mShaderParamEdit = -1;",
                     "mPs3DlgBinding = nullptr;", "mPs3DlgGameInfo = false;", "mPs3DlgHelp = false;"):
            self.assertIn(left, clear)

    def test_auto_mode_listed_once(self):
        """Item res1440row (build 44): Output Resolution lists each mode once. The entry Auto runs at is
        left out below Auto's row, which names it ("Auto (2560 x 1440)"), and the "(native)" mark is
        taken from the whole list, so it never moves to another rate at the native size. The choices
        X picks from are the rows shown."""
        text, = nano_sources(["NanoMenuMonitorMode.cpp"], util.thimsy_patch(text=True))
        self.assertIsNotNone(text)
        start = text.index("void NanoMenu::monitorModeChooser(")
        body = text[start:text.index("\n}\n", start)]
        self.assertIn("    mMonModeChoices = monmode::withoutAuto(all, list.autoMode,\n"
                      "                                           monmode::nativeIndex(all, list.nativeWidth, "
                      "list.nativeHeight), &native);\n", body)
        self.assertIn("mPs3DlgOptions.push_back(autoWords(modeLabel(list.autoMode)));", body)
        self.assertIn("mPs3DlgOptions.push_back((int)i == native ? nativeWords(label) : label);", body)
        self.assertIn("const std::string label = modeLabel(mMonModeChoices[i]);", body)
        self.assertNotIn("nativeIndex(mMonModeChoices", body)
        self.assertLess(body.index("withoutAuto("), body.index("for (size_t i = 0; i < mMonModeChoices.size(); i++)"))

    def test_x_and_o_answer_only_the_prompt(self):
        """Other dialogs close the Dual-Screen App prompt without clearing its flag too (a power hold,
        the Quick Menu, Game Settings). X and O drop a flag left set unless the open dialog is the
        prompt, before they would answer it: else X on Performance Mode's Normal would put the
        prompt's app on the run-on-primary list instead of choosing Normal."""
        patch = util.thimsy_patch(text=True)
        rel = f"{NANO}/NanoMenuPS3Menu.cpp"
        text = arrangement.shipped_text(patch, rel)
        whole = text is not None
        if not whole:
            text = section_new_side(patch, rel)
        title = '"Dual-Screen App"'
        guard = f"if (mPs3DlgDualScreen && mPs3DlgTitle != {title}) {{"
        lines = [line.strip() for line in text.split("\n")]
        consumers = [lines[i + 3] for i in range(len(lines) - 3) if lines[i].startswith(guard)
                     and lines[i + 1:i + 3] == ["mPs3DlgDualScreen = false; mPs3DlgDualScreenPkg.clear();", "}"]]
        self.assertEqual(consumers, ["if (mPs3DlgDualScreen) {", "if (mPs3DlgActive && mPs3DlgDualScreen) {"])
        # The prompt sets that title (openDualScreenPrompt), where the text shows it.
        if "void NanoMenu::openDualScreenPrompt(" in text or whole:
            self.assertIn(f"mPs3DlgTitle = {title};", text)


class UsbDockWiring(util.TestCase):
    def test_nano_uses_the_usbguard_helpers(self):
        """Item nanousb (build 43): Nano's USB and sleep code calls the helpers test_usbguard runs.
        The stuck-transfer watchdog sets the functions up again; the card scans wait for a computer's
        writes; File Transfer waits for a steady device port, its worker stops when the port turns
        host; and a docked or newly docked Cube wakes, from the USB-C thread and from Nano's own sleep."""
        patch = util.thimsy_patch(text=True)
        mtp, menu, inp = (nano_side(patch, rel) for rel in ("NanoMenuMtp.cpp", "NanoMenu.cpp",
                                                                       "NanoMenuInput.cpp"))
        self.assertIn("    if (mMtpStall.update(look, now)) {\n", mtp)
        stuck = mtp[mtp.index("    if (mMtpStall.update(look, now)) {\n"):mtp.index("    } else if (mMtpStall.takeStopNotice()) {\n")]
        self.assertIn("        usbApplyAsync(usbModeProp());\n", stuck)
        # The watchdog is told whether that can be done now, so a reset is put off and not lost.
        self.assertIn("    look.canReset = mUsbOnline && mUsbRoleOk && !mUsbApplying;\n", mtp)
        self.assertIn("        look.files = mtpHostWriteFiles(pid, &look.filesUnread);\n", mtp)
        # Test 48: "stopped" is logged once per stop, after kStallNoticeMs with no progress, not at
        # every pause of a copy the card throttles.
        self.assertIn("    } else if (mMtpStall.takeStopNotice()) {\n", mtp)
        self.assertNotIn("wasWatching", mtp)
        # A stop the card keeps busy is never told as stopped, but keeps the Cube awake: told once.
        self.assertIn("    } else if (mMtpStall.takeBusyNotice()) {\n", mtp)
        self.assertIn('property_set("sys.gammaos.nano.mtp_writing", writing ? "1" : "0");', mtp)
        self.assertIn("    const bool roleOk = mUsbRole.update(udc, host, now);\n    mUsbRoleOk = roleOk;\n", mtp)
        self.assertIn("    if (!roleOk) return;\n", mtp)
        self.assertIn("mUsbOnline && mUsbRoleOk && usbModeProp() == mode; attempt++) {", mtp)
        self.assertIn("            mUsbRole.plugged();", mtp)
        self.assertIn("            dockTick();\n", mtp)
        self.assertIn('        property_set("sys.gammaos.nano.dowake", "1");\n', mtp)
        self.assertIn('writeSmallFile("/sys/power/wake_lock", "nano_dock 60000000000");', mtp)
        # Review round 3: under an app, gammapad wakes it on a button while Nano holds nano_dock
        # outside its own sleep loop (test_gammapad checks gammapad's side).
        self.assertIn("usbguard::dockPadWake(mDockHeld, mInDrmSleep.load(std::memory_order_relaxed));", mtp)
        self.assertIn('property_set("sys.gammaos.nano.dockwake", padWake ? "1" : "0");', mtp)
        # Review round 2: awake through a stall's reset, the threads read only near a link, and a
        # dock notice not shown yet dropped at an unplug.
        self.assertIn("    const bool inUse = usbguard::mtpInUse(active, mMtpStall.watching());\n", mtp)
        self.assertIn('    if (inUse) writeSmallFile("/sys/power/wake_lock", "nano_mtp 60000000000");\n', mtp)
        self.assertIn('    if (!inUse) writeSmallFile("/sys/power/wake_unlock", "nano_mtp");\n', mtp)
        self.assertNotIn('if (active) writeSmallFile("/sys/power/wake_lock"', mtp)
        self.assertIn("    if (!usbguard::readMtpThreads(up, mMtpLookUpMs, now)) mMtpLookPid = 0;\n", mtp)
        # Since build 44 (item docknotice2) the notice on screen goes once it is no longer true, the
        # dock gone among those reasons.
        self.assertIn("    } else if (shown && !typec::noticeHolds(shown, w, now, mTypecUnpluggedMs)) {\n", mtp)
        # The periodic ROM rescan and the library scans that wait for storage; those wait for the
        # File Explorer's own copy too, whose files have their names from the first byte.
        self.assertIn("(now - mBgScanLastMs) > 30000)));\n"
                      "                    if (due && !mtpWritingNow()) {\n"
                      "                        if (mSetupWizardActive) mSetupScan.start(setupScanPlaces());\n"
                      "                        forceRescanAllSystems();\n", menu)
        for kind in ("music", "photo", "video"):
            self.assertIn(f"{kind}StorageReady() && !mtpWritingNow() && !mFeOp)\n", menu)
        # Nano's own sleep: uevents with EPOLLWAKEUP, a dock connected, a button while docked.
        self.assertIn("socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT)", inp)
        self.assertIn("usbguard::dockWakeInput(wake.type, wake.code, wake.value, sleepDocked)", inp)
        self.assertIn("            if (dockWake.update(sleepDocked)) {\n", inp)

    def test_the_write_buffer_is_wired(self):
        """Owner 2026-12-07 (wbuf-1 to wbuf-4): the kernel's write buffer is 32 MB from boot (init, before
        Nano runs), sized by the Nano process that holds the USB-C lock on a thread of its own
        (nano-wbuf), never on the render thread; it writes vm.dirty_bytes and half of it as
        vm.dirty_background_bytes only when the controller asks (its first look and the end of all
        writing ask for 32 MB); it looks every 100 ms only while something is written. The stall
        watch counts the copy's storage as pending while it is busy."""
        patch = util.thimsy_patch(text=True)
        mtp, rc, bp = (nano_side(patch, rel) for rel in ("NanoMenuMtp.cpp", "gammaos-nano.rc", "Android.bp"))
        # The boot default, before Nano runs.
        self.assertIn("on post-fs-data\n    write /proc/sys/vm/dirty_bytes 33554432\n"
                      "    write /proc/sys/vm/dirty_background_bytes 16777216\n", rc)
        genfs = section_new_side(patch, "system/sepolicy/private/genfs_contexts")
        for name in ("dirty_bytes", "dirty_background_bytes"):
            self.assertIn(f"genfscon proc /sys/vm/{name} u:object_r:proc_dirty:s0\n", genfs)
        self.assertIn("allow bootanim proc_dirty:file w_file_perms;\n",
                      section_new_side(patch, "system/sepolicy/private/bootanim.te"))
        # The sysctls, written by the lock holder's thread only when the cap changes: their names and
        # the order of the two writes in the shared NanoWriteBufferCap.h (thimsy-session applies the
        # same rules on Linux, W40-D8f), the writes themselves in the firmware's WriteBuffer seam.
        cap, fw = nano_sources(["NanoWriteBufferCap.h", "platform/firmware/WriteBuffer.cpp"], patch)
        self.assertIn('constexpr const char* kDirtyBytes = "/proc/sys/vm/dirty_bytes";\n', cap)
        self.assertIn('constexpr const char* kDirtyBackgroundBytes = "/proc/sys/vm/dirty_background_bytes";\n', cap)
        self.assertIn("inline int64_t backgroundFor(int64_t cap) { return cap / 2; }\n", cap)
        self.assertIn("inline bool backgroundFirst(int64_t cap, int64_t was) { return was >= 0 && cap < was; }\n", cap)
        self.assertIn("    if (backgroundFirst(cap, was))\n"
                      "        return writeSmall(kDirtyBackgroundBytes, background) && writeSmall(kDirtyBytes, limit);\n"
                      "    return writeSmall(kDirtyBytes, limit) && writeSmall(kDirtyBackgroundBytes, background);\n", fw)
        self.assertIn("bool wbufSetCap(int64_t cap, int64_t was) { return nanoseam::writebuffer::setCap(cap, was); }", mtp)
        self.assertIn("        mTypecLockFd = fd;   // held until the process exits\n        writeBufferStart();", mtp)
        loop = SdAdoptWiring.body(mtp, "void NanoMenu::writeBufferLoop() {")
        self.assertIn('pthread_setname_np(pthread_self(), "nano-wbuf");', loop)
        self.assertIn("        const writebuf::Step step = ctl.look(looks, kb >= 0 ? kb * 1024 : -1, now);\n", loop)
        self.assertIn("        if (step.cap >= 0) {\n            if (wbufSetCap(step.cap, written)) {\n", loop)
        self.assertEqual(loop.count("wbufSetCap("), 1)
        self.assertIn("        const int64_t wait = now + step.nextMs - mtpNowMs();\n", loop)
        self.assertIn("                ctl.writeFailed();", loop)
        self.assertIn('pollfd p = {mounts, POLLPRI, 0};', loop)
        # The mount table is watched before the devices are first looked for: a card mounted in between is seen.
        self.assertLess(loop.index('open("/proc/self/mountinfo"'), loop.index("disks = wbufFindDisks();"))
        # Started only from the USB-C thread once it holds the lock: nowhere else in Nano.
        texts = [nano_side(patch, rel) for rel in self.nano_files(patch)]
        self.assertIn("NanoMenuMtp.cpp", self.nano_files(patch))
        calls = sum(t.count("writeBufferStart();") - t.count("void writeBufferStart();") for t in texts)
        self.assertEqual(calls, 1)
        # 100 ms only while something is written; 32 MB at the first look and whenever nothing is.
        wb, = nano_sources(["NanoWriteBuffer.h"], patch)
        self.assertIn("constexpr int64_t kLookMs = 100;", wb)
        self.assertIn("constexpr int64_t kLightLookMs = 1000;", wb)
        self.assertIn("constexpr int64_t kIdleCap = 32 * kMiB;", cap)
        cpp, = nano_sources(["NanoWriteBuffer.cpp"], patch)
        self.assertIn("    st.nextMs = fast_ ? kLookMs : kLightLookMs;\n", cpp)
        self.assertIn("    int64_t want = kIdleCap;\n    if (fast_) {\n", cpp)
        # Built into Nano and its unit tests.
        self.assertEqual(bp.count('"NanoWriteBuffer.cpp",'), 2)
        # The stall watch: the copy's files first, then whether their storage is busy; the whole
        # system's backlog counts only while the copy's devices are not known (review 49).
        self.assertIn("        look.files = mtpHostWriteFiles(pid, &look.filesUnread);\n"
                      "        look.pendingIo = mtpStoragePending(threadWaiting, mtpStorageBusy(look.files, now),\n"
                      "                                           !mMtpStall.copyDevs(look.files).empty());\n", mtp)
        self.assertIn("    if (devsKnown) return false;", mtp)
        self.assertIn("        f.dev = st.st_dev;\n", mtp)
        self.assertIn("    return writebuf::storageBusy(shared.busy, devs, nowMs);\n", mtp)
        # nano-wbuf is detached and outlives the process's static teardown (the build 51 tombstone: "pthread_mutex_lock
        # called on a destroyed mutex" in writeBufferLoop, wbufexit52): the mutex it locks is a heap object that is
        # never freed, not a NanoMenu member or a static object, and the thread holds no other lock.
        self.assertIn("    static WbufShared* const shared = new WbufShared;   // leaked on purpose\n", mtp)
        self.assertIn("    WbufShared& shared = wbufShared();", loop)
        self.assertEqual(loop.count("std::lock_guard<std::mutex>"), 1)
        self.assertIn("std::lock_guard<std::mutex> g(shared.lock);", loop)
        self.assertNotIn("mWbufLock", mtp)
        self.assertNotIn("mWbufBusy", mtp)
        self.assertNotIn("mWbufLock", nano_side(patch, "NanoMenu.h"))
        self.assertNotIn("static std::mutex", loop)
        # Only the copy's own storage: the watched files' devices, not those of files written lately.
        self.assertIn("    const std::vector<uint64_t> devs = mMtpStall.copyDevs(files);\n", mtp)
        # Writes in flight apart from reads, from each device's inflight file.
        self.assertIn('        d.inflight = std::string(sys) + "/inflight";\n', mtp)
        self.assertIn("            wbufReadInflight(d.inflight, l.stat);\n", loop)
        self.assertIn("    return usbguard::storagePending(threadWaiting, kb, storageBusy, devsKnown);\n", mtp)

    @staticmethod
    def nano_files(patch):
        """Nano's C++ files the patch creates or changes."""
        prefix = f"diff --git a/{NANO}/"
        out = []
        for line in patch.split("\n"):
            if line.startswith(prefix):
                rel = line[len(prefix):].split(" b/", 1)[0]
                if rel.endswith((".cpp", ".h")) and "/" not in rel:
                    out.append(rel)
        return out

    def test_nano_finds_the_mtp_host(self):
        """Item mtpproc (build 44): on the Cube MTP runs in android.process.media, not in the media
        module, so Nano finds the host by the MTP endpoints it has open (usbguard::pickMtpHost) in the
        apply worker, the watchdog and the activity looks, pins that process, and looks at the
        stall's files below FUSE (usbguard::storageLookPath)."""
        patch = util.thimsy_patch(text=True)
        mtp = nano_side(patch, "NanoMenuMtp.cpp")
        kept = nano_side(patch, "NanoMenuMtp.cpp")
        for gone in ("mtpMediaModulePid", "mtpIsMediaModule", "mtpSetMediaModuleAdj",
                     '"com.android.providers.media.module"'):
            self.assertNotIn(gone, kept)
        self.assertIn("        if (usbguard::isMtpEndpoint(tgt)) holds = true;\n", mtp)
        self.assertIn("    h.pid = usbguard::pickMtpHost(found);\n", mtp)
        self.assertIn("                    const int pid = mtpFindHost().pid;\n", mtp)
        self.assertIn("        mtpPinHost(hostPid);\n", mtp)
        self.assertIn("    const MtpHost mtpHost = mtpFindHost();\n", mtp)
        self.assertIn("            mtpPinHost(pid);\n", mtp)
        self.assertIn("    if (up && mMtpHostSearch.due(mMtpLookPid > 0, mMtpLookByEndpoints, now)) {\n", mtp)
        self.assertIn("        const MtpHost host = mtpFindHost(scanAll, &scanned);\n", mtp)
        self.assertIn("    if (mMtpLookPid > 0 && !mtpSameHost(mMtpLookPid, mMtpLookName)) {\n", mtp)
        self.assertIn("        if (!usbguard::storageLookPath(tgt, lower)) continue;\n", mtp)
        self.assertIn("        if (stat(lower.empty() ? p : lower.c_str(), &st) != 0) {\n",
                      mtp)
        # The host search reads /proc only: it writes nothing.
        body = mtp[mtp.index("MtpHost mtpFindHost(bool scanAll, bool* scanned) {"):]
        body = body[:body.index("\n}\n")]
        self.assertNotIn("writeSmallFile", body)
        self.assertNotIn("property_set", body)

    def test_adbds_usb_side_waits_while_docked(self):
        """Item usbhostloop (build 44): docked, adbd opened its USB function every second and init set
        the whole gadget up again each time. While the USB-C port has no gadget, Nano's USB-C thread
        sets sys.gammaos.nano.adb_usb_pause (usbguard::AdbUsbPause, test_usbguard) and init copies it to
        sys.usb.adb.disabled, which makes adbd wait at its next open of the function. Nano never sets
        the functions to none for it: init.usb.configfs.rc then stops adbd, and adb over Wi-Fi with it."""
        patch = util.thimsy_patch(text=True)
        mtp, rc = (nano_side(patch, rel) for rel in ("NanoMenuMtp.cpp", "gammaos-nano.rc"))
        self.assertIn("            dockTick();\n            adbUsbTick();\n"
                      "            if (!mWorkerExit.pauseMs(500)) return;", mtp)
        kept = nano_side(patch, "NanoMenuMtp.cpp") + "\n"
        body = kept[kept.index("void NanoMenu::adbUsbTick() {"):]
        body = body[:body.index("\n}\n")]
        # One process says it (the USB-C lock's holder), and its first look always does.
        self.assertIn("    if (mTypecLockFd < 0) return;\n", body)
        self.assertIn("    const bool noGadget = typecHostPartner() || !udcPresent();\n", body)
        self.assertIn("    if (first) mAdbUsbPause.reset(noGadget, now);\n", body)
        self.assertIn("mAdbUsbPause.update(noGadget, now);\n", body)
        self.assertIn('    property_set("sys.gammaos.nano.adb_usb_pause", paused ? "1" : "0");\n', body)
        for word in ("system(", "gammaos-net", "sys.usb.config", "ctl.", "usbApplyAsync"):
            self.assertNotIn(word, body)
        for v in "01":
            self.assertIn(f"on property:sys.gammaos.nano.adb_usb_pause={v}\n    setprop sys.usb.adb.disabled {v}\n", rc)
        # Review44 round 3: a Nano that stops (the home exits at a game, a crash) leaves no pause
        # behind, whichever of the two held the USB-C lock; the holder says it again if the other's stop
        # cleared it while the port is still the host.
        kept_rc = nano_side(patch, "gammaos-nano.rc") + "\n"
        for svc in ("gammaos-nano", "gammaos-nano-overlay"):
            hook = kept_rc[kept_rc.index(f"on property:init.svc.{svc}=stopped\n"):]
            hook = hook[:hook.index("\n\n")]
            self.assertIn("    setprop sys.gammaos.nano.adb_usb_pause 0", hook)
        self.assertIn('        if (!paused || property_get_bool("sys.gammaos.nano.adb_usb_pause", false)) return;\n'
                      '        property_set("sys.gammaos.nano.adb_usb_pause", "1");\n', body)
        # adbd waits on that property (packages/modules/adb/daemon/usb.cpp), where an AOSP tree is here.
        usb = os.path.join(util.AOSP, "packages/modules/adb/daemon/usb.cpp")
        if os.path.isfile(usb):
            self.assertIn('kPropertyUsbDisabled = "sys.usb.adb.disabled";', util.slurp(usb, text=True))


class FileJobWiring(util.TestCase):
    def test_the_stand_in_knows_the_same_volume_roots(self):
        """NanoFileJob's tests are built with a stand-in for NanoScraper.h: its isVolumeRoot (which folders a
        copy or a scrape never makes) is the real one, or those tests would hold another rule."""
        def rule(text):
            at = text.index("inline bool isVolumeRoot(")
            return text[at:text.index("\n}\n", at)]
        with open(os.path.join(FILEJOB_STUBS, "NanoScraper.h"), encoding="utf-8") as f:
            stand_in = f.read()
        self.assertEqual(rule(stand_in), rule(nano_side(util.thimsy_patch(text=True), "NanoScraper.h")))


class ScrapeSkipWiring(util.TestCase):
    def test_the_scraper_uses_the_scrape_plan(self):
        """Boxart scraper (build 44): the scrape service checks the cover and fan art on disk before
        the lookup and makes no request when nothing is left, still reporting the art it kept; a
        failed lookup reports only a real "not found", without the kept art; every home adds those
        to the game's entry without wiping it, saves when the service did not know the game and how
        it was asked (search name, platform, ROM file), and leaves the game out for 24 hours (not
        with Overwrite, not for Scrape This Game). Only a real answer counts as "not found": a
        TheGamesDB error code or a ScreenScraper reply without "response" is a failure. An Android
        Games helper icon is no kept cover. An SD move writes no empty gamelist entry. A game whose
        metadata is in neither Nano's index nor its ES-DE gamelist (read first) goes in the job as
        needMeta and is looked up for it, keeping its art (a hand-picked cover stays manual); a failed
        lookup for it still adds the kept art."""
        patch = util.thimsy_patch(text=True)
        worker, queue, scraper, home, header, sdmove, planh = (nano_side(patch, rel) for rel in (
            "NanoScrapeWorker.cpp", "NanoScrapeQueue.cpp", "NanoScraper.cpp", "NanoMenuScraper.cpp", "NanoMenu.h",
            "NanoSdMove.cpp", "NanoScrapePlan.h"))
        self.assertIn("        const std::string haveBox = box ? existingArt(j.art.box, j.art.keep) : std::string();\n",
                      worker)
        self.assertIn("        const std::string haveFan = fan ? existingArt(j.art.fan, j.art.keep) : std::string();\n",
                      worker)
        self.assertIn("        const ScrapePlan plan = planScrape(j.art.keep, box, !haveBox.empty(), fan, !haveFan.empty(),\n"
                      "                                           !j.extras.empty(), w.extras.size(), j.needMeta);\n",
                      worker)
        self.assertIn("        if (!plan.lookup) {   // it has its art, extra media and metadata: no request\n", worker)
        nothing = worker[worker.index("if (!plan.lookup) {"):worker.index("        // Not asked for when the answer is known")]
        self.assertNotIn("scrapeRom(", nothing)
        self.assertTrue(nothing.rstrip().endswith("return;\n        }"), nothing[-200:])   # and no lookup after it
        # A game without metadata (scrape44-9): looked up for it, its art kept, a full result.
        self.assertIn("        w.extrasOnly = !box && !fan && !j.extras.empty() && !j.needMeta;\n", worker)
        self.assertIn("j.queryName, &w.extras, cancelled, j.art, plan.meta);\n", worker)
        self.assertIn("        if (w.r.matched) w.r.ok = !w.r.boxFile.empty() || !w.r.fanFile.empty() || plan.meta;\n",
                      worker)
        self.assertIn('        if (j.needMeta) o.set("needMeta") = njson::Value::makeBool(true);\n', queue)
        self.assertIn('        j.needMeta = o.getBool("needMeta", false);\n', queue)
        self.assertIn("    if (engine == ENGINE_OFF || (!wantBox && !wantFan && !metaOnly && (!extras || extras->empty()))) {\n",
                      scraper)
        self.assertIn("    if (!wantBox && !wantFan && (!extras || extras->empty())) { r.matched = true; return r; }\n",
                      scraper)
        # Every system's gamelist is queued first, then each is waited for, the watchdog told between.
        self.assertIn("            esdeEnsureGamelistLoaded(sysIdx, kGlNow);\n"
                      "            mRenderHeartbeat.fetch_add(1, std::memory_order_relaxed);", home)
        self.assertIn("        if (!overwrite) {\n"
                      "            esdeEnsureGamelistLoaded(sysIdx, kGlWait);\n"
                      "            mRenderHeartbeat.fetch_add(1, std::memory_order_relaxed);\n"
                      "        }\n", home)
        self.assertLess(home.index("esdeEnsureGamelistLoaded(sysIdx, kGlNow);"),
                        home.index("esdeEnsureGamelistLoaded(sysIdx, kGlWait);"))
        # A hand-picked cover stays manual when a lookup brings only its metadata.
        self.assertIn("                e.scraper = nanoscraper::resultScraper(it->second.scraper, !it->second.box.empty(), "
                      "!e.box.empty(),\n", home)
        self.assertLess(home.index("nanoscraper::resultScraper("), home.index("esdeGamelistPushScrape(p.first, e);"))
        self.assertIn("            j.needMeta = nanoscraper::metadataMissing(overwrite, wantBox || wantFan || !j.extras.empty(),\n"
                      "                                                      se && nanoscraper::lookedUp(se->scraper), se && hasMeta(*se),\n"
                      "                                                      gl != mEsdeGamelistMeta.end() && hasMeta(gl->second));\n",
                      home)
        self.assertIn("                    if (!j.wantBox && !j.wantFan && j.extras.empty() && !j.needMeta) continue;\n", home)
        self.assertLess(home.index("esdeEnsureGamelistLoaded(sysIdx, kGlWait);"), home.index("j.needMeta = "))
        self.assertLess(home.index("j.needMeta = "), home.index("j.extras.empty() && !j.needMeta) continue;"))
        # Only the full scrape sets it: Scrape This Game always looks the game up.
        self.assertEqual(home.count("j.needMeta = "), 1)
        self.assertIn("            p.done++; p.skip++;\n", worker)
        self.assertIn("                e.artOnly = true;\n", worker)
        self.assertIn("        e.notFound = rememberNotFound(w.r.notFound, w.r.networkFail, cancelled());\n", worker)
        # A failed lookup adds the kept art when no cover or fan art was left to fetch.
        self.assertIn("            const int kept = keptArtAfterFailure(w.box, w.fan, r.kept);\n"
                      "            if (e.notFound || kept) {\n", worker)
        self.assertIn("                if (e.notFound) {\n"
                      "                    a.scraper = e.scraper; a.notFound = true;\n", worker)
        self.assertIn("                if (kept & 1) a.box = r.boxFile;\n"
                      "                if (kept & 2) a.fan = r.fanFile;\n"
                      "                a.kept = kept;\n"
                      "                a.artOnly = true;\n", worker)
        self.assertIn("std::string existingArt(const std::string& to, bool keep) {\n", scraper)
        self.assertNotIn("static std::string existingArt(", scraper)
        self.assertIn('    if (r.artOnly) o.set("artonly") = njson::Value::makeBool(true);\n', queue)
        self.assertIn('    r->notFound = o.getBool("nf");\n', queue)
        self.assertIn('    r->plat = o.getInt("nfplat");\n', queue)
        self.assertIn('    r->file = o.getString("nffile");\n', queue)
        self.assertIn('    r->matched = o.getBool("matched");\n', queue)
        self.assertIn("            e.plat = jobs[i].engine == (int)ENGINE_THEGAMESDB ? jobs[i].plat.tgdb : jobs[i].plat.ss;\n",
                      worker)
        self.assertIn("            e.file = romStamp(jobs[i].romPath);\n", worker)
        self.assertIn("        e.matched = w.r.matched;\n", worker)
        self.assertIn("        nanoscraper::NotFoundNote notFound;\n", header)
        self.assertIn('        e.notFound.at = (long long)it.getInt("nfwhen", 0);\n', home)
        self.assertIn('        e.notFound.ask.plat = it.getInt("nfplat", 0);\n', home)
        self.assertIn('        e.notFound.ask.file = it.getString("nffile");\n', home)
        self.assertIn('            o.set("nfwhen") = njson::Value::makeNumber((double)kv.second.notFound.at);\n', home)
        self.assertIn('            if (a.plat) o.set("nfplat") = njson::Value::makeNumber((double)a.plat);\n', home)
        self.assertIn("                ask.plat = engPlat;\n", home)
        self.assertIn("                ask.file = nanoscraper::romStamp(rom);\n", home)
        self.assertIn("                if (nanoscraper::notFoundWaits(overwrite, false, it->second.notFound, ask, now)) continue;\n",
                      home)
        self.assertIn("            if (e.artOnly) {\n", home)
        self.assertIn("                nanoscraper::mergeKeptArt(&o.box, &o.fan, &o.artKept, e.box, e.fan, e.artKept);\n", home)
        self.assertIn("                nanoscraper::noteLookup(&o.notFound, e.notFound, e.matched);\n", home)
        self.assertIn("            e.artOnly = r.artOnly;\n", home)
        self.assertIn("            e.matched = r.matched;\n", home)
        # The name a game was found under goes from the job to its entry, and into the next job for it.
        self.assertIn("        e.query = jobs[i].queryName;\n", worker)
        self.assertIn('    put("query", r.query);\n    if (r.notFound) {\n', queue)
        self.assertIn('    r->query = o.getString("query");\n', queue)
        self.assertIn("            e.search = r.query;\n", home)
        self.assertIn('        e.search = it.getString("search");\n', home)
        self.assertIn('        if (!kv.second.search.empty()) o.set("search") = njson::Value::makeString(kv.second.search);\n',
                      home)
        self.assertIn("                query = nanoscraper::searchName(", home)
        self.assertIn("            j.queryName = query;\n", home)
        # Edit Title and Reset Boxart take that name back; the wait for extra media is the same game's only.
        menu = nano_side(patch, "NanoMenuPS3Menu.cpp")
        title = menu[menu.index('openOskForPassword("Edit Title"'):]
        title = title[:title.index("mPs3CatsStale = true;")]
        self.assertIn("nanoscraper::forgetSearch(!e.box.empty() || !e.fan.empty(), &e.search, &e.artLater);\n"
                      "                saveScrapeIndex();\n", title)
        reset = home[home.index("void NanoMenu::resetBoxart("):home.index("bool NanoMenu::scraperBoxartEnabled()")]
        self.assertLess(reset.index("e.box.clear();"), reset.index("nanoscraper::forgetSearch(!e.fan.empty(), "))
        self.assertIn("nanoscraper::sameGameAsked(it->second.search, it->second.notFound, e.search)) {\n"
                      "                missing = it->second.extrasMissing;\n", home)
        self.assertIn("            scrapeJobAddExtras(sysIdx, j, extraTypes, overwrite,\n"
                      "                               it != mScrapeIndex.end() && it->second.notFound.at > 0);\n", home)
        # Only the full scrape checks it: Scrape This Game builds its job without it.
        self.assertEqual(home.count("notFoundWaits("), 1)
        # scrapenet59: with no connection every request says so, in words every language file has, and
        # the notice of a background scrape shows that in place of "0 with art, 36 not found".
        self.assertEqual(scraper.count("        requestFailed(r, trDyn("), 3)
        for service in ("ScreenScraper", "TheGamesDB", "TheGamesDB images"):
            self.assertIn('        requestFailed(r, trDyn("%s request failed")); return r;\n' % service, scraper)
        self.assertIn("        tNoConnection = noConnection(rc, osErrno, lookupUs > 0 || sent > 0);\n", scraper)
        self.assertLess(scraper.index("    tNoConnection = false;\n"), scraper.index("curl_easy_perform(h)"))
        offline = "No network connection. Connect to the Internet and try again."
        self.assertIn('constexpr const char* kNoConnectionText = "%s";\n' % offline, planh)
        self.assertIn("    r.unanswered = true;\n"
                      "    r.offline = r.offline || tNoConnection;\n", scraper)
        self.assertIn("    gotNoAnswer(r);\n"
                      "    r.networkFail = true;\n"
                      "    r.error = text;\n", scraper)
        self.assertEqual(patch.count('+ "%s": "' % offline), 21)
        # A cover, fan art, video or manual that did not download for it says so too, whichever service it is
        # from; one the server does not have, or that could not be saved here, does not.
        self.assertIn("    if (got == Got::No) gotNoAnswer(*r);\n    return got == Got::No;\n", scraper)
        self.assertEqual(scraper.count("unreachable |= takeArt("), 4)
        self.assertIn("        if (got == Got::Gone) continue;\n"
                      "        if (got != Got::Yes) {\n"
                      "            x.offline = got == Got::No && tNoConnection;\n", scraper)
        self.assertIn("                    if (got) reason.reached();\n"
                      '                    else if (x.offline && !cancelled()) reason.failed("", true, true);\n', worker)
        # Every lookup's end joins the reason, and the progress shows what stands after each game.
        self.assertIn("            if (w.r.networkFail || w.r.offline) {\n"
                      "                // The lookup was answered, also when a picture then failed at its own host.\n"
                      "                if (w.r.matched && !w.r.offline) reason.connected();\n"
                      "                reason.failed(w.r.error, w.r.unanswered, w.r.offline);\n"
                      "            } else if (w.r.matched || w.r.notFound) {\n"
                      "                reason.reached();\n", worker)
        # Why no more games are asked for (no room, the account refused) comes before all of them.
        self.assertIn("                reason.stopped(stop);\n"
                      "                p.error = reason.shown(p.hits);\n", worker)
        self.assertNotIn("p.error = \"", worker)
        self.assertIn("        p.error = reason.shown(p.hits);\n", worker)
        # The last progress too: a cancel can come before the last game's finish().
        self.assertIn("                    run.p.error = run.reason.shown(run.p.hits);\n"
                      "                    run.p.what.clear();\n", worker)
        # The notice holds the longest reason (Thai takes over 200 bytes).
        self.assertIn("        char msg[512];", home)
        self.assertIn("        mScrapeError = p.error.empty() ? std::string() : scrapeErrorText(p.error);", home)
        # After a failure the name is looked up again: with Wi-Fi gone, curl's own copy would hide it.
        self.assertIn("    if (tLookupAgain) curl_easy_setopt(h, CURLOPT_DNS_CACHE_TIMEOUT, 0L);\n", scraper)
        self.assertIn("    tLookupAgain = rc != CURLE_OK;\n", scraper)
        self.assertLess(home.index("else if (p.hits == 0 && !p.error.empty())"),
                        home.index('trDyn("Scrape finished: %d with art, %d not found")'))
        # Only a real answer is "not found".
        self.assertIn('        if (code != 200) { r.networkFail = true; r.error = trDyn("TheGamesDB: bad response"); return r; }\n',
                      scraper)
        self.assertIn('    if (!root.isObject() || !root.find("response") || !root.find("response")->isObject()) {\n',
                      scraper)
        self.assertIn("        if (nanoscrapefetch::pictureThere(stem + e) && !isAndroidGamesIcon(stem + e)) return stem + e;\n",
                      scraper)
        self.assertIn("        if (Game* g = at(kv.first)) g->se = &e;\n", sdmove)

    def test_the_scrape_service_stays_awake(self):
        """Item scrapewait (build 44): the scrape service holds the timed nano_scrape wakelock from its
        start, armed again by the progress reporter and let go at every exit; init gives it
        BLOCK_SUSPEND. Every wait is kScrapeRecheckSecs (24 hours), the missing extra media's too."""
        patch = util.thimsy_patch(text=True)
        worker, home, plan = (nano_side(patch, rel) for rel in (
            "NanoScrapeWorker.cpp", "NanoMenuScraper.cpp", "NanoScrapePlan.h"))
        rc = nano_side(patch, "gammaos-nano.rc")
        self.assertIn("constexpr long long kScrapeRecheckSecs = 24LL * 3600;\n", plan)
        self.assertNotIn("30LL * 24 * 3600", plan)
        self.assertIn("    return recheckWaits(note.at, now);\n", plan)
        self.assertIn("nanoscraper::extrasMissingWaits(overwrite, recheck, se->extrasCheckedAt,", home)
        self.assertIn("        if (waits && (se->extrasMissing & (1 << t))) continue;\n", home)
        self.assertNotIn("kScrapeRecheckSecs", home)
        self.assertIn('constexpr const char* kScrapeWakeLock = "nano_scrape";', plan)
        self.assertIn('    writeWakeNode("/sys/power/wake_lock", scrapeWakeLockLine());\n', worker)
        self.assertIn('    writeWakeNode("/sys/power/wake_unlock", kScrapeWakeLock);\n', worker)
        main = worker[worker.index("int main() {"):]
        self.assertTrue(main.startswith("int main() {\n    Run run;\n    stayAwake(&run.awakeMs);"))
        self.assertEqual(main.count("sleepAllowed();"), 3)
        # Nothing to scrape: the last run's results and progress, which a home may still have to read, stay.
        early = main[:main.index("return 1;")]
        self.assertIn("claimed = claimRequest(run.token);", early)
        self.assertTrue(early.rstrip().endswith("sleepAllowed();"))
        for writes in ("O_TRUNC", "writeProgress("):
            self.assertNotIn(writes, early)
        self.assertIn("            writeProgress(run.p);\n            sleepAllowed();\n            return 1;\n", main)
        self.assertLess(main.rindex("writeProgress(run.p);"), main.rindex("sleepAllowed();"))
        self.assertLess(main.rindex("sleepAllowed();"), main.rindex("return 0;"))
        reporter = worker[worker.index("    void reporter() {"):worker.index("    void go();")]
        self.assertIn("            if (finished) break;\n            stayAwake(&awakeMs);\n", reporter)
        service = rc[rc.index("service gammaos-nano-scrape "):rc.index("on property:sys.gammaos.nano.scrape_run=*")]
        self.assertIn("    capabilities DAC_OVERRIDE DAC_READ_SEARCH BLOCK_SUSPEND\n", service)

    def test_a_waiting_request_keeps_what_it_was_queued_with(self):
        """The home and the service name a game by the same key (jobKeyText has the region in it): the
        region goes in the request, and the service scrapes with that one, not with today's setting. Both
        leave a game out by one rule (runHasJob; NanoScrapeQueue_test has its cases)."""
        patch = util.thimsy_patch(text=True)
        worker, queue = (nano_side(patch, rel) for rel in ("NanoScrapeWorker.cpp", "NanoScrapeQueue.cpp"))
        self.assertIn("    q.region = base.region;", queue)
        self.assertLess(queue.index("    q.region = base.region;"), queue.index("jobKey(q, j, c, j.art.keep)"))
        self.assertIn('    root.set("region") = njson::Value::makeString(q.region);\n', queue)
        self.assertIn('    q->region = root.getString("region");\n', queue)
        self.assertIn("const Credentials base = requestCredentials(q, globalCredentials());\n", worker)
        self.assertIn("runHasJob(have, key, q, j, c)", queue)
        self.assertIn("runHasJob(seen, key, q, j, c)", worker)


class ArcadeRemapWiring(util.TestCase):
    """Review44 round 3: Thimsy's arcade remap stands down while RetroArch runs (NanoArcadeRemap.h,
    ArcadeRemap.WrittenOnceRetroArchHasClosed), so a launch from the in-game overlay runs it in
    overlayLaunchCommand's worker after the app under the overlay is closed, not before (a switch from
    one RetroArch game to an arcade game always found RetroArch running); a queued launch keeps the
    game; and both Quick Resume handoffs run it before RetroArch starts."""

    def test_the_overlay_runs_it_after_closing_the_game(self):
        patch = util.thimsy_patch(text=True)
        overlay = nano_side(patch, "NanoMenuOverlay.cpp")
        added = nano_side(patch, "NanoMenuOverlay.cpp")
        self.assertEqual(added.count("nanohotkeys::arcadeRemap("), 1)
        self.assertNotIn("nanohotkeys::arcadeRemap(coreSo, romPath)", overlay)
        # linux-next passes GamePause's hold to the close (W28): held joins the capture and the call
        # (W39-SYNC035B: after nano-144's oldFromProps).
        worker = overlay[overlay.index("    std::thread([this, old, oldFromProps, held, startsApp, pkg, amCmd, game, dualMonitor, arcadeCore, arcadeRom, discIndex,"):]
        # Parity item 4: the close is the platform's choice (OverlayLaunch.h); Android's is Shared.
        close = worker.index("                case nanoseam::overlaylaunch::Closed::Shared:\n"
                             "                    overlayCloseRunningApp(old, pkg, oldFromProps, held);\n")
        remap = worker.index("        if (!arcadeCore.empty()) nanohotkeys::arcadeRemap(arcadeCore, arcadeRom);\n")
        self.assertLess(close, remap)
        # Before the app starts (its settings sync is the next step towards it; padmerge56 puts the
        # gammapad session between them).
        self.assertLess(remap, worker.index("        emuSettingsSyncLaunch(pkg);"))
        self.assertIn(LAUNCH_GAME_CALL, added)
        self.assertIn("    const bool arcade = !standalone && !coreSo.empty();\n", added)
        # Queued behind a move of emulator files, the launch keeps its game.
        self.assertIn("mLaunchQueued = queue ? QueuedLaunch{pkg, amCmd, game, arcadeCore, arcadeRom, discIndex, keys} : QueuedLaunch();",
                      added)
        self.assertIn("    " + QUEUED_LAUNCH_CALL + "\n", nano_side(patch, "NanoSdMove.cpp"))
        self.assertIn("    struct QueuedLaunch {\n"
                      "        std::string pkg, cmd; bool game = false; std::string arcadeCore, arcadeRom; DiscIndexWrite discIndex;\n"
                      "        LaunchKeys keys;\n"
                      "    };\n", nano_side(patch, "NanoMenu.h"))

    def test_the_overlay_writes_the_disc_index_after_closing_the_game(self):
        """A multi-disc game's RetroArch disc index file (.ldci) is written again in the same worker once
        the game under the overlay is closed: RetroArch saves its own as it closes when a disc changed
        there, over the one written before the launch."""
        patch = util.thimsy_patch(text=True)
        overlay = nano_side(patch, "NanoMenuOverlay.cpp")
        # The fork's linux-next passes GamePause's hold to the close (W28): held joins the capture and
        # the call (W39-SYNC035B: after nano-144's oldFromProps).
        held = "held, " if "oldFromProps, held, startsApp" in overlay else ""
        worker = overlay[overlay.index("    std::thread([this, old, oldFromProps, %sstartsApp, pkg, amCmd, game, dualMonitor, arcadeCore, arcadeRom, discIndex,"
                                       % held):]
        close = worker.index("                    overlayCloseRunningApp(old, pkg, oldFromProps%s);\n" % (", held" if held else ""))
        write = worker.index("        if (!discIndex.path.empty()) {\n"
                             "            const int err = discSettle(discIndex, true);   // its resume point too (discSettle)\n")
        # Parity item 4: the start is the platform's (OverlayLaunch.h; Android's runs the am start).
        start = worker.index("nanoseam::overlaylaunch::start(pkg, finalCmd, &startWhy, parkOld)")
        self.assertLess(close, write)
        self.assertLess(write, start)
        added = nano_side(patch, "NanoMenuOverlay.cpp")
        self.assertIn("    if (disc >= 0 && !discLaunchFile(romPath, disc, raM3u, coreSo, &discFile, &discIndex)) return;\n",
                      added)
        xmb = nano_side(patch, "NanoMenuXmb.cpp")
        body = SdAdoptWiring.body(xmb, "int NanoMenu::discWriteIndex(const DiscIndexWrite& w, int lockWaitMs)")
        # A bounded wait (PROV-1): a launch from the home runs this on the render thread.
        self.assertIn("    nanora::RaConfigLock lock(lockWaitMs);\n", body)

    def test_the_disc_picker_settles_the_resume_point_before_the_launch(self):
        """A picker launch of a RetroArch playlist puts an auto save state of another disc aside (so
        RetroArch cannot load it over the chosen disc), after the disc index file is written; the
        overlay does it only once the game under it is closed (RetroArch saves its state as it closes);
        Quick Resume and the text Recently Played never go through it, so they keep resuming."""
        patch = util.thimsy_patch(text=True)
        xmb = nano_side(patch, "NanoMenuXmb.cpp")
        settle = SdAdoptWiring.body(xmb, "int NanoMenu::discSettle(const DiscIndexWrite& w, bool afterClose)")
        self.assertLess(settle.index("discWriteIndex(w, afterClose ?"), settle.index("nanodiscs::swapState("))
        # The states are read first: what a state's own content names beats the record and the file times.
        self.assertIn("nanodiscs::swapState(w.statePath, stateDisc, w.disc, &w.discs, w.keepUnknown)", settle)
        self.assertIn("state says disc %d, record said disc %d", settle)
        self.assertIn("stateDisc = s.stateUsed;", settle)
        self.assertIn("t > w.writtenTime", settle)
        launch = SdAdoptWiring.body(xmb, "bool NanoMenu::discLaunchFile(")
        self.assertIn("nanodiscs::stateDiscNow(", launch)
        # No guess from the state's age: the call takes no state time, and the overlay path (which records
        # the disc before the game closes) reads the state's own content.
        self.assertNotIn("stateTime", launch)
        self.assertIn("nanodiscs::stateFileDisc(w.statePath, asCore)", launch)
        # Not where RetroArch sorts: the game that closes can save another state over the one read here.
        self.assertIn("if (again && !w.sorted) {", launch)
        self.assertLess(launch.index("nanodiscs::stateFileDisc("), launch.index("discWriteIndex(w)"))
        # Read before the disc index file is rewritten, which would make its index the launch's.
        self.assertLess(launch.index("nanodiscs::stateDiscNow("), launch.index("discSettle(w, false)"))
        self.assertLess(launch.index("nanodiscs::stateDiscNow("), launch.index("discWriteIndex(w)"))
        overlay = nano_side(patch, "NanoMenuOverlay.cpp")
        worker = overlay[overlay.index("    std::thread([this, old, oldFromProps, held, startsApp, pkg, amCmd, game, dualMonitor, arcadeCore, arcadeRom, discIndex,"):]
        self.assertLess(worker.index("overlayCloseRunningApp(old, pkg, oldFromProps, held);"), worker.index("discSettle(discIndex, true)"))
        menu = nano_side(patch, "NanoMenu.cpp")
        self.assertNotIn("discSettle", menu)   # Quick Resume
        self.assertNotIn("swapState", menu)
        input_ = nano_side(patch, "NanoMenuInput.cpp")
        self.assertNotIn("swapState", input_)  # the text Recently Played

    def test_a_missing_disc_is_refused_before_anything_is_written(self):
        """Review of NanoDiscs.cpp: a disc whose file is gone was found missing by RetroArch only, after the
        record, the disc index file and the other disc's resume point had been changed for it. A line that
        holds more than a file's name goes to the core as before."""
        xmb = nano_side(util.thimsy_patch(text=True), "NanoMenuXmb.cpp")
        launch = SdAdoptWiring.body(xmb, "bool NanoMenu::discLaunchFile(")
        refusal = launch.index("if (!there && (!raM3u || nanodiscs::namesAFile(discs[disc]))) {")
        self.assertLess(launch.index("romLaunchExists(discPath)"), refusal)
        for change in ("nanodiscs::writeRecord(", "discWriteIndex(", "discSettle("):
            self.assertLess(refusal, launch.index(change), change)

    def test_the_disc_record_follows_nanos_own_writes(self):
        """Review 49: the overlay's early write of the disc index file records its time with the
        state's disc, so a settle that never runs (a launch that waits and is dropped) does not leave
        Nano's write to be taken for RetroArch's; RetroArch's rewrite at the close is told by the disc
        it names or the nanosecond time; a state that cannot be set aside is not launched over (the
        error makes a launch from the home start the disc on its own) and keeps its disc."""
        patch = util.thimsy_patch(text=True)
        xmb = nano_side(patch, "NanoMenuXmb.cpp")
        launch = SdAdoptWiring.body(xmb, "bool NanoMenu::discLaunchFile(")
        early = launch[launch.index("                err = discWriteIndex(w);"):launch.index("*again = std::move(w);")]
        self.assertIn("w.writtenNs = discMtimeNs(w.path);", early)
        self.assertIn("nanodiscs::writeRecord(kDiscRecordFile, m3u, disc, -1, w.sorted ? -1 : w.stateDisc,", early)
        settle = SdAdoptWiring.body(xmb, "int NanoMenu::discSettle(const DiscIndexWrite& w, bool afterClose)")
        self.assertIn("if (idx >= 0 && (idx != w.disc || rewritten)) { stateDisc = left.ldciIndex = idx; left.ldciTime = t; }", settle)
        # Judged by the file times before Nano writes the disc index file again and moves the state.
        self.assertLess(settle.index("nanodiscs::settledStateDisc("), settle.index("discWriteIndex(w, afterClose ?"))
        self.assertIn("discMtimeNs(w.path) != w.writtenNs", settle)
        self.assertIn("result = swapErr ? swapErr : EIO;", settle)
        self.assertIn("return result;", settle)
        self.assertLess(settle.index("result = swapErr"), settle.index("nanodiscs::writeRecord(kDiscRecordFile, w.m3u"))

    def test_the_disc_picker_is_a_touch_list_in_every_theme(self):
        """The disc chooser (kDlgDiscChoice) has rows a fingertip tall and apart in every home theme: XMB,
        DSi, Minima and ES-DE (its own skin), a drag scrolls (the shared touch zones) and a tap picks."""
        patch = util.thimsy_patch(text=True)
        ps3 = nano_side(patch, "NanoMenuPS3Menu.cpp")
        chooser = ps3[ps3.index("        } else if (mPs3DlgType == 1) {          // chooser"):]
        chooser = chooser[:chooser.index("        } else if (mPs3DlgType == 2) {")]
        self.assertIn("dlgIsDiscList()", chooser)
        self.assertIn("nanodiscs::pickerRowPitch(mWidth, mHeight)", chooser)
        self.assertIn("xmbDlgTouchList(", chooser)   # the drag zone and the row taps, at the same pitch
        render = nano_side(patch, "NanoMenuRender.cpp")
        side = SdAdoptWiring.body(render, "bool NanoMenu::ndsDlgIsSidePanel() const")
        self.assertIn("mPs3DlgThemeKey == kDlgDiscChoice) return true;", side)   # never DSi / Minima buttons
        self.assertIn("Y(rowY - (pitch - bh) * 0.5f), S(bw), S(pitch)", render)      # no dead gap between rows
        self.assertIn("if (esdeDiscList) renderEsdeDiscList();", render)
        minima = nano_side(patch, "NanoMenuMinima.cpp")
        self.assertIn("nanodiscs::pickerRowPitch((int)rw, (int)rh)", minima)
        esde = nano_side(patch, "NanoMenuEsdeMenu.cpp")
        skin = esde[esde.index("void NanoMenu::renderEsdeDiscList()"):]
        skin = skin[:skin.index("\n}\n")]
        self.assertIn("nanodiscs::pickerRowPitch(mWidth, mHeight)", skin)
        self.assertIn("xmbDlgTouchRow(", skin)
        self.assertIn("TouchZones::kUpDown", skin)
        self.assertNotIn("captureGlass", skin)   # no per-frame blur capture

    def test_quick_resume_runs_it_before_both_handoffs(self):
        patch = util.thimsy_patch(text=True)
        menu = nano_side(patch, "NanoMenu.cpp")
        self.assertEqual(nano_side(patch, "NanoMenu.cpp").count(
            "if (isRaConfigVolumeReady()) nanohotkeys::arcadeRemap(qrCore, qrRom);"), 2)
        native = menu.index("if (isRaConfigVolumeReady()) nanohotkeys::arcadeRemap(qrCore, qrRom);\n"
                            "                                            handoffFade = true;")
        self.assertLess(menu.rindex("retroarchConfigFile();", 0, native), native)
        self.assertIn("                        retroarchConfigFile();\n"
                      "                        // Thimsy's arcade remap before RetroArch starts, as in the native handoff.\n"
                      "                        if (isRaConfigVolumeReady()) nanohotkeys::arcadeRemap(qrCore, qrRom);\n"
                      # The fork's linux branch sets handoff_fired through nanoplat's launch tuple.
                      "                        commitLaunch(LaunchTuple()\n"
                      '                                .handoffFired("1")\n', menu)


class MoveGateWiring(util.TestCase):
    """Item sdmovegate (build 44). Test 43: after hakuX was closed, the overlay's look for new emulator
    files moved 726 MB of hakuX's files with nothing on screen, and every overlay launch, Android
    Settings too, was refused with "Emulator files are moving..." for the 51 s it ran."""

    def test_only_what_the_move_touches_waits(self):
        """The overlay's launch primitive asks nanomovegate::launchWaits (through overlayLaunchWaits)
        instead of refusing everything while emulator files move; a game passes game=true (any move);
        the look after a game's move and the card queue the launch (mLaunchQueued)."""
        patch = util.thimsy_patch(text=True)
        overlay = nano_side(patch, "NanoMenuOverlay.cpp")
        move, = nano_sources(["NanoSdMove.cpp"], patch)
        self.assertNotIn("if (biosWorkerBusy() || emuSdAdopting() || emuMoveRunning()) { showLaunchBusyToast(); return; }",
                         nano_side(patch, "NanoMenuOverlay.cpp"))
        self.assertIn("void NanoMenu::overlayLaunchCommand(const std::string& pkg, const std::string& amCmd, bool game,\n"
                      "                                    const std::string& arcadeCore, const std::string& arcadeRom,\n"
                      "                                    const DiscIndexWrite& discIndex, const LaunchKeys& keys) {\n"
                      "    // A BIOS install runs: emulators are being written.\n"
                      "    if (biosWorkerBusy()) { showLaunchBusyToast(); return; }\n", overlay)
        self.assertIn("    if (overlayLaunchWaits(pkg, game)) {\n"
                      "        const bool queue = emuQuietMoveRunning() || !(emuSdAdopting() || emuMoveRunning());\n"
                      "        mLaunchQueued = queue ? QueuedLaunch{pkg, amCmd, game, arcadeCore, arcadeRom, discIndex, keys} : QueuedLaunch();\n",
                      overlay)
        self.assertIn("    if (biosWorkerBusy() || ((emuSdAdopting() || emuMoveRunning()) && !emuQuietMoveRunning())) {\n",
                      overlay)
        self.assertIn(LAUNCH_GAME_CALL, overlay)
        waits = SdAdoptWiring.body(move, "bool NanoMenu::overlayLaunchWaits(")
        self.assertIn("    const bool own = mFileJobKind == 4;\n", waits)
        self.assertIn("    const bool other = !own && (emuSdAdopting() || emuMoveRunning());\n", waits)
        self.assertIn("    if (nanomovegate::launchWaits(pkg, game, own, mEmuMovingPkgs, other)) return true;\n", waits)
        self.assertIn("nanomovegate::isFrontendPkg(pkg)) && emuCardWaiting()) return true;\n", waits)
        # The packages that wait for this Nano's move: the ones it stops, kept until the move ends (the
        # copy thread takes mFileJobStopPkgs for itself when it starts).
        start = SdAdoptWiring.body(move, "void NanoMenu::emuMoveStart()")
        self.assertLess(start.index("    mEmuMovingPkgs = mFileJobStopPkgs;\n"),
                        start.index('fileCopyStart(4, "Move Emulator Files to microSD", std::move(pairs))'))
        finish = SdAdoptWiring.body(move, "void NanoMenu::sdMoveFinish(")
        self.assertIn("    if (kind == 4) mEmuMovingPkgs.clear();", finish)
        # Android Settings from the overlay goes through the narrowed check only.
        menu = nano_side(patch, "NanoMenuPS3Menu.cpp")
        settings = menu[menu.index("void NanoMenu::launchAndroidSettings() {"):]
        settings = settings[:settings.index("if (!isLaunchReady())")]
        self.assertNotIn("emuSdAdopting", settings)
        self.assertNotIn("emuMoveRunning", settings)

    def test_a_move_records_the_card_by_its_serial(self):
        """The RG Cube gives every card the same id. A move from the menu with Keep Emulator Files on microSD
        off, or setup's after a sync that stopped at once, adopted the card by the id alone, as nothing had
        read its serial: the home then took it for the card synced before and asked about it. Both workers
        read it first, and a card it is not known of is left to the home."""
        folder, move = nano_sources(["NanoMenuPS3Folder.cpp", "NanoSdMove.cpp"], util.thimsy_patch(text=True))
        job = SdAdoptWiring.body(folder, "void NanoMenu::fileCopyThreadFunc(")
        self.assertLess(job.index("    if (mFileJobKind == 4) sdCardSerialRead(mSdMoveRoot);"),
                        job.index("nanofilejob::run(std::move(pairs), h);"))
        sync = SdAdoptWiring.body(move, "void NanoMenu::emuSettingsSyncAsync(")
        self.assertLess(sync.index("sdCardSerialRead(card);"), sync.index("emuSettingsSync(card, "))
        self.assertIn("    if (!sdCardKey(sd, false, &mEmuSdAdoptingId)) { mEmuSdAdoptingId.clear(); return false; }\n",
                      SdAdoptWiring.body(move, "bool NanoMenu::emuMoveAuto()"))
        finish = SdAdoptWiring.body(move, "void NanoMenu::sdMoveFinish(")
        known = finish.index("if (sdCardKey(mSdMoveRoot, false, &mEmuSdAdoptingId)) {")
        self.assertLess(known, finish.index("property_set(kEmuSdAppWinsProp, mEmuSdAdoptingId.c_str());"))
        self.assertLess(finish.index("mEmuSdAdoptingId.clear();", known), finish.index("emuSdAdoptDone("))

    def test_an_adoption_that_waits_for_the_home_holds_no_launch(self):
        """A new card's adoption goes on only at the home (emuSdTick), so under a browser opened meanwhile
        every emulator was refused, "Emulator files are moving...", until the browser was left. Its settings
        sync, once it runs, still holds them."""
        move, = nano_sources(["NanoSdMove.cpp"], util.thimsy_patch(text=True))
        launched = 'property_get_bool("sys.gammaos.nano.app_launched", false)'
        tick = SdAdoptWiring.body(move, "void NanoMenu::emuSdTick()")
        self.assertLess(tick.index("    if (" + launched + ") {"), tick.index("emuMoveStart();"))
        adopting = SdAdoptWiring.body(move, "bool NanoMenu::emuSdAdopting() const")
        self.assertLess(adopting.index("if (mEmuSyncRunning.load() > 0) return true;"),
                        adopting.index("return !mEmuSdAdoptStalled && !" + launched))

    def test_every_emulator_whose_files_move_is_known(self):
        """nanomovegate::emulatorPkgs names every package NanoSdMove.cpp's moves (kGroupPkg) and
        NanoEmuSync.cpp's syncs touch."""
        patch = util.thimsy_patch(text=True)
        gate, move, sync = nano_sources(["NanoMoveGate.h", "NanoSdMove.cpp", "NanoEmuSync.cpp"], patch)
        known = set(re.findall(r'"([a-z0-9_]+(?:\.[a-z0-9_]+)+)"',
                               gate[gate.index("emulatorPkgs()"):gate.index("isEmulatorPkg")]))
        consts = dict(re.findall(r'static const char\* const (k\w+Pkg) = "([^"]+)";', move))
        table = move[move.index("static const std::pair<int, const char*> kGroupPkg[] = {"):]
        table = table[:table.index("};")]
        pkgs = set()
        for ref in re.findall(r"\{kGroup\w+, ([^}]+)\}", table):
            ref = ref.strip()
            pkgs.add(ref.strip('"') if ref.startswith('"') else consts[ref])
        items = sync[sync.index("const std::vector<Item>& items() {"):]
        items = items[:items.index("return kItems;")]
        pkgs |= set(re.findall(r'\{"[a-z0-9]+", "([a-z0-9_]+(?:\.[a-z0-9_]+)+)"', items))
        self.assertGreaterEqual(len(pkgs), 13)
        self.assertEqual(sorted(pkgs - known), [])

    def test_the_wait_shows_the_move(self):
        """A launch that hits the look after a game's move shows its progress (the copy modal, Circle
        stops it) with what starts after it, never the "try again" toast alone; the modal's bar goes by
        bytes; the tick after emuSdTick watches it for a slow card, closes it when it ends and starts
        the queued launch; a queued launch stays through Back while that modal is up."""
        patch = util.thimsy_patch(text=True)
        system, scraper, folder = (nano_side(patch, rel) for rel in (
            "NanoMenuSystem.cpp", "NanoMenuScraper.cpp", "NanoMenuPS3Folder.cpp"))
        move, = nano_sources(["NanoSdMove.cpp"], patch)
        self.assertLess(system.index("    if (emuQuietMoveRunning()) {"),
                        system.index("    if (emuSdAdopting()) {   // seconds"))
        self.assertIn("        emuMoveWaitShow();\n        return;\n", system)
        self.assertIn("    if (!mEmuWaitShown) mLaunchQueued = QueuedLaunch();\n", system)
        show = SdAdoptWiring.body(move, "void NanoMenu::emuMoveWaitShow()")
        for line in ("    mScrapeProgActive = true;\n", "    mEmuWaitShown = true;\n", "    mLaunchPending = false;",
                     'trDyn("Try again once the move ends.")', 'trDyn("Your game starts once the move ends.")',
                     'trDyn("%s starts once the move ends.")'):
            self.assertIn(line, show)
        tick = SdAdoptWiring.body(move, "void NanoMenu::emuMoveWaitTick()")
        self.assertIn("        if (mEmuMoveWatch.slow(mEmuWaitShown, now)) {\n", tick)
        self.assertIn('trDyn("The microSD card is slow: %s of %s moved.")', tick)
        self.assertIn("    if (mEmuWaitShown || biosWorkerBusy() || overlayLaunchWaits(mLaunchQueued.pkg, mLaunchQueued.game)) "
                      "return;\n", tick)
        self.assertTrue(tick.endswith("\n    " + QUEUED_LAUNCH_CALL))
        self.assertIn("    emuSdTick();\n    emuMoveWaitTick();", scraper)
        self.assertIn("        if (copying && bytesTotal > 0) frac = ", scraper)
        self.assertIn("            centered(mEmuWaitNote.c_str(), py + ph * 0.79f, 0.85f * sf, t1R, t1G, t1B, 1.0f);\n", scraper)
        self.assertIn("            centered(mEmuSlowNote.c_str(), py + ph * 0.29f, 0.85f * sf, accR, accG, accB, 1.0f);\n",
                      scraper)
        self.assertEqual(folder.count("mScrapeBytesTotal = c.bytesTotal; mScrapeBytesDone = c.bytesDone;"), 2)

    def test_a_big_move_after_a_game_is_offered(self):
        """The look after a game moves only what fits nanomovegate::kQuietMoveMaxBytes and offers the
        rest once a boot (sys.gammaos.nano.emu_sd_offered), naming the menu item, before its pairs are
        trimmed to what it keeps; each folder it looks at is logged."""
        patch = util.thimsy_patch(text=True)
        move, = nano_sources(["NanoSdMove.cpp"], patch)
        start = SdAdoptWiring.body(move, "void NanoMenu::emuMoveStart()")
        quiet = start[start.index("    if (mSdMoveQuiet) {"):start.index("    if (pairs.empty()) {")]
        self.assertIn('static const char* const kEmuSdOfferedProp = "sys.gammaos.nano.emu_sd_offered";', move)
        self.assertIn("        const uint64_t cap = nanomovegate::kQuietMoveMaxBytes;\n", quiet)
        self.assertIn("        nanomovegate::quietGroupsKept(groupBytes, cap, &offered);\n", quiet)
        self.assertIn("            property_set(kEmuSdOfferedProp, offeredList.c_str());\n", quiet)
        self.assertIn('            showXmbMessage(line1, trDyn("Move them with Game Settings > Move Emulator Files to microSD."), '
                      '480);\n', quiet)
        self.assertIn('trDyn("%s: %s of new files")', quiet)
        self.assertIn('ALOGI("sdmove: after a game: group %d: %s is %s, %s%llu bytes"', quiet)
        self.assertLess(quiet.index("quietGroupsKept("), quiet.index("pairs.erase(std::remove_if("))
        self.assertEqual(start.count("nanomovegate::quietGroupsKept("), 1)

    def test_launches_wait_for_the_card(self):
        """A launch waits for the card emulator files are kept on to mount (isLaunchReady's condition 7,
        the toast "Waiting for the microSD card..."), up to 15 s once (nanomovegate::CardWait), and only
        while a removable volume is there."""
        patch = util.thimsy_patch(text=True)
        system = nano_side(patch, "NanoMenuSystem.cpp")
        move, volumes = nano_sources(["NanoSdMove.cpp", "platform/firmware/Volumes.cpp"], patch)
        self.assertIn("    // storage this checks), or a launch waited 15 s for it (emuCardWaiting).\n"
                      "    if (emuCardWaiting()) return false;\n", system)
        self.assertIn('        mBusyLine1 = trDyn("Waiting for the microSD card...");\n', system)
        card = SdAdoptWiring.body(move, "bool NanoMenu::emuCardWaiting() const")
        self.assertIn('ready = raw && (isDir("/storage/" + card + "/emulator_config")', card)
        self.assertIn("        if (!ready) expected = raw || sdSlotVolumeThere();", card)
        self.assertIn("    const bool waits = mEmuCardWait.waits(expected, ready, (int64_t)uptimeMillis());\n", card)
        # No card adopted, while the emulators still point at one: an adoption that did not finish took the
        # other card's name away (emuSdAdoptBegin), and every start until one did ran on broken links.
        self.assertIn("    } else if (mode[0] == '1' && card.empty()) {\n", card)
        self.assertIn("        expected = ready || sdSlotVolumeThere() || mEmuCardWait.waiting();\n", card)
        self.assertTrue(card.endswith("\n    return waits;"), card[-200:])
        # review44 round 1: the card counts only once its own mount point is a mount (vold prepares
        # the empty directory before its check), and only a microSD card's volume is waited for (a USB
        # drive with the card out held every launch for 15 s).
        # The probes are the platform's since W37-storage (nanoplat::Volumes): the firmware's are
        # these lines, moved; NanoSdMove.cpp forwards to them.
        self.assertIn("        const bool raw = sdRawMounted(card);\n", card)
        self.assertIn("return nanoplat::get().volumes->rawMounted(card);",
                      SdAdoptWiring.body(move, "static bool sdRawMounted(const std::string& card)"))
        self.assertIn("return nanoplat::get().volumes->slotVolumePresent();",
                      SdAdoptWiring.body(move, "static bool sdSlotVolumeThere()"))
        self.assertIn('!isDir(nanoplat::get().volumes->rawRoot(card) + "/emulator_config")', card)
        self.assertIn('std::string rawRoot(const std::string& id) override { return "/mnt/media_rw/" + id; }',
                      volumes)
        raw = SdAdoptWiring.body(volumes, "static bool sdRawMounted(const std::string& card)")
        self.assertIn('stat("/mnt/media_rw", &parent) == 0 && dir.st_dev != parent.st_dev', raw)
        slot = SdAdoptWiring.body(volumes, "static bool sdSlotVolumeThere()")
        self.assertIn('sscanf(e->d_name, "public:%u,%u", &maj, &min) != 2', slot)
        self.assertIn('strstr(real, "/mmc") != nullptr', slot)
        # A card already mounted is not on its way: with another card in than the one adopted, an emulator
        # opened from the RG DS's Control Center was refused for 15 s.
        self.assertIn("&& !sdDeviceMounted(makedev(maj, min))", slot)
        self.assertNotIn("sdPublicVolumeThere", move)
        # And a launch waits for the screens to be arranged again after a dock notice (condition 8).
        self.assertIn("    if (dockArrangeWaiting()) return false;\n", system)
        self.assertIn("    return dockArrangeWaiting();", SdAdoptWiring.body(
            move, "bool NanoMenu::overlayLaunchWaits(const std::string& pkg, bool game)"))


class GamelistWriterWiring(util.TestCase):
    """Test 48: a computer copying to the card held one gamelist write in open() for 30 s on the render
    thread, and the watchdog ended Nano. The writes are on a thread of their own (nano-glwrite), what
    reads the gamelists waits for it, and a restarted Nano takes MTP over before its startup reads.
    (The edit itself, esdeGamelistApplyFile, needs tinyxml2, which the host tests do not have.)"""

    @staticmethod
    def store(patch):
        esde, = nano_sources(["NanoEsdeStore.cpp"], patch)
        return esde

    def test_the_render_thread_only_hands_the_edits_over(self):
        patch = util.thimsy_patch(text=True)
        esde = self.store(patch)
        body = SdAdoptWiring.body
        flush = body(esde, "bool NanoMenu::esdeGamelistFlush(bool evenDuringMtp)")
        for io in ("LoadFile(", "esdeWriteAtomic(", "esdeNoteWrite(", "stat("):
            self.assertNotIn(io, flush)
        self.assertIn("    mEsdeGlWriter->submit(std::move(b));\n", flush)
        # While a computer writes to storage the edits wait where later ones join them (a minute at most).
        self.assertIn("    if (!evenDuringMtp && esdeMtpHold(&mEsdeGlHeldSinceMs)) {\n", flush)
        self.assertLess(flush.index("esdeStoreReady()"), flush.index("esdeMtpHold("))
        # One thread, at normal priority, one batch at a time in the order handed over, never merged.
        self.assertIn("static bool esdeGamelistApplyFile(const std::string& esdeDir, const std::string& path, "
                      "const EsdeGlEdits& edits,", esde)
        writer = esde[esde.index("struct NanoMenu::EsdeGlWriter {"):esde.index("bool NanoMenu::esdeGamelistBusy() const {")]
        self.assertIn('pthread_setname_np(pthread_self(), "nano-glwrite");', writer)
        self.assertIn("sched_setscheduler(self, SCHED_OTHER, &sp);", writer)
        self.assertIn("setpriority(PRIO_PROCESS, (id_t)self, 0);", writer)
        self.assertIn("    EsdeGlWriter() { th = std::thread([s = st] { run(s); }); }\n", writer)
        # Handed over and told: without the notify the edits would wait in the queue for good.
        self.assertIn("st->queue.push_back(std::move(b)); }\n        st->cv.notify_all();\n", writer)
        self.assertIn("        return st->queue.empty() && !st->writing;\n", writer)
        self.assertNotIn("push_front", writer)
        self.assertEqual(writer.count("esdeGamelistApplyFile("), 1)
        self.assertIn("FrameFlag::wake();", writer)
        # A card swapped meanwhile: the ES-DE folder is never made again.
        apply = body(esde, "static bool esdeGamelistApplyFile(")
        self.assertIn("    if (access(esdeDir.c_str(), F_OK) != 0) {\n", apply)
        self.assertIn("printer.CStrSize() - 1 : 0), esdeDir)) {", apply)
        # Taken back each frame, under a move too; the stamps come from the writer.
        tick = body(esde, "void NanoMenu::esdeGamelistTick()")
        self.assertLess(tick.index("esdeGamelistAdoptWrites();"), tick.index("if (mFileJobKind != 0) return;"))
        self.assertIn("esdeNoteWrite(w.first, &w.second);", body(esde, "void NanoMenu::esdeGamelistAdoptWrites()"))
        self.assertIn("    esdeGamelistTick();\n", nano_side(patch, "NanoMenuScraper.cpp"))   # its only caller

    def test_what_reads_the_gamelists_waits_for_the_writer(self):
        patch = util.thimsy_patch(text=True)
        esde = self.store(patch)
        body = SdAdoptWiring.body
        self.assertIn("    return !mEsdeGlPending.empty() || !mEsdeGlFlights.empty();",
                      body(esde, "bool NanoMenu::esdeGamelistBusy() const"))
        tick = body(esde, "void NanoMenu::esdeStoreTick()")
        gate = tick.index("    if (esdeGamelistBusy()) return;\n")
        self.assertLess(tick.index("esdeStorePlayedTick();"), gate)
        for reader in ("esdeStoreReload(rescan);", "esdeStoreRefresh(kinds);", "overlayReloadFlags();", "esdeStoreSweep();"):
            self.assertLess(gate, tick.index(reader))
        self.assertIn("    if (esdeGamelistBusy() || mtpWritingNow() || "
                      'property_get_bool("sys.gammaos.nano.app_launched", false)) return;\n',
                      body(esde, "void NanoMenu::esdeStoreSweep()"))
        self.assertNotIn("mEsdeGlDueMs != 0 ||", esde)
        refresh = body(esde, "void NanoMenu::esdeStoreRefresh(int kinds)")
        self.assertLess(refresh.index("        mEsdeRefreshDeferred |= kinds;\n"), refresh.index("loadFavorites();"))
        reload = body(esde, "void NanoMenu::esdeStoreReload(bool rescan)")
        self.assertLess(reload.index("mEsdeReloadDeferred = std::max("), reload.index("loadFavorites();"))
        overlay = nano_side(patch, "NanoMenuOverlay.cpp")
        # A raise reads the flags before its picture, or after it (LateLists): both wait for the writer.
        waits = re.findall(r"if \(esdeGamelistBusy\(\)\) mEsdeFlagsReloadDeferred = true;\n +else overlayReloadFlags\(\);\n",
                           overlay)
        self.assertEqual(len(waits), 2)
        self.assertEqual(overlay.count("overlayReloadFlags();"), 2)
        self.assertIn("    esdeGamelistFlush(true);\n", overlay)   # parked, it does not tick
        menu = nano_side(patch, "NanoMenu.cpp")
        self.assertIn("if (!mBgScanThreadRunning && !esdeGamelistBusy()\n", menu)   # nano_systems.json reload
        # The home exiting after a launch, and the moves, wait for the writer for a while.
        self.assertIn("    if (mExitRequested) esdeGamelistFlush(true);\n", menu)
        drain_at_exit = menu.index("    if (mExitRequested) esdeGamelistDrain(10000);\n")
        self.assertLess(menu.index("    if (mExitRequested) esdeGamelistFlush(true);\n"), drain_at_exit)
        self.assertLess(menu.index("                touchResync(-1, true);\n                drmFrameBegin();\n"),
                        drain_at_exit)   # after the wait for the app
        self.assertLess(drain_at_exit, menu.index("    mEsdeBuilder.reset();\n"))
        drain = body(esde, "bool NanoMenu::esdeGamelistDrain(int maxMs)")
        self.assertIn("mRenderHeartbeat.fetch_add(1, std::memory_order_relaxed);", drain)
        move, = nano_sources(["NanoSdMove.cpp"], patch)
        start = body(move, "void NanoMenu::esdeMoveStart()")
        self.assertLess(start.index("    if (!esdeGamelistDrain(kEsdeDrainMs)) {\n"), start.index("nanoseam::apps::forceStop("))
        self.assertNotIn("esdeGamelistFlush();", move)

    def test_the_wait_for_a_computers_copy_ends(self):
        # mtp_writing says a computer writes to any storage, not only the ES-DE folder's, and stays up
        # while a stopped file is watched: edits and plays wait a minute at most, each their own.
        patch = util.thimsy_patch(text=True)
        esde = self.store(patch)
        body = SdAdoptWiring.body
        hold = body(esde, "bool NanoMenu::esdeMtpHold(int64_t* sinceMs) const")
        self.assertLess(hold.index("    if (!mtpWritingNow()) {\n        *sinceMs = 0;\n        return false;\n"),
                        hold.index("    if (*sinceMs == 0) *sinceMs = now;\n"))
        self.assertIn("    return now - *sinceMs < kEsdeMtpHoldMaxMs;", hold)
        header = nano_side(patch, "NanoMenu.h")
        self.assertIn("    static constexpr int64_t kEsdeMtpHoldMaxMs = 60000;\n", header)
        flush = body(esde, "bool NanoMenu::esdeGamelistFlush(bool evenDuringMtp)")
        self.assertLess(flush.index("esdeMtpHold("), flush.index("    mEsdeGlHeldSinceMs = 0;"))
        self.assertLess(flush.index("    mEsdeGlHeldSinceMs = 0;"), flush.index("mEsdeGlWriter->submit("))
        self.assertIn("    mEsdeGlHeldSinceMs = 0;\n", body(esde, "void NanoMenu::esdeGamelistDropPending()"))
        played = body(esde, "void NanoMenu::esdeStorePlayedTick()")
        self.assertLess(played.index("esdeMtpHold(&mEsdePlayedHeldSinceMs)"),
                        played.index("    mEsdePlayedHeldSinceMs = 0;"))
        self.assertNotIn("if (mtpWritingNow()) return;", played)

    def test_plays_are_kept_until_the_gamelists_have_them(self):
        patch = util.thimsy_patch(text=True)
        esde = self.store(patch)
        body = SdAdoptWiring.body
        played = body(esde, "void NanoMenu::esdeStorePlayedTick()")
        self.assertNotIn("unlink(", played)
        self.assertIn("    if (esdeMtpHold(&mEsdePlayedHeldSinceMs)) return;\n", played)
        self.assertIn("        claim.files.push_back(mine);\n", played)
        self.assertLess(played.index("mEsdeGlClaims.push_back(std::move(claim));"), played.index("esdeGamelistFlush(true);"))
        self.assertLess(played.index("esdePlayedAdoptOrphans();"), played.index("rename(file, mine.c_str())"))
        finish = body(esde, "void NanoMenu::esdePlayedFinish(")
        self.assertLess(finish.index("if (!esdeAppendFile(kEsdePlayedWaitFile, waiting)) return;"),
                        finish.index("unlink(f.c_str());"))
        self.assertIn("esdePlayedFinish(c, &d.failed);", body(esde, "void NanoMenu::esdeGamelistAdoptWrites()"))
        self.assertIn("esdePlayedFinish(c, nullptr);", body(esde, "void NanoMenu::esdeGamelistDropPending()"))
        orphans = body(esde, "void NanoMenu::esdePlayedAdoptOrphans()")
        self.assertIn("if (pid == getpid() ? !mine.count(path) : !esdeNanoAlive(pid, selfExe)) orphans.push_back(path);",
                      orphans)

    def test_a_restarted_nano_takes_mtp_over_before_its_startup_reads(self):
        patch = util.thimsy_patch(text=True)
        menu = nano_side(patch, "NanoMenu.cpp")
        early = menu.index("    typecStart();\n")
        self.assertLess(early, menu.index("    startupPreloadStart();\n"))
        self.assertLess(early, menu.index("    initXmbSystems();\n"))
        self.assertIn("        typecStart();    // a monitor that offered power", menu)   # the render loop's call stays
        # A start that fails ends the process: the USB-C lock is not kept by a Nano that shows nothing.
        ready = SdAdoptWiring.body(menu, "status_t NanoMenu::readyToRun() {")
        self.assertIn("    const status_t r = readyToRunSetup();\n", ready)
        failed = ready[ready.index("    if (r != NO_ERROR) {\n"):]
        self.assertIn("        _exit(1);\n", failed[:failed.index("    }\n")])


class LaunchHangWiring(util.TestCase):
    """Item launchhang (2026-12-09): a leftover or hung instance of an app never blocks the next launch,
    and a launch that draws no window is given up. The decision itself (NanoLaunchGuard) is host-tested
    in HostTests.test_launch_guard; these pin where Nano, system_server and the Back hold use it."""

    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.overlay = nano_side(cls.patch, "NanoMenuOverlay.cpp")
        # The guard's facts, Android's side of platform/seams/LaunchWatch.h (CU-W40-C3-1).
        cls.watch = nano_side(cls.patch, "platform/firmware/LaunchWatch.cpp")
        # Parity item 4: the close, the start, the give-up and the watch's facts, Android's side of
        # platform/seams/OverlayLaunch.h.
        cls.seam = nano_side(cls.patch, "platform/firmware/OverlayLaunch.cpp")

    def test_review50_a_back_hold_during_the_close_starts_nothing(self):
        """Back held 3 s while the worker closes the old app (an ESC save waits up to 10 s) ends the launch:
        the worker starts nothing behind Nano's menu, and moves no save state."""
        o = self.overlay
        self.assertIn("mGoHomeCount.fetch_add(1);", o)
        thread = o.index("    std::thread([this, old, oldFromProps, held, startsApp, pkg, amCmd, game, dualMonitor, arcadeCore, arcadeRom, discIndex,")
        # Read before the worker is there, so a hold right after the launch counts too.
        self.assertLess(o.index("const uint32_t goHomeAtStart = mGoHomeCount.load();"), thread)
        worker = o[thread:]
        close = worker.index("overlayCloseRunningApp(old, pkg, oldFromProps, held);")
        check = worker.index("if (mGoHomeCount.load() != goHomeAtStart) {")
        self.assertLess(close, check)
        self.assertLess(check, worker.index("discSettle(discIndex, true)"))
        # Parity item 4: the start is the platform's (OverlayLaunch.h; Android's is the am start).
        self.assertLess(check, worker.index("nanoseam::overlaylaunch::start(pkg, finalCmd, &startWhy, parkOld)"))
        self.assertIn('property_set("sys.gammaos.nano.killing", "0");\n            return;', worker[check:check + 1600])
        # Once more right before the start, and the launch is marked for the Back hold's 4 s repeat.
        start = worker.index("nanoseam::overlaylaunch::start(pkg, finalCmd, &startWhy, parkOld)")
        self.assertGreater(worker.rindex("if (mGoHomeCount.load() != goHomeAtStart) {", 0, start), check)
        self.assertIn('property_set("sys.gammaos.nano.launch_begun", ', o)
        # A launch begun after the cancelled one owns the shared signals and killing: never cleared under it.
        self.assertIn("const uint32_t launchGen = mLaunchGen.fetch_add(1) + 1;", o)
        self.assertEqual(worker[:start].count("if (mLaunchGen.load() != launchGen) return;"), 3)   # and a refused close

    def test_the_launch_closes_what_the_framework_says_runs_before_it_starts(self):
        o = self.overlay
        at = o.index("    std::string old = mOverlayPausedPkg;\n    const bool held = overlayGameRelease();   // abandoned around the old app's exit, never resumed first\n    bool oldFromProps = false;\n")
        fallback = o[at:o.index("    mOverlayLaunchWatch = false;   // set by the worker", at)]
        # The overlay has no record: the framework's launch_app, under the guard's own rule.
        self.assertIn('GetProperty("sys.gammaos.nano.launch_app", "")', fallback)
        self.assertIn("nanolaunchguard::useLaunchedApp(la, property_get_bool(\"sys.gammaos.nano.app_launched\", false), pkg,", fallback)
        self.assertIn("mPanelApp, startsApp, drew)", fallback)   # never the second screen's app, never a non-start
        self.assertIn("old = la;\n            oldFromProps = true;", fallback)
        # The worker closes it (as the overlay's own old app) before anything starts.
        self.assertIn("                    overlayCloseRunningApp(old, pkg, oldFromProps, held);\n", o)

    def test_the_close_is_the_guards_decision(self):
        o = self.overlay
        close = o[o.index("void NanoMenu::overlayCloseRunningApp("):o.index("void NanoMenu::overlayLaunchFailed(")]
        self.assertIn("const guard::Decision d = guard::decide(in);", close)
        self.assertIn("in.old.drew = guard::drewFrom(old,", close)
        # The facts come through the seam; Android's side reads system_server's keys (CU-W40-C3-1).
        self.assertIn("nanoseam::launchwatch::current();", close)
        self.assertIn("drewFrom(old, watch.app, watch.drawn, watch.startMs,", close)
        self.assertIn('"sys.gammaos.nano.launch_app"', self.watch)
        self.assertIn('"sys.gammaos.nano.win_drawn_pkg"', self.watch)
        self.assertIn('"sys.gammaos.nano.launch_start_ms"', self.watch)
        # The kept apps and the never-drew ones are decided before any ESC is sent.
        self.assertLess(close.index("case guard::Step::LeaveRunning:"), close.index("sys.gammaos.nano.overlay_esc"))
        self.assertLess(close.index("case guard::Step::ForceStopNow:"), close.index("sys.gammaos.nano.overlay_esc"))
        force = close[close.index("case guard::Step::ForceStopNow:"):close.index("case guard::Step::EscThenForceStop:")]
        self.assertIn("nanoseam::apps::forceStop(old);", force)
        self.assertNotIn("overlay_esc", force)   # nothing to save: no ESC wait
        # The ESC wait is the decision's bound, a game that responds is still asked to save.
        self.assertIn("i < d.escWaitMs / 100", close)
        # With no process of a framework-named app nothing is waited for and no ESC can go astray.
        self.assertIn("in.old.running = !oldPids.empty() || !fromProps;", close)

    def test_a_cold_start_is_watched_and_the_signals_are_set_before_the_start(self):
        o = self.overlay
        cold = o.index("        const bool cold = startsApp")
        self.assertIn("!backgroundHas(pkg) && overlayResolveForegroundPkg() != pkg &&", o[cold:cold + 200])
        sets = o[cold:o.index("mOverlayLaunchStartedMs = uptimeMillis();", cold) + 50]
        commit = sets.index("commitLaunch(LaunchTuple().app(pkg.c_str()));")   # sets launch_app
        self.assertLess(sets.index('"sys.gammaos.nano.win_drawn_pkg", cold ? "" : pkg.c_str()'), commit)
        self.assertLess(sets.index('"sys.gammaos.nano.launch_start_ms"'), commit)
        self.assertIn("mOverlayLaunchWatch = cold;", sets)
        # Warm by any of three signs: a kept app, the app in front, a process of it (one missed lookup is not "cold").
        self.assertIn("!backgroundHas(pkg) && overlayResolveForegroundPkg() != pkg &&", o[cold:cold + 400])
        # The watch is set before the time, and the time is 0 until the start command (the old app closing is not counted).
        self.assertLess(sets.index("mOverlayLaunchWatch = cold;"), sets.index("mOverlayLaunchStartedMs = uptimeMillis();"))
        self.assertIn("    mOverlayLaunchStartedMs = 0;", o)
        # Armed false with the launch (Back held ends it too), true only from the worker.
        self.assertIn("    mOverlayLaunchWatch = false;   // set by the worker when this is a cold start of an app (below)\n"
                      "    mOverlayLaunchStartedMs = 0;   // set by the worker at the start command: until then the old app is closing\n"
                      "    mOverlayLaunchPending = true;", o)

    def test_the_menu_gives_up_a_launch_that_draws_no_window(self):
        o = self.overlay
        start = o.index("            // launchhang: a cold start is watched")
        ceiling = o.index("(startedAt > 0 ? sinceStart > ceiling : el > 45000)", start)
        poll = o[start:ceiling + 60]
        # Parity item 4: the watch's two facts are the platform's (OverlayLaunch.h); Android's are the
        # comparisons the poll made, moved unchanged into its firmware file.
        self.assertIn("drawn = nanoseam::overlaylaunch::startedDrawn(mOverlayLaunchTarget);", poll)
        self.assertIn("nanoseam::overlaylaunch::startedInFront(mOverlayLaunchTarget, overlayResolveForegroundPkg())", poll)
        self.assertIn("bool startedDrawn(const std::string& pkg) { return nanoseam::launchwatch::drawn() == pkg; }",
                      self.seam)
        self.assertIn("    return resolvedForeground == pkg;\n", self.seam)
        self.assertIn('GetProperty("sys.gammaos.nano.win_drawn_pkg", "")', self.watch)   # Android's drawn()
        self.assertIn("nanolaunchguard::launchReady(\n", poll)
        self.assertLess(poll.index("nanolaunchguard::startFailed(watching, drawn, switchInProgress,"),
                        poll.index("overlayLaunchFailed(mOverlayLaunchTarget);"))
        # Not dismissed onto nothing at 12 s, and the 12 s / the give-up count from the start command,
        # not from the hand-off (an ESC wait of 10 s before it must not use them up).
        # The limit is the platform's: Android's is the guard's own 30 s (and the 90 s backstop).
        self.assertIn("const int64_t ceiling = (watching && !drawn) ? nanolaunchguard::undrawnCeilingMs(limit) : 12000;", poll)
        self.assertIn("startLimit() { return nanolaunchguard::StartLimit(); }", self.seam)
        self.assertIn("const int64_t sinceStart = startedAt > 0 ? now - startedAt : 0;", poll)
        self.assertIn("if (startedAt > 0 && nanolaunchguard::startFailed(", poll)
        at = o.index("void NanoMenu::overlayLaunchFailed(")
        failed = o[at:o.index("    mDisplayDirty = true;\n}\n", at)]
        # The signals clear before the stop (it cannot start the app again), then the menu is the launcher and says so.
        # Parity item 4: the stop is the platform's giveUp; Android's is the detached force-stop it was.
        self.assertLess(failed.index("clearLaunchSignals();"), failed.index("nanoseam::overlaylaunch::giveUp(pkg)"))
        self.assertLess(failed.index("nanoseam::overlaylaunch::giveUp(pkg)"), failed.index('overlayStayAsLauncher("launch failed")'))
        give_up = self.seam[self.seam.index("void giveUp(const std::string& pkg) {"):]
        give_up = give_up[:give_up.index("\n}\n")]
        self.assertIn("    if (nanolaunch::isValidPackageName(pkg)) {\n"
                      "        std::thread([pkg]() { nanoseam::apps::forceStop(pkg); }).detach();\n", give_up)
        self.assertLess(failed.index('overlayStayAsLauncher("launch failed")'), failed.index("showXmbMessage("))
        self.assertIn('trDyn(game ? "The game did not start" : "The app did not start")', failed)
        self.assertIn('trDyn("It was stopped. You can try again.")', failed)
        self.assertIn("mOverlayLaunchPending = false;", failed)

    def test_the_strings_are_translated(self):
        import json
        for key in ("The game did not start", "The app did not start", "It was stopped. You can try again.",
                    "It is still running."):
            for lang in ("ar", "da", "de", "el", "es", "fi", "fr", "he", "it", "ja", "ko", "nb", "nl", "pl", "pt",
                         "ru", "sv", "th", "tr", "zh-cn", "zh-tw"):
                rel = f"{NANO}/ps3xmb/i18n/{lang}.json"
                side = section_new_side(self.patch, rel)   # the keys are appended: they are in the patch's hunk
                self.assertIn(json.dumps(key) + ": ", side, f"{lang}: {key}")

    def test_the_panels_old_app_follows_the_keep_rule(self):
        o = self.overlay
        panel = o[o.index("    const std::string oldPanel = "):]
        panel = panel[:panel.index("\n}\n")]
        self.assertIn("in.old.onPanel = true;", panel)
        self.assertIn("backgroundHas(oldPanel) || overlayHasForegroundService(oldPanel)", panel)
        self.assertIn("== nanolaunchguard::Step::ForceStopNow", panel)
        # The blind stop in front of the start is gone.
        self.assertNotIn('c += "am force-stop " + nanolaunch::shellQuote(mPanelApp)', o)

    def test_the_guard_is_built_into_nano_and_unit_tested(self):
        header = arrangement.shipped_text(self.patch, f"{NANO}/NanoLaunchGuard.h")
        test = arrangement.shipped_text(self.patch, f"{NANO}/test/unit/NanoLaunchGuard_test.cpp")
        self.assertIsNotNone(header)
        self.assertIsNotNone(test)
        menu = nano_side(self.patch, "NanoMenu.h")
        self.assertIn('#include "NanoLaunchGuard.h"', menu)
        # No Android calls in it: Nano's Linux build shares it (nanoplat).
        for banned in ("property_", "android/", "utils/", "cutils/", "ALOG"):
            self.assertNotIn(banned, header)

    def test_system_server_writes_the_drawn_signal_once_per_activity_for_nanos_app_only(self):
        hook = arrangement.section_post(self.patch, "frameworks/base/services/core/java/com/android/server/wm/ActivityRecord.java")
        self.assertIsNotNone(hook)
        at = hook.index("    void onFirstWindowDrawn(WindowState win) {")
        hook = hook[at:hook.index("// stop tracking", at)]
        self.assertIn('android.os.SystemProperties.get("sys.gammaos.nano.launch_app", ""))', hook)
        self.assertIn('android.os.SystemProperties.set("sys.gammaos.nano.win_drawn_pkg", packageName);', hook)
        # Only when it changes: a second window of the same app is not another write.
        self.assertIn('!packageName.equals(android.os.SystemProperties.get("sys.gammaos.nano.win_drawn_pkg", ""))', hook)
        # All of it, not any of it: another app's window must not stand in for the launched one's.
        self.assertIn('if (packageName != null && packageName.equals( android.os.SystemProperties.get('
                      '"sys.gammaos.nano.launch_app", "")) && !packageName.equals(', " ".join(hook.split()))



class SearchReturnWiring(util.TestCase):
    """Item searchret: a game launched from the global search returns to its own system's list with the game
    selected (source pins; the lookup itself is host-tested in test_return_place)."""

    def setUp(self):
        self.patch = util.thimsy_patch(text=True)

    def side(self, rel):
        return nano_side(self.patch, rel)

    def test_review50_the_parked_overlay_leaves_the_place_for_its_raise_as_the_home(self):
        search = self.side("NanoMenuSearch.cpp")
        read = SdAdoptWiring.body(search, "void NanoMenu::returnPlaceReadProp()")
        self.assertLess(read.index("if (mOverlayMode && !mOverlayWallpaper) return;"),
                        read.index('property_set("sys.gammaos.nano.return_game", "");'))
        prep = SdAdoptWiring.body(self.side("NanoMenuOverlay.cpp"), "void NanoMenu::overlayPrepareXmb(int summon)")
        self.assertIn("if (mOverlayWallpaper) returnPlaceReadProp();", prep)

    def test_the_search_notes_the_game_and_the_commit_points_record_it(self):
        search = self.side("NanoMenuSearch.cpp")
        act = SdAdoptWiring.body(search, "void NanoMenu::gsearchStart(const GSearchResult& r)")
        self.assertEqual(act.count("mLaunchSearchRom = "), 2)   # a ROM hit and a Recently Played hit
        for kind in ("case PS3_RECENT:", "case PS3_ROM:"):
            part = act[act.index(kind):]
            self.assertLess(part.index("mLaunchSearchRom = "), part.index("launchXmbGame();"))
        xmb = self.side("NanoMenuXmb.cpp")
        self.assertEqual(xmb.count("noteLaunchPlace("), 3)   # an app's game, a recent entry, the common tail
        self.assertIn("noteLaunchPlace(-1, re.romPath);", xmb)
        overlay = self.side("NanoMenuOverlay.cpp")
        self.assertIn("noteLaunchPlace(fromRecent ? -1 : mXmbSystemIndex, romPath);", overlay)
        # A cancelled disc picker records nothing: the note is made only after discGate has answered.
        self.assertLess(overlay.index("if (discGate(romPath"), overlay.index("noteLaunchPlace("))

    def test_a_refused_or_cancelled_launch_leaves_no_note_armed(self):
        search = self.side("NanoMenuSearch.cpp")
        act = SdAdoptWiring.body(search, "void NanoMenu::gsearchStart(const GSearchResult& r)")
        self.assertEqual(act.count("searchLaunchNoteSettle();"), 2)
        self.assertIn("    if (mDiscLaunch.rom.empty()) mLaunchSearchRom.clear();",
                      SdAdoptWiring.body(search, "void NanoMenu::searchLaunchNoteSettle()"))
        # Only the game the search handed over is noted; any other launch clears the note.
        note = SdAdoptWiring.body(search, "void NanoMenu::noteLaunchPlace(int sysIdx, const std::string& romPath)")
        self.assertIn("const bool fromSearch = !mLaunchSearchRom.empty() && mLaunchSearchRom == romPath;", note)
        self.assertLess(note.index("mReturnPlaceRom.clear();"), note.index("if (!fromSearch) return;"))
        self.assertLess(note.index("if (!fromSearch) return;"), note.index("mReturnPlaceRom = romPath;"))
        # The disc picker's cancel sites drop the note too.
        for rel in ("NanoMenu.cpp", "NanoMenuPS3Menu.cpp", "NanoMenuSystem.cpp", "NanoMenuXmb.cpp"):
            self.assertIn("mLaunchSearchRom.clear();", self.side(rel), rel)
        # The overlay: refusals after the note drop it.
        overlay = self.side("NanoMenuOverlay.cpp")
        self.assertGreaterEqual(overlay.count("mReturnPlaceRom.clear(); mReturnPlaceSys.clear();"), 1)

    def test_the_menu_moves_onto_the_game_as_the_hand_off_starts(self):
        text = self.side("NanoMenuInput.cpp")
        call = "returnPlaceApply(true);"
        self.assertIn(call, text)
        self.assertLess(text.index(call), text.index("ndsSaveReturnPath();"))
        self.assertLess(text.index(call), text.index("esdeSaveReturnPath();"))
        # The resident overlay keeps its process: moved, never persisted.
        self.assertIn("returnPlaceApply(false);", self.side("NanoMenuOverlay.cpp"))

    def test_the_place_is_looked_up_by_path_and_never_picks_another_game(self):
        search = self.side("NanoMenuSearch.cpp")
        apply_ = SdAdoptWiring.body(search, "void NanoMenu::returnPlaceApply(bool persist)")
        self.assertIn("nanoreturnplace::resolve(", apply_)
        self.assertIn("Kind::None) return;", apply_)
        self.assertIn("if (!nanoreturnplace::usesProperty(persist, mEsdeTheme, mEsdeSettingsMinima, mNdsTheme)) return;",
                      apply_)   # ES-DE (also lent to Minima) and DSi keep their own
        self.assertIn('property_set("sys.gammaos.nano.return_game"', apply_)
        place = SdAdoptWiring.body(search, "bool NanoMenu::placeMenuOnGame(int sysIdx, int gameIdx)")
        self.assertIn("if (nanoreturnplace::esdeHome(mEsdeTheme, mEsdeSettingsMinima)) {", place)
        self.assertIn("mEsdeInGamelist = true;", place)
        self.assertIn("buildRomSubmenu(sysIdx, lvl);", place)
        self.assertIn("mListWrapSnap = true;", place)
        self.assertLess(place.index("if (sel < 0) return false;"), place.index("mPs3CatIdx = game;"))   # nothing moved
        tick = SdAdoptWiring.body(search, "void NanoMenu::returnPlaceTick()")
        self.assertLess(tick.index("if (mReturnWant.empty()) return;"), tick.index("uptimeMillis()"))   # free when idle
        self.assertIn("mLastPressMs > mReturnWantMs", tick)   # never once the user has moved
        self.assertIn("returnPlaceTick();", self.side("NanoMenuInput.cpp"))
        self.assertIn("returnPlaceReadProp();", self.side("NanoMenuPS3Menu.cpp"))

    def test_the_legacy_carousel_returns_to_the_launched_game_not_the_one_under_the_cursor(self):
        xmb = self.side("NanoMenuXmb.cpp")
        self.assertNotIn("if (!mSearchActive && mXmbSystemIndex >= 0) {", xmb)
        at = xmb.index("// Save return state (the legacy carousel)")
        block = xmb[at:at + 700]
        self.assertIn('snprintf(buf, sizeof(buf), "%d", sysIdx);', block)
        self.assertNotIn("mXmbSystemIndex", block)

    def test_the_helper_is_pure_and_built_into_nano(self):
        header = arrangement.shipped_text(self.patch, f"{NANO}/NanoReturnPlace.h")
        self.assertIsNotNone(header)
        self.assertIsNotNone(arrangement.shipped_text(self.patch, f"{NANO}/test/unit/NanoReturnPlace_test.cpp"))
        self.assertIn('#include "NanoReturnPlace.h"', nano_side(self.patch, "NanoMenu.h"))
        for banned in ("property_", "android/", "utils/", "cutils/", "ALOG"):
            self.assertNotIn(banned, header)


class SearchEntryWiring(util.TestCase):
    """Item searchui52: the search view looks the same, and a launched hit is returned to, whichever list opened
    the search (source pins; the rules are host-tested in test_return_place and test_search_home)."""

    def setUp(self):
        self.patch = util.thimsy_patch(text=True)

    def side(self, rel):
        return nano_side(self.patch, rel)

    def test_the_es_de_home_draws_the_search_view_with_or_without_a_menu_level_open(self):
        render = self.side("NanoMenuRender.cpp")
        at = render.index("nanosearchhome::EsdeRoute route;")
        block = render[at:at + 700]
        for flag in ("route.searchActive = mGSearchActive;", "route.modalOpen = ndsInModal();",
                     "route.keyboardOpen = mOskActive;", "route.nativeMenuLevel = esdeNativeMenu;",
                     "const bool esdeOtherModal = nanosearchhome::esdeDrawsXmbChrome(route);"):
            self.assertIn(flag, block)
        # The plain modal rule that hid the search under its keyboard is gone from that spot.
        self.assertNotIn("(!mOskActive || (mPs3WizActive && !oskOnSecondary)))\n                                            || esdeNativeMenu", render)

    def test_a_search_from_game_options_is_the_es_de_home_again_before_the_launch_places_the_menu(self):
        search = self.side("NanoMenuSearch.cpp")
        leave = SdAdoptWiring.body(search, "void NanoMenu::gsearchLeaveGameOptions()")
        self.assertLess(leave.index("mPs3Stack.clear();"), leave.index("esdeApplySettingsTheme();"))
        act = SdAdoptWiring.body(search, "void NanoMenu::gsearchStart(const GSearchResult& r)")
        for kind in ("case PS3_RECENT:", "case PS3_ROM:"):
            part = act[act.index(kind):]
            self.assertLess(part.index("gsearchLeaveGameOptions();"), part.index("launchXmbGame();"))
            self.assertLess(part.index("gsearchLeaveGameOptions();"), part.index("overlayLaunchGame();"))
        # The resident overlay places the menu inside the launch, in the same frame as the activation.
        self.assertIn("returnPlaceApply(false);", self.side("NanoMenuOverlay.cpp"))

    def test_the_search_view_is_never_lent_to_the_minima_settings_theme(self):
        # The ES-DE home is lent to Minima while a menu level is open: with the search
        # open over Game Options that drew the Minima list instead of the platform list's view.
        esde = self.side("NanoMenuEsdeMenu.cpp")
        body = SdAdoptWiring.body(esde, "void NanoMenu::esdeApplySettingsTheme()")
        self.assertIn("(mEsdeRootMenu || !mPs3Stack.empty()) && !mGSearchActive", body)
        search = self.side("NanoMenuSearch.cpp")
        opened = SdAdoptWiring.body(search, "void NanoMenu::gsearchOpen()")
        self.assertLess(opened.index("mGSearchActive = true;"), opened.index("esdeApplySettingsTheme();"))
        closed = SdAdoptWiring.body(search, "void NanoMenu::gsearchClose()")
        self.assertLess(closed.index("mGSearchActive = false;"), closed.index("esdeApplySettingsTheme();"))

    def test_a_search_opened_at_the_root_menu_closes_back_to_it(self):
        # Only a pushed level takes Minima off its categories list, so the lend that returns after the search
        # leaves the root menu where it was.
        body = SdAdoptWiring.body(self.side("NanoMenuEsdeMenu.cpp"), "void NanoMenu::esdeApplySettingsTheme()")
        self.assertIn("if (want && !mPs3Stack.empty()) mNdsAtRoot = false;", body)
        self.assertEqual(body.count("mNdsAtRoot = "), 1)

    def test_the_shared_rules_are_pure_headers(self):
        for rel in ("NanoReturnPlace.h", "NanoSearchHome.h"):
            header = arrangement.shipped_text(self.patch, f"{NANO}/{rel}")
            for banned in ("property_", "android/", "utils/", "cutils/", "ALOG"):
                self.assertNotIn(banned, header, rel)


class EsdeRootMenuWiring(util.TestCase):
    """CU-ESDE-ROOT: Back at the ES-DE platforms list and THIMSY SETTINGS open Minima's own categories list; it
    never opens in Kiosk Mode, and every way back to the home closes it (source pins; the scenarios esde_root_menu*,
    esde_thimsy_settings and overlay_esde_back play it)."""

    def setUp(self):
        self.patch = util.thimsy_patch(text=True)

    def body(self, rel, signature):
        return SdAdoptWiring.body(nano_side(self.patch, rel), signature)

    def test_kiosk_mode_is_asked_before_anything_else(self):
        opened = self.body("NanoMenuEsdeMenu.cpp", "void NanoMenu::esdeOpenRootMenu(int sfx)")
        self.assertRegex(opened.split("{", 1)[1].strip(), r"^if \(kioskMode\(\)\) return;")
        # Turned on from inside it: backing out ends at the ES-DE home.
        self.assertIn("if (kioskMode()) mEsdeRootMenu = false;", nano_side(self.patch, "NanoMenuPS3Menu.cpp"))

    def test_back_resumes_a_running_game_and_opens_the_menu_at_the_home(self):
        # The resident overlay is Android's home after the first game: there Back opens the menu too.
        back = self.body("NanoMenuInput.cpp", "void NanoMenu::handleBack()")
        self.assertRegex(back, r"if \(!esdeBack\(\)\) \{\s+if \(mOverlayMode && !mOverlayWallpaper\) overlayResume\(\);"
                               r"\s+else esdeOpenRootMenu\(2\);")

    def test_a_swipe_down_does_what_back_does_without_a_platform_too(self):
        swipe = self.body("NanoThemeEngine.cpp", "void NanoMenu::esdeTouchSwipe(int axis, int dir)")
        self.assertLess(swipe.index("handleBack(); return;"), swipe.index("if (mEsdeSysList.empty()) return;"))

    def test_every_way_home_closes_it(self):
        for rel, signature in (("NanoMenuEsdeMenu.cpp", "void NanoMenu::esdeReturnHome()"),
                               ("NanoMenuEsdeMenu.cpp", "void NanoMenu::esdeMenuExitAll()"),
                               ("NanoMenuEsdeMenu.cpp", "void NanoMenu::esdeCloseRootMenu(bool back)")):
            body = self.body(rel, signature)
            self.assertLess(body.index("mEsdeRootMenu = false;"), body.index("esdeApplySettingsTheme();"), signature)
        # The menu raised over a game starts clean, before the Quick Menu opens on it.
        raised = self.body("NanoMenuOverlay.cpp", "void NanoMenu::overlayPrepareXmb(int summon)")
        self.assertLess(raised.index("mEsdeRootMenu = false;"), raised.index("toggleQuickMenu();"))
        # Back held 3 s, where the overlay was the launcher already.
        held = self.body("NanoMenuOverlay.cpp", "void NanoMenu::overlayGoToLauncher()")
        self.assertLess(held.index("closeApplicationsView();"), held.index("esdeReturnHome();"))
        self.assertLess(held.index("esdeReturnHome();"), held.index("ps3HomeLanding();"))

    def test_back_held_keeps_a_running_update_and_frees_what_was_open(self):
        # esdeReturnHome hides any dialog, and an update without its dialog ends (otaFlowTick).
        held = self.body("NanoMenuOverlay.cpp", "void NanoMenu::overlayGoToLauncher()")
        self.assertIn("&& !(mPs3DlgActive && otaInProgress());", held)
        self.assertIn("if (esdeHome) esdeReturnHome();", held)
        # The levels are read before the menu stack is emptied.
        self.assertLess(held.index("if (esdeHome) homeCloseScreens();"), held.index("overlayStayAsLauncher("))
        home = self.body("NanoMenuInput.cpp", "void NanoMenu::functionHomeHeld()")
        self.assertLess(home.index("otaInProgress()"), home.index("homeCloseScreens();"))
        self.assertLess(home.index("homeCloseScreens();"), home.index("esdeReturnHome();"))

    def test_applications_closes_to_the_root_without_its_way_back(self):
        # A Quick Menu opened over the grid drops mAppsReturn; Minima's own Game list never shows on this home.
        closed = self.body("NanoMenuPS3Menu.cpp", "void NanoMenu::closeApplicationsView()")
        self.assertIn("if (mEsdeRootMenu && mPs3Stack.empty()) { mNdsAtRoot = true;", closed)

    def test_game_is_the_platforms_list_and_cannot_be_hidden(self):
        select = self.body("NanoMenuRender.cpp", "void NanoMenu::ndsNavSelect(bool allowLaunch)")
        self.assertIn('if (mEsdeRootMenu && mPs3Cats[mPs3CatIdx].name == "Game") { esdeCloseRootMenu(); return; }',
                      select)
        menu = nano_side(self.patch, "NanoMenuPS3Menu.cpp")
        self.assertIn('return id == "settings" || (id == "game" && (mEsdeTheme || mEsdeSettingsMinima));', menu)
        for signature in ("void NanoMenu::buildPs3Cats()", "void NanoMenu::catOrderToggle(int idx)",
                          "void NanoMenu::buildCatOrderList(Ps3Level& out)"):
            self.assertIn("catAlwaysShown(", SdAdoptWiring.body(menu, signature), signature)

    def test_the_startup_menu_pushes_no_list_over_the_es_de_home(self):
        landing = self.body("NanoMenuPS3Menu.cpp", "void NanoMenu::ps3HomeLanding()")
        self.assertIn("if (mEsdeTheme || mEsdeSettingsMinima || !applyBootToTarget()) {", landing)
        # The home opens that system's games itself, at a fresh start only: no place to return to, no button pressed.
        listed = self.body("NanoThemeEngine.cpp", "void NanoMenu::esdeRebuildSysList()")
        self.assertIn("if (mEsdeReturn.empty() && !mOverlayMode && mLastPressMs == 0) {", listed)

    def test_the_nano_settings_chooser_is_gone(self):
        for rel in ("NanoMenu.h", "NanoMenuEsdeMenu.cpp", "NanoMenuPS3Menu.cpp"):
            text = nano_side(self.patch, rel)
            for gone in ("PS3_CAT_SUBMENU", "Nano Settings", "NANO SETTINGS", "Full Settings"):
                self.assertNotIn(gone, text, rel)
        self.assertIn('trDyn("THIMSY SETTINGS")', nano_side(self.patch, "NanoMenuEsdeMenu.cpp"))
        folder = os.path.join(NANO_FILES, "ps3xmb", "i18n")
        for name in sorted(os.listdir(folder)) if os.path.isdir(folder) else ():
            with open(os.path.join(folder, name), encoding="utf-8") as f:
                words = json.load(f)
            self.assertIn("THIMSY", words["THIMSY SETTINGS"], name)
            for gone in ("NANO SETTINGS", "Nano Settings", "Full Settings"):
                self.assertNotIn(gone, words, name)


class BackToGamesWiring(util.TestCase):
    """CU-BACK-GAMES: every home theme's Back asks the one rule at its top level, and nothing else does (source pins;
    the scenarios back_to_games_* play it)."""

    def setUp(self):
        self.patch = util.thimsy_patch(text=True)

    def body(self, rel, signature):
        return SdAdoptWiring.body(nano_side(self.patch, rel), signature)

    def test_the_xmb_asks_it_only_with_nothing_open(self):
        # A dialog, a player, the search and the pushed levels keep their own Back.
        back = self.body("NanoMenuInput.cpp", "void NanoMenu::handleBack()")
        self.assertIn("else if (!ndsInModal() && backToGames()) {}", back)
        self.assertLess(back.index("backToGames()"), back.index("else ps3XmbBack();"))
        self.assertIn("if (mPs3Xmb && mPs3Stack.empty()) {",
                      self.body("NanoMenuPS3Menu.cpp", "nanobackgames::Act NanoMenu::backToGamesAct() const"))

    def test_the_dsi_menu_and_minima_ask_it_before_the_overlay_goes(self):
        back = self.body("NanoMenuRender.cpp", "void NanoMenu::ndsNavBack(bool key)")
        self.assertLess(back.index("ndsInModal()"), back.index("backToGames()"))
        self.assertLess(back.index("mNdsAtRoot = true;"), back.index("key && backToGames()"))
        self.assertLess(back.index("backToGames()"), back.index("else if (mOverlayMode)"))

    def test_the_dsi_dpad_up_opens_nothing_at_the_categories(self):
        # Up walks up a level as Back does, but it is no Back.
        up = self.body("NanoMenuInput.cpp", "void NanoMenu::handleUp()")
        self.assertIn("else ndsNavBack(/*key=*/false);", up)

    def test_a_back_held_for_the_way_home_moves_no_home(self):
        # What backKey marks as held is run by test_player_one_hold.
        act = self.body("NanoMenuPS3Menu.cpp", "nanobackgames::Act NanoMenu::backToGamesAct() const")
        self.assertIn("s.held = mKeyReplayHeld;", act)
        self.assertIn("mKeyReplayHeld = mKeyReplaying && mKeyReplay.front().held;",
                      self.body("NanoMenuInput.cpp", "bool NanoMenu::nextInputEvent(int fd, struct input_event& ev)"))
        # The ES-DE platforms list stays too: the way home never ends at the root menu (CU-ESDE-ROOT-4).
        opened = self.body("NanoMenuEsdeMenu.cpp", "void NanoMenu::esdeOpenRootMenu(int sfx)")
        self.assertLess(opened.index("if (mKeyReplayHeld) return;"), opened.index("esdeSfx(sfx);"))

    def test_the_quick_menu_of_a_power_hold_counts_as_the_buttons(self):
        self.assertIn("mQsReturn.byPower = true;",
                      self.body("NanoMenuPS3Menu.cpp", "void NanoMenu::openQuickPowerMenu()"))
        act = self.body("NanoMenuPS3Menu.cpp", "nanobackgames::Act NanoMenu::backToGamesAct() const")
        self.assertIn("(mQsReturn.valid || mQsReturn.byPower) && quickMenuOpen();", act)
        # Left with Left or Right it is a category as any other.
        self.assertIn("if ((mQsReturn.valid || mQsReturn.byPower) && !quickMenuOpen())\n        mQsReturn = QsReturn();",
                      nano_side(self.patch, "NanoMenuRender.cpp"))

    def test_a_right_click_reaches_no_menu_under_the_slide_clock(self):
        text = nano_side(self.patch, "NanoMenuInput.cpp")
        click = text[text.index("if (ev.code == BTN_RIGHT) {"):text.index("openXmbOpt();   // middle = options")]
        self.assertIn("else if (mPspClockRaisedOverlay || !(mPspClockOn || mPspClockReveal > 0.0f)) handleBack();", click)

    def test_over_an_app_it_is_never_the_home(self):
        act = self.body("NanoMenuPS3Menu.cpp", "nanobackgames::Act NanoMenu::backToGamesAct() const")
        self.assertIn('s.home = !mOverlayMode || (mOverlayWallpaper && '
                      'property_get_bool("persist.gammaos.nano.overlay_home", false));', act)

    def test_the_es_de_home_goes_to_its_platforms_never_to_minimas_list(self):
        go = self.body("NanoMenuPS3Menu.cpp", "bool NanoMenu::backToGames()")
        self.assertRegex(go, r"Act::Platforms:\s+esdeCloseRootMenu\(/\*back=\*/true\);\s+return true;")
        act = self.body("NanoMenuPS3Menu.cpp", "nanobackgames::Act NanoMenu::backToGamesAct() const")
        self.assertLess(act.index("if (mEsdeRootMenu)"), act.index("mMinimaTheme"))

    def test_minimas_prompt_names_where_back_leads(self):
        minima = nano_side(self.patch, "NanoMenuMinima.cpp")
        self.assertIn("const char* back = nanobackgames::prompt(backToGamesAct());", minima)
        self.assertIn("drawLegend(1, back, 0, BTN_EAST);", minima)
        folder = os.path.join(NANO_FILES, "ps3xmb", "i18n")
        for name in sorted(os.listdir(folder)) if os.path.isdir(folder) else ():
            with open(os.path.join(folder, name), encoding="utf-8") as f:
                words = json.load(f)
            for word in ("Back", "Game"):
                self.assertTrue(words.get(word), (name, word))


class EsdePlatformsWiring(util.TestCase):
    """CU-ESDE-PLATFORMS: Applications and Recently Played in the ES-DE platforms list (source pins; the scenarios
    esde_recent_platform, esde_apps_platform, esde_platform_switches and esde_recent_empty play it)."""

    def setUp(self):
        self.patch = util.thimsy_patch(text=True)

    def side(self, rel):
        return nano_side(self.patch, rel)

    def body(self, rel, signature):
        return SdAdoptWiring.body(self.side(rel), signature)

    def test_an_entry_of_the_platforms_list_is_never_a_raw_place_in_the_library(self):
        # Applications' and Recently Played's ids are far past the end of mXmbSystems: a read there crashes.
        raw = re.compile(r"mXmbSystems\[\s*(?:mEsdeSysList|esdeFocused\(\)|esdeFocSys|focSys|cellSys)\b")
        for rel in ("NanoThemeEngine.cpp", "NanoMenuEsdeMenu.cpp", "NanoMenuButtonMap.cpp", "NanoMenuSystem.cpp",
                    "NanoMenuPS3Menu.cpp", "NanoMenuSearch.cpp", "NanoEsdeStore.cpp", "NanoMenuInput.cpp", "NanoMenu.h"):
            self.assertIsNone(raw.search(self.side(rel)), rel)

    def test_a_game_is_launched_by_its_place_in_the_library(self):
        # As from its own system: its emulator, settings, saves and Quick Resume. -1 is the XMB's Recently Played.
        select = self.body("NanoThemeEngine.cpp", "bool NanoMenu::esdeSelect()")
        self.assertIn("if (esdeRowGame(mEsdeGameSel, &s, &g)) {", select)
        self.assertLess(select.index("mXmbSystemIndex = s;"), select.index("launchXmbGame();"))

    def test_applications_opens_the_grid_before_any_game_list(self):
        # Dual Screen's panel is always in the game list view: asked first, A opens the grid there too.
        select = self.body("NanoThemeEngine.cpp", "bool NanoMenu::esdeSelect()")
        self.assertLess(select.index("openApplicationsView();"), select.index("if (!mEsdeInGamelist) {"))

    def test_every_change_of_game_list_takes_the_same_step(self):
        engine = self.side("NanoThemeEngine.cpp")
        for signature, calls in (("void NanoMenu::esdeNav(int dx, int dy)", 3),
                                 ("void NanoMenu::esdeTouchSwipe(int axis, int dir)", 1),
                                 ("void NanoMenu::esdePage(int dir)", 0)):
            self.assertEqual(SdAdoptWiring.body(engine, signature).count("esdeStepSystem("), calls, signature)

    def test_the_shoulders_page_by_what_the_list_shows(self):
        # CU-ESDE-PAGE: L1, R1 and the nav hook; each kind of list notes what it shows, only as a game list.
        text = self.side("NanoMenuInput.cpp")
        self.assertEqual((text.count("esdePage(-1)"), text.count("esdePage(+1)")), (1, 1))
        self.assertIn('esdePage(!strcmp(navbuf, "l1") ? -1 : +1)', text)
        # The hook, as the buttons: what lies over the list has them first.
        self.assertLess(text.index('esdeOverlayKey(!strcmp(navbuf, "l1") ? BTN_TL : BTN_TR)'),
                        text.index('esdePage(!strcmp(navbuf, "l1") ? -1 : +1)'))
        engine = self.side("NanoThemeEngine.cpp")
        self.assertEqual(engine.count("if (gamelist) mEsdeShown = {"), 3)
        self.assertEqual(engine.count("mEsdeShown = "), 3)

    def test_the_system_prompt_names_the_buttons_that_do_it(self):
        prompts = self.body("NanoThemeEngine.cpp", "void NanoMenu::esdeViewPrompts(")
        self.assertIn('prompts.push_back({"lr", "page"});', prompts)
        self.assertNotIn('sysIcon = "lr"', prompts)
        # None for a grid, beside a monitor either: up/down only change platform past its first and last row.
        self.assertIn('if (primary->type == "grid") sysIcon.clear();', prompts)

    def test_the_games_stand_still_under_a_launch(self):
        # The return place is saved at the end of the fade, from the rows the game was started from.
        refresh = self.body("NanoThemeEngine.cpp", "void NanoMenu::esdeRefreshRecent(bool open)")
        first = refresh.split("{", 1)[1].strip()
        self.assertRegex(first, r"^if \(mWaitForRelease \|\| mLaunchFadeStart != 0 \|\| "
                                r"\(mOverlayMode && mOverlayLaunchPending\)\) return;")

    def test_the_switches_are_only_in_the_es_de_homes_game_systems(self):
        built = self.body("NanoMenuPS3Menu.cpp", "void NanoMenu::buildGameSystemsList(Ps3Level& out)")
        self.assertLess(built.index("PS3_GS_SYSTEM_ROW"), built.index("if (mEsdeTheme || mEsdeSettingsMinima)"))
        self.assertLess(built.index("PS3_GS_ESDE_ROW"), built.index("PS3_GS_ADD;"))
        # A and X; Y, L1 and R1 ask for a system's row.
        self.assertIn("case PS3_GS_ESDE_ROW:  { gsToggleEsdePlatform(it.a); return; }", self.side("NanoMenuPS3Menu.cpp"))
        self.assertEqual(self.side("NanoMenuInput.cpp").count("gsToggleEsdePlatform("), 2)


class SearchHomeWiring(util.TestCase):
    """Item searchhome: Search opens the view full screen with the bar highlighted; an empty query shows the five
    recent games (and "See more...") then the favorites; the first typed character shows the results (source pins; the choosing of
    the rows is host-tested in test_search_home)."""

    def setUp(self):
        self.patch = util.thimsy_patch(text=True)
        self.search = nano_side(self.patch, "NanoMenuSearch.cpp")

    def side(self, rel):
        return nano_side(self.patch, rel)

    def test_the_helper_is_pure_and_built_into_nano(self):
        header = arrangement.shipped_text(self.patch, f"{NANO}/NanoSearchHome.h")
        self.assertIsNotNone(header)
        self.assertIsNotNone(arrangement.shipped_text(self.patch, f"{NANO}/test/unit/NanoSearchHome_test.cpp"))
        self.assertIn('#include "NanoSearchHome.h"', nano_side(self.patch, "NanoMenu.h"))
        for banned in ("property_", "android/", "utils/", "cutils/", "ALOG"):
            self.assertNotIn(banned, header)
        self.assertIn("constexpr size_t kMaxRecent = 5;", header)

    def test_opening_shows_the_home_with_the_bar_focused_and_no_keyboard_and_an_empty_query(self):
        body = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchOpen()")
        self.assertIn("mGSearchQuery.clear();", body)
        self.assertIn("mGSearchOnBar = true;", body)
        self.assertIn("gsearchBuildHome();", body)
        self.assertNotIn("openOskForPassword", body)
        self.assertLess(body.index("gsearchBuildHome();"), body.index("mGSearchActive = true;"))
        # the Minima Applications bar still keeps its own search
        self.assertIn("minimaAppGridOpenSearch(); return;", body)

    def test_the_keyboard_opens_from_the_bar_by_a_or_a_tap(self):
        body = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchOpenKeyboard()")
        self.assertIn('openOskForPassword("Search"', body)
        self.assertIn("mOskQuery = mGSearchQuery;", body)
        sel = SdAdoptWiring.body(self.side("NanoMenuPS3Menu.cpp"), "void NanoMenu::ps3XmbSelect()")
        self.assertIn("if (mGSearchOnBar) gsearchOpenKeyboard(); else gsearchActivate();", sel)
        render = SdAdoptWiring.body(self.search, "void NanoMenu::renderGlobalSearch()")
        self.assertGreaterEqual(render.count("gsearchOpenKeyboard();"), 3)   # the bar's tap in Minima, DSi, XMB/ES-DE
        self.assertIn("gsearchOpenKeyboard();", SdAdoptWiring.body(self.search, "void NanoMenu::gsearchTouch()"))

    def test_typing_replaces_the_home_with_results_and_clearing_brings_it_back(self):
        sync = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchSync()")
        self.assertIn('mOskPasswordPrompt == "Search"', sync)
        self.assertIn("!mOsk.closing", sync)   # the cleared text of a closing keyboard is never read
        self.assertIn("if (blank || nowMs - mGSearchPendingAtMs >= 200) gsearchBuild(mOskQuery);", sync)
        self.assertIn("gsearchRefresh();", sync)   # a refresh keeps the user's place
        self.assertIn("nanosearchmatch::samePlace(mGSearchResults, was, place)",
                      SdAdoptWiring.body(self.search, "void NanoMenu::gsearchRefresh()"))
        build = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchBuild(const std::string& q)")
        # a list the workers published is made again without asking them again: no round of downloads
        for fetch in ("iptvFetchAsync();", "radioFetchAsync();"):
            self.assertIn("if (!again) " + fetch, build)
        empty = build[build.index("if (query.empty()) {"):build.index("mGSearchHome = false;")]
        self.assertIn("gsearchBuildHome();", empty)
        self.assertNotIn("mGSearchActive = false", empty)   # an empty query is the home, not "no search"
        self.assertIn("if (!mGSearchActive) { mGSearchActive = true; mGSearchAnim = 0.0f; }", build)
        self.assertEqual(SdAdoptWiring.body(self.search, "void NanoMenu::renderGlobalSearch()").count("gsearchSync();"), 1)

    def test_the_home_is_built_from_the_helper_and_launches_like_a_search_hit(self):
        home = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchBuildHome()")
        self.assertIn("nanosearchhome::build(rec, fav)", home)
        self.assertIn("x.exists = false;", home)   # a standalone app is not a game
        self.assertIn("gr.kind = PS3_RECENT;", home)
        self.assertIn("gr.kind = PS3_ROM;", home)
        self.assertIn("romFileExists(r.romPath)", home)
        self.assertIn("collectionResolveRoms(mXmbFavorites)", home)
        self.assertIn("hiddenKey(", home)
        self.assertNotIn("std::stable_sort", home)   # the helper's order is the order
        self.assertIn("constexpr int kSecRecent = 5, kSecFavorite = 6;", self.search)
        self.assertIn('"Recently Played", "Favorites" };', self.search)

    def test_the_home_is_not_rebuilt_every_frame(self):
        render = SdAdoptWiring.body(self.search, "void NanoMenu::renderGlobalSearch()")
        for banned in ("gsearchBuildHome()", "gsearchBuild(", "gsearchRebuildRows()", "romFileExists", "collectionResolveRom"):
            self.assertNotIn(banned, render)
        sync = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchSync()")
        # compared twice a second, not every frame
        self.assertLess(sync.index("nowMs - mGSearchHomeBuiltMs < 500) return;"), sync.index("gsearchHomeSignature()"))

    def test_a_row_names_what_it_opens_and_is_looked_up_when_it_is_opened(self):
        menu = self.side("NanoMenu.h")
        row = menu[menu.index("struct GSearchResult {"):menu.index("bool mGSearchActive = false;")]
        self.assertNotIn("int a = 0", row)   # never a place in a list
        self.assertIn("std::string sysId, payload;", row)
        start = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchStart(const GSearchResult& r)")
        self.assertLess(start.index("nanoreturnplace::resolve("), start.index("gsearchClose();"))
        self.assertLess(start.index("showRomMissingMsg(r.label);"), start.index("gsearchClose();"))
        self.assertIn("gsearchLibraryChanged();", SdAdoptWiring.body(
            self.side("NanoMenuPS3Menu.cpp"), "void NanoMenu::gamesMoved(int sysIdx, const std::vector<std::string>& before, "
                                              "const std::string& keepRom, bool keepTop)"))

    def test_a_result_whose_launch_waits_is_the_one_that_starts(self):
        loop = self.side("NanoMenu.cpp")
        fire = loop[loop.index("deferred launch firing"):]
        self.assertLess(fire.index("else if (mGSearchWaits) gsearchStartWaiting();"), fire.index("else handleSelect();"))
        start = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchStart(const GSearchResult& r)")
        self.assertEqual(start.count("gsearchKeepWaiting(r);"), 3)   # a recent game, a game, an app
        system = self.side("NanoMenuSystem.cpp")
        for fn in ("void NanoMenu::showLaunchBusyToast()", "void NanoMenu::cancelPendingLaunch()"):
            self.assertIn("mGSearchWaits = false;", SdAdoptWiring.body(system, fn))

    def test_the_rows_are_built_once_and_read_by_all_three_themes(self):
        rebuild = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchRebuildRows()")
        self.assertIn("mGSearchRowOf.assign(", rebuild)
        for fn in ("int NanoMenu::gsearchVisRow(int resultIdx) const", "int NanoMenu::gsearchTotalVisRows() const",
                   "int NanoMenu::gsearchResultAtVisRow(int target) const"):
            self.assertNotIn("for (", SdAdoptWiring.body(self.search, fn))   # no walk of the results per call
        render = SdAdoptWiring.body(self.search, "void NanoMenu::renderGlobalSearch()")
        self.assertNotIn("std::vector<VRow>", render)
        self.assertGreaterEqual(render.count("mGSearchRows[rr]"), 3)

    def test_rows_are_a_fingertip_tall_in_every_theme_and_the_hit_test_matches(self):
        render = SdAdoptWiring.body(self.search, "void NanoMenu::renderGlobalSearch()")
        self.assertEqual(render.count("nanodiscs::pickerRowPitch(W, H)"), 2)   # Minima and XMB / ES-DE
        self.assertIn("ndsPitchFor(W, H)", render)   # the DSi list's pitch, in DS units, from the same rule
        self.assertIn("pickerRowPitch(w, h) / scale", self.search)
        touch = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchTouch()")
        self.assertIn("ndsPitchFor(mWidth, mHeight)", touch)
        self.assertNotIn("kNdsPitch", self.search)
        self.assertNotIn("kNdsBtnH", self.search)

    def test_up_and_down_move_between_the_bar_and_the_list(self):
        move = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchMove(int dir)")
        self.assertIn("mGSearchOnBar = false; mGSearchSel = 0;", move)
        self.assertIn("if (dir < 0 && mGSearchSel <= 0) { mGSearchOnBar = true; return; }", move)

    def test_closing_the_view_closes_its_keyboard_and_forgets_the_state(self):
        close = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchClose()")
        self.assertIn('mOskPasswordPrompt == "Search"', close)
        for forgot in ("mGSearchHome = false;", "mGSearchOnBar = true;", "mGSearchBuiltQuery.clear();",
                       "mGSearchRows.clear();"):
            self.assertIn(forgot, close)

    def test_see_more_is_the_sixth_row_and_opens_the_full_recents_list(self):
        """Owner 2026-12-10: five recents, then "See more..." (only when there are more), which opens a list of
        every recent game in the same view; Back returns to the home on that row."""
        home = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchBuildHome()")
        self.assertIn("mGSearchMore ? nanosearchhome::buildAllRecents(rec)", home)
        self.assertIn("nanosearchhome::Section::SeeMore", home)
        self.assertIn("gr.kind = kKindSeeMore;", home)
        self.assertIn('trDyn("See more...")', home)
        self.assertIn("constexpr int kKindSeeMore = -7;", self.search)
        act = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchActivate()")
        see = act[:act.index("gsearchStart(r);")]
        self.assertIn("if (r.kind == kKindSeeMore)", see)
        self.assertIn("mGSearchMore = true;", see)
        self.assertIn("gsearchBuildHome();", see)
        self.assertNotIn("gsearchClose();", see)   # the view stays up
        back = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchBack()")
        self.assertIn("mGSearchMore = false;", back)
        self.assertIn("mGSearchResults[i].kind == kKindSeeMore) { mGSearchSel = i; break; }", back)   # the cursor on the row
        self.assertIn("gsearchClose();", back)   # Back anywhere else closes the view
        self.assertIn("void gsearchBack();", self.side("NanoMenu.h"))

    def test_back_from_every_theme_goes_through_gsearchback(self):
        self.assertIn("if (mGSearchActive) { gsearchBack(); return; }", self.side("NanoMenuPS3Menu.cpp"))   # XMB, ES-DE, pad and touch Back
        render = SdAdoptWiring.body(self.search, "void NanoMenu::renderGlobalSearch()")
        self.assertIn("dir > 0 && mGSearchActive) { gsearchBack();", render)   # Minima: swipe right
        touch = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchTouch()")
        self.assertIn("if (bar < 0) gsearchBack();", touch)   # DSi: the Back bar
        # a forced close (Back held 3 s, a theme change, the overlay going away) still closes everything
        for fn in ("void NanoMenu::gsearchClose()",):
            self.assertIn("mGSearchMore = false;", SdAdoptWiring.body(self.search, fn))

    def test_typing_clears_the_see_more_list_too_and_opening_starts_at_the_home(self):
        build = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchBuild(const std::string& q)")
        self.assertLess(build.index("mGSearchHome = false;"), build.index("mGSearchMore = false;"))
        self.assertLess(build.index("mGSearchMore = false;"), build.index("const size_t kMaxPerSection"))
        self.assertIn("mGSearchMore = false;", SdAdoptWiring.body(self.search, "void NanoMenu::gsearchOpen()"))

    def test_see_more_row_is_drawn_and_tapped_like_the_other_rows_in_every_theme(self):
        render = SdAdoptWiring.body(self.search, "void NanoMenu::renderGlobalSearch()")
        # one tap handler per theme reaches gsearchActivate for any row, the See more row included
        self.assertGreaterEqual(render.count("gsearchActivate();"), 3)
        self.assertIn("r.kind == kKindSeeMore ? std::string()", render)   # Minima: no section name on an action row
        self.assertIn("mGSearchMore ? trDyn(\"Recently Played\")", render)   # the XMB / ES-DE title
        for banned in ("gsearchBuildHome()", "gsearchBuild(", "gsearchRebuildRows()"):
            self.assertNotIn(banned, render)

    def test_only_recently_played_is_by_time_everything_else_is_alphabetical(self):
        header = arrangement.shipped_text(self.patch, f"{NANO}/NanoSearchHome.h")
        self.assertIn("inline int compareNames(", header)
        self.assertIn("std::stable_sort(fav.begin(), fav.end()", header)
        build = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchBuild(const std::string& q)")
        self.assertNotIn("strcasecmp(a.label", build)   # the locale-dependent compare is gone from the sorts
        self.assertEqual(build.count("nanosearchhome::compareNames(a.label, b.label) < 0"), 1)
        self.assertEqual(build.count("best(k"), 6)   # each section keeps its best, whatever order they were found in
        final = build[build.index("// Stable order:"):]
        self.assertIn("if (a.section != b.section) return a.section < b.section;", final)
        self.assertIn("nanosearchhome::compareNames(a.label, b.label) < 0", final)
        # the typed results do not float the recents first: they are collected in the Games section and sorted
        self.assertNotIn("recent", final.lower().replace("recently", ""))
        home = SdAdoptWiring.body(self.search, "void NanoMenu::gsearchBuildHome()")
        self.assertIn("x.name = ", home)   # the Favorites are sorted by the name the row shows

    def test_see_more_is_translated_in_all_languages(self):
        import json
        patch_langs = []
        for lang in ("ar", "da", "de", "el", "es", "fi", "fr", "he", "it", "ja", "ko", "nb", "nl", "pl", "pt",
                     "ru", "sv", "th", "tr", "zh-cn", "zh-tw"):
            added = nano_side(self.patch, f"ps3xmb/i18n/{lang}.json")
            line = next((ln for ln in added.splitlines() if ln.startswith(' "See more...": ')), None)
            self.assertIsNotNone(line, lang)
            value = json.loads("{" + line.strip().rstrip(",") + "}")["See more..."]
            self.assertTrue(value.endswith("..."), lang)
            self.assertGreater(len(value), 3, lang)
            patch_langs.append(lang)
        self.assertEqual(len(patch_langs), 21)

    def test_the_headings_are_translated_in_all_languages(self):
        import json
        for lang in ("ar", "da", "de", "el", "es", "fi", "fr", "he", "it", "ja", "ko", "nb", "nl", "pl", "pt",
                     "ru", "sv", "th", "tr", "zh-cn", "zh-tw"):
            # The three keys are ones Nano already had: only the whole file has them, not the patch's hunks.
            text = arrangement.shipped_text(self.patch, f"{NANO}/ps3xmb/i18n/{lang}.json")
            if text is None and not os.path.isdir(NANO_FILES):
                self.skipTest("neither nano/ nor an AOSP tree ($AOSP) with Nano's i18n files")
            self.assertIsNotNone(text, lang)
            table = json.loads(text)
            for key in ("Recently Played", "Favorites", "Search"):
                self.assertIn(key, table, f"{lang}: {key}")

    def test_a_launch_that_waits_starts_what_was_chosen_or_nothing(self):
        """The main loop presses A again when the system is ready: not on a row touch moved to, not on a dialog
        that opened meanwhile, and on DSi as the touch that launches."""
        loop = self.side("NanoMenu.cpp")
        dropped = loop.index("launchFocus() != mLaunchFocus)")
        fires = loop.index("if (mLaunchPending && !launchBehindModal() && isLaunchReady()) {")
        self.assertLess(dropped, fires)
        self.assertIn("cancelPendingLaunch();", loop[dropped:fires])
        fire = loop[fires:]
        self.assertLess(fire.index("ndsNavSelect(true);"), fire.index("else handleSelect();"))
        toast = SdAdoptWiring.body(self.side("NanoMenuSystem.cpp"), "void NanoMenu::showLaunchBusyToast()")
        self.assertLess(toast.index("mLaunchFocus = launchFocus();"), toast.index("mBios->running"))
        # DSi's bottom panel: the card a flick coasts over then is not chosen either; only a button settles it.
        select = SdAdoptWiring.body(self.side("NanoMenuRender.cpp"), "void NanoMenu::ndsNavSelect(bool allowLaunch)")
        self.assertEqual(select.count("ndsSettleGlide();"), select.count("if (!allowLaunch) ndsSettleGlide();"))


def section_new_side(patch, rel):
    """The lines PATCH's section for REL leaves in the file (context and added), hunk after hunk."""
    out, inside, hunk = [], False, False
    for line in patch.split("\n"):
        if line.startswith("diff --git "):
            if inside:
                break
            inside = line == f"diff --git a/{rel} b/{rel}"
        elif inside and line.startswith("@@ "):
            hunk = True
        elif inside and hunk and line[:1] in (" ", "+"):
            out.append(line[1:])
    return "\n".join(out)


class TriggerKeysWiring(util.TestCase):
    """Xbox-style triggers (xbox_triggers_plan.md step 2): every evdev reader of Nano's that acts
    on BTN_TL2/BTN_TR2 takes its events through NanoTriggerKeys.h's readEvent, so a pad with only trigger axes
    (gammapad's virtual pad) still pages the menus and plays L2/R2 in the Quick Resume runner
    (source pins on the new side of the patch's sections; the logic is
    host-tested in HostTests.test_trigger_keys)."""
    GAMMAPAD = "frameworks/native/services/gammapad"

    def setUp(self):
        self.patch = util.thimsy_patch(text=True)

    def side(self, rel):
        own = rel.startswith(NANO + "/")
        text = nano_side(self.patch, rel[len(NANO) + 1:]) if own else section_new_side(self.patch, rel)
        self.assertTrue(text, f"nano/ and the patch have no {rel}")
        return text

    def test_the_header_is_shipped_and_has_no_android_calls(self):
        header = arrangement.shipped_text(self.patch, f"{NANO}/NanoTriggerKeys.h")
        self.assertIsNotNone(header)
        self.assertIsNotNone(arrangement.shipped_text(self.patch, f"{NANO}/test/unit/NanoTriggerKeys_test.cpp"))
        # Nano's Linux build (nanoplat) can share it.
        for banned in ("property_", "android/", "utils/", "cutils/", "namespace android"):
            self.assertNotIn(banned, header)
        self.assertNotRegex(header, r"\bALOG")
        self.assertIn("constexpr int kPress32767 = 16384;", header)
        self.assertIn("constexpr int kRelease32767 = 12288;", header)
        # A table indexed at run time from inline functions: one definition for every file (no ODR split).
        self.assertIn("inline constexpr int kKey[2] = {BTN_TL2, BTN_TR2};", header)

    def test_the_menus_read_the_pads_through_it(self):
        menu = self.side(f"{NANO}/NanoMenuInput.cpp")
        self.assertIn('#include "NanoTriggerKeys.h"', menu)
        start = menu.index("bool NanoMenu::nextInputEvent(int fd, struct input_event& ev) {")
        body = menu[start:menu.index("        return false;\n    }\n", start)]
        # Only the device's own events go through it; a held-back key is still a replay.
        self.assertIn("while (nanotrig::readEvent(fd, &ev))", body)
        self.assertIn("if (!nanotrig::isPolicyKey(ev)) return true;", body)
        self.assertNotIn("read(fd, &ev, sizeof(ev))", body)
        self.assertLess(body.index("if (!mKeyReplaying) {"), body.index("nanotrig::readEvent"))
        # Every open forgets the fd number's old device, as nanoabxy does.
        self.assertEqual(menu.count("nanoabxy::forget(fd);\n        nanotrig::forget(fd);"), 2)
        self.assertEqual(menu.count("nanoabxy::forget(fd);\n                    nanotrig::forget(fd);"), 1)
        # And reads its triggers: one held as the device opens presses nothing when it is let go.
        self.assertEqual(len(re.findall(r"nanotrig::forget\(fd\);\n +nanotrig::resync\(fd\);", menu)), 3)
        # The menus' trigger cases stay as they are.
        self.assertIn("case BTN_TL2:", menu)

    def test_the_quick_resume_runner_gets_the_press_and_the_pull(self):
        menu = self.side(f"{NANO}/NanoMenu.cpp")
        self.assertIn('#include "NanoTriggerKeys.h"', menu)
        self.assertIn("while (nanotrig::readEvent(fd, &ev)) {", menu)
        self.assertIn("nanotrig::gateOf(fd).analog(ev.code, ev.value, &trigSide, &trigPull)", menu)
        self.assertIn("const unsigned trigId = trigSide ? RETRO_DEVICE_ID_JOYPAD_R2", menu)
        self.assertIn("runner.setAnalogButton(0, trigId, trigPull);", menu)
        # A trigger held as its pad opened makes no key event: the game's button follows the gate's state.
        self.assertRegex(menu, r"if \(gate\.makesKey\(trigSide\)\)\s+"
                               r"runner\.setButton\(0, trigId, gate\.down\(trigSide\)\);")
        runner = self.side(f"{NANO}/LibretroRunner.cpp")
        # padmerge56: the runner answers input_state from nanoslots::RunnerInput, which holds the constant.
        self.assertIn("return sInstance->mInput.state(port, device, index, id);", runner)
        self.assertIn("mInput.setAnalogButton(port, id, value);", runner)
        slots = self.side(f"{NANO}/NanoSlots.h")
        self.assertIn("inline constexpr unsigned kIndexAnalogButton = 2;", slots)
        # The pull itself (the axis, else the button at full scale) is nanoslots::RunnerInput::analogButton,
        # run by NanoSlots.RunnerInputAnalogButtonFallsBackToTheDigitalState (test_nano_slots).
        self.assertIn("if (index == kIndexAnalogButton) return analogButton(port, id);", slots)
        self.assertIn("void setAnalogButton(unsigned port, unsigned id, int16_t value);",
                      self.side(f"{NANO}/LibretroRunner.h"))

    def test_the_quick_resume_runner_reads_the_devices_again_after_lost_events(self):
        """The rules are run by NanoSlots_test; here only that the loop asks: a drop is seen before an fd without a
        port is dropped (Back can be on one), and the devices are read before the Back hold is judged."""
        menu = self.side(f"{NANO}/NanoMenu.cpp")
        loop = menu[menu.index("uint32_t inputGen = mInputGen;"):]
        self.assertLess(loop.index("ev.code == SYN_DROPPED"), loop.index("if (port < 0 &&"))
        self.assertLess(loop.index("quickResumeReadInput(runner, &backWasDown, &backPressStartMs);"),
                        loop.index("if (backPressStartMs > 0 && !handoffFired) {"))

    def test_every_raw_drain_of_a_pad_keeps_the_trigger_state(self):
        """Review finding (2026-12-16): the loops that read the pads raw and throw their events away (overlay raise
        and qs_summon raise, pop-up, Quick Resume splash, launch wait,
        boot screen, a sleep that began outside Nano, sleep and wake, power hold, the Control Center's All Apps poll)
        pass each event to nanotrig::observe, so a trigger let go during one is not still held and the next
        pull is one press; the SYN_REPORT that ends a kernel drop reads the triggers again (nanotrig::resync)."""
        wants = {
            f"{NANO}/NanoMenuOverlay.cpp": 2,
            f"{NANO}/NanoMenuPrompt.cpp": 1,
            f"{NANO}/NanoMenu.cpp": 2,
            f"{NANO}/NanoMenuInput.cpp": 5,
            f"{NANO}/NanoControlCenter.cpp": 1,
        }
        for rel, count in wants.items():
            text = self.side(rel)
            self.assertIn('#include "NanoTriggerKeys.h"', text, rel)
            self.assertEqual(text.count("nanotrig::observe("), count, rel)
        menu = self.side(f"{NANO}/NanoMenuInput.cpp")
        end = menu.index("mInputResync.erase(fd);\n", menu.index("if (ev.type == EV_SYN && ev.code == SYN_REPORT) {"))
        self.assertIn("nanotrig::resync(fd);", menu[end:end + 400])

    def test_the_thresholds_match_gammapads(self):
        """The two AOSP copies of the one threshold (gammapad's TriggerThreshold.h, from its component) agree, and
        its policy keys are the ones Nano skips."""
        texts = [arrangement.shipped_text(self.patch, f"{self.GAMMAPAD}/{rel}")
                 for rel in ("TriggerThreshold.h", "TriggerGate.h")]
        self.assertNotIn(None, texts, "gammapad's TriggerThreshold.h or TriggerGate.h is gone")
        gate = "\n".join(texts)
        for name, value in (("kTriggerPress", "16384"), ("kTriggerRelease", "12288"),
                            ("kTriggerKeyL", "0x290"), ("kTriggerKeyR", "0x291")):
            self.assertRegex(gate, rf"\b{name}\s*=\s*{value}\b")
        self.assertIn('"gammapad-triggers"', gate)


class BtDeviceRowWiring(util.TestCase):
    """The Bluetooth device list's three painters (Minima, DSi, XMB) lay out a row's name and type with NanoWizText
    (test 57: they were drawn over each other; source pins on the new side of the patch, the arithmetic is
    host-tested in NanoWizText_test)."""

    def test_every_painter_fits_the_name_and_the_type(self):
        src = section_new_side(util.thimsy_patch(text=True), f"{NANO}/NanoMenuPS3Menu.cpp")
        self.assertIn('#include "NanoWizText.h"', src)
        self.assertEqual(src.count("btDeviceRows(devs)"), 3)
        # Minima and DSi: the type beside the name only when every row has room for both.
        self.assertEqual(src.count("const bool beside = wiztext::allBeside(meas, texts, "), 2)
        self.assertEqual(src.count("return wiztext::fitItems(meas, texts, beside, rowSpec);"), 2)
        # XMB: in columns on the same condition.
        self.assertEqual(src.count("return wiztext::fitItems(meas, texts, columns, "), 1)
        # Nothing draws a detail at a place that ignores the text beside it.
        self.assertNotIn("typeX + DS(190.0f)", src)


class GlyphAtlasWiring(util.TestCase):
    """Item text (2026-12-10): the menu's glyph atlas is wired to NanoGlyphPack (source pins on the new side of
    the patch's NanoMenuRender.cpp section; the arithmetic is host-tested in test_glyph_pack)."""

    def setUp(self):
        self.patch = util.thimsy_patch(text=True)
        self.render = nano_side(self.patch, "NanoMenuRender.cpp")

    def test_a_glyph_is_packed_with_its_ring_and_the_uvs_cover_the_bitmap_only(self):
        r = self.render
        self.assertEqual(r.count("nanoglyph::pack(mAtlasCurX, mAtlasCurY, mAtlasRowH, bw, bh, mAtlasW, mAtlasH)"), 1)
        self.assertIn("slot.blockX, slot.blockY,", r)
        self.assertIn("slot.blockW, slot.blockH, GL_RGBA", r)   # the ring is uploaded with the glyph
        self.assertIn("nanoglyph::uv(slot, bw, bh, mAtlasW, mAtlasH)", r)
        self.assertIn("mAtlasCurX = slot.nextX;", r)
        self.assertIn("mAtlasRowH = slot.rowH;", r)
        # No bitmap-only upload and no 1-texel-gap packing left over.
        self.assertNotIn("bw, bh, GL_RGBA", r)
        self.assertNotIn("mAtlasCurX += bw + 1", r)
        self.assertNotIn("(float)mAtlasCurX / mAtlasW", r)

    def test_the_atlas_starts_in_the_corner_after_init_and_after_a_recycle(self):
        self.assertEqual(self.render.count("mAtlasCurX = 0;"), 2)   # initFont and resetGlyphAtlas
        self.assertEqual(self.render.count("mAtlasCurY = 0;"), 2)
        self.assertNotIn("mAtlasCurX = 1;", self.render)

    def test_drawing_and_measuring_share_the_raster_and_magnification_rules(self):
        r = self.render
        # drawText, drawTextGlow and measureText.
        self.assertEqual(r.count("nanoglyph::rasterPx(displayEm, nanoglyph::kMonoRasterMax)"), 3)
        self.assertNotIn("rasterPx > mFontSize", r)
        self.assertNotIn("displayEm > (float)mFontSize", r)
        # drawText and drawTextGlow, and measureText's mono width.
        self.assertEqual(r.count("nanoglyph::monoResidual(displayEm, nanoglyph::kMonoRasterMax)"), 3)
        self.assertEqual(r.count("nanoglyph::colorResidual(displayEm, mFontSize)"), 2)
        self.assertEqual(r.count("nanoglyph::snapPx(gx); gy = nanoglyph::snapPx(gy);"), 2)
        self.assertIn("nanoglyph::colorMeasureResidual(displayEm, mFontSize)", r)
        self.assertNotIn("strResidual", r)

    def test_ensureglyph_clamps_to_the_cap_not_the_master(self):
        r = self.render
        self.assertIn("if (rasterPx > nanoglyph::kMonoRasterMax) rasterPx = nanoglyph::kMonoRasterMax;", r)
        self.assertNotIn("if (rasterPx > mFontSize)", r)
        self.assertIn("if (fracEm > (float)nanoglyph::kMonoRasterMax + 0.5f) fracEm = 0.0f;", r)

    def test_the_shadow_offset_is_whole_pixels(self):
        self.assertIn("float off = nanoglyph::wholeOffset(fmaxf(1.0f, scale * 0.4f) * mTextOutlineWidthMul);", self.render)

    def test_the_helper_is_pure_and_in_the_patch(self):
        header = arrangement.shipped_text(self.patch, f"{NANO}/NanoGlyphPack.h")
        self.assertIsNotNone(header)
        self.assertIsNotNone(arrangement.shipped_text(self.patch, f"{NANO}/test/unit/NanoGlyphPack_test.cpp"))
        self.assertIn('#include "NanoGlyphPack.h"', self.render)
        for banned in ("GLES", "glTex", "android/", "utils/", "ALOG"):
            self.assertNotIn(banned, header)


class OverlayGateWiring(util.TestCase):
    """single53: every place a chord or summon opens an overlay over a game asks the gate (NanoOverlayGate.h), and
    the stacking paths are gone (pause53's map-over-the-Quick-Menu suspend, the map over a touch-only menu)."""

    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)

    def side(self, rel):
        own = rel.startswith(NANO + "/")
        text = nano_side(self.patch, rel[len(NANO) + 1:]) if own else section_new_side(self.patch, rel)
        self.assertTrue(text, f"nano/ and the patch have no {rel}")
        return text

    def body(self, text, sig):
        start = text.index(sig)
        return text[start:text.index("\n}\n", start)]

    def test_the_header_is_shipped_and_has_no_android_calls(self):
        header = arrangement.shipped_text(self.patch, f"{NANO}/NanoOverlayGate.h")
        self.assertIsNotNone(header)
        for banned in ("property_", "android/", "utils/", "cutils/", "namespace android"):
            self.assertNotIn(banned, header)
        self.assertNotRegex(header, r"\bALOG")
        self.assertIn('#include "NanoOverlayGate.h"', self.side(f"{NANO}/NanoMenu.h"))

    def test_the_state_comes_from_what_is_on_screen(self):
        ov = self.side(f"{NANO}/NanoMenuOverlay.cpp")
        state = self.body(ov, "nanogate::State NanoMenu::overlayGateState() const {")
        for line in ("s.overGame = mOverlayMode && mOverlayShown && !mOverlayWallpaper;",
                     "s.buttonMap = bmapActive();", "s.prompt = mPromptUp;",
                     "s.keyboard = mOskActive && !mAppGridOskOpen;",
                     "s.menuShown = mPs3Xmb && !mOverlayXmbDeferred;",
                     "s.applications = s.menuShown && mAppsSummoned && applicationsViewOpen();",
                     "s.quickMenu = s.menuShown && quickMenuOpen();"):
            self.assertIn(line, state)
        self.assertTrue(state.endswith("\n    return s;"), state[-200:])
        gate = self.body(ov, "nanogate::Verdict NanoMenu::overlayGate(nanogate::Chord chord) const {")
        self.assertIn("chord ignored: %s is up (one overlay at a time, close it first)", gate)
        self.assertIn("    const nanogate::State s = overlayGateState();\n"
                      "    const nanogate::Verdict v = nanogate::gate(s, chord);\n", gate)
        self.assertEqual(gate.count("return "), 1)
        self.assertTrue(gate.endswith("\n    return v;"), gate[-200:])

    def test_the_button_map_chord_asks_the_gate_and_never_suspends(self):
        src = self.side(f"{NANO}/NanoMenuButtonMap.cpp")
        chord = self.body(src, "bool NanoMenu::bmapChordKey(int fd, int code, int value) {")
        # The press only waits: every hotkey runs as its button is let go (the owner, 2026-12-27). Then the
        # map's own chord closes it, else its body (bmapOpenHere, wiibmap53) asks the gate. On the fork the
        # open is bmapOpenForChord, shared with Linux's padd chord (NanoMenuInput.cpp).
        self.assertIn("mChordWaits.add({code, fd, hkcombo::kButtonMap, -1});", chord)
        self.assertNotIn("bmapOpenForChord(", chord)
        self.assertNotIn("bmapClose(", chord)
        run = self.body(src, "void NanoMenu::bmapChordRun(int fd) {")
        self.assertLess(run.index('bmapClose(true, "the chord again");'), run.index("bmapOpenForChord(fd, 0, deviceOfFd(fd), mBmapChordPair);"))
        for_chord = self.body(src, "void NanoMenu::bmapOpenForChord(int fd, int code, const bmap::DeviceId& dev, bool notAnbernic) {")
        self.assertIn("const bool overGame = mOverlayMode && mOverlayShown && !mOverlayWallpaper;", for_chord)
        self.assertIn("if (code) mBmap->swallowUp.insert(code);\n    bmapOpenHere(fd, dev, notAnbernic, overGame);", for_chord)
        bm = self.body(src, "bool NanoMenu::bmapOpenHere(int fd, const bmap::DeviceId& dev, bool notAnbernic, bool overGame) {")
        gate = bm.index("if (overGame && overlayGate(nanogate::Chord::ButtonMap) != nanogate::Verdict::Open) return true;")
        self.assertLess(gate, bm.index("bmapLoadAssets(ui);"))
        self.assertLess(gate, bm.index("ui->open = true;"))
        for body in (chord, run, for_chord, bm):
            self.assertNotIn("overlayPauseApp(", body)
            self.assertNotIn("overlayMenuRaised(", body)
            self.assertNotIn("bmapAsksSuspendAgain", body)
        close = self.body(self.side(f"{NANO}/NanoMenuButtonMap.cpp"), "void NanoMenu::bmapClose(bool resumeApp, const char* why) {")
        self.assertNotIn("mBmapOverTouchOnly", close)
        for rel in ("NanoMenu.h", "NanoMenuOverlay.cpp", "NanoMenuButtonMap.cpp"):
            self.assertNotIn("mBmapOverTouchOnly", self.side(f"{NANO}/{rel}"), rel)
        # nano-144's NanoSuspendPlan.h is part of NanoOverlayPause.h on the fork (W39-SYNC035B).
        self.assertNotIn("bmapAsksSuspendAgain", self.side(f"{NANO}/NanoOverlayPause.h"))

    def test_the_button_map_has_the_users_font_size(self):
        """Its table and its label editor alike (the sizes themselves: NanoButtonMapLayout_test)."""
        body = self.body(self.side(f"{NANO}/NanoMenuButtonMap.cpp"), "static void bmapPrepareScene(NanoBmapUi* ui) {")
        self.assertLess(body.index("s.fontScale = ps3::gFontScale"), body.index("if (ui->editing)"))
        # Over a game the map can be the overlay's first picture, laid out before render() has read the setting.
        over = self.body(self.side(f"{NANO}/NanoMenuButtonMap.cpp"),
                         "void NanoMenu::bmapOpenOverApp(const bmap::DeviceId* rowDev) {")
        self.assertLess(over.index("refreshUserFontScale();"), over.index("bmapLayout(ui, mWidth, mHeight)"))

    def test_anbernic_start_asks_the_gate_over_a_game_only(self):
        inp = self.side(f"{NANO}/NanoMenuInput.cpp")
        run = self.body(inp, "void NanoMenu::menuChordRun(int hotkey, int fd) {")
        self.assertIn("const nanogate::Verdict v = overGame ? overlayGate(nanogate::Chord::Applications)\n"
                      "                                             : nanogate::Verdict::Open;", run)
        self.assertLess(run.index("if (v == nanogate::Verdict::Swallow) return;"), run.index("openApplicationsView();"))

    def test_the_menus_chords_run_as_their_button_is_let_go(self):
        """The owner, 2026-12-27: "hotkeys are always on key release", in Nano's menus too. A chord's press
        only waits (hkcombo::Waits); its release runs it, below what takes every key (a pop-up that came up
        meanwhile takes the release and nothing runs), and a lost release forgets it."""
        inp = self.side(f"{NANO}/NanoMenuInput.cpp")
        poll = inp[inp.index("chordLetGo = hkcombo::kNoHotkey;"):]
        let_go = poll.index("if (ev.value == 0) chordLetGo = mChordWaits.letGo(fd, ev.code);")
        dropped = poll.index("else if (ev.value == 1) mChordWaits.drop(fd, ev.code);")
        popup = poll.index("if (promptKey(ev.type, pc, ev.value)) continue;")
        run = poll.index("menuChordRun(chordLetGo, fd);")
        for step, later in ((let_go, dropped), (dropped, popup), (popup, run),
                            (run, poll.index("if (mBmap && bmapKey(fd, ev.type, ev.code, ev.value)) continue;"))):
            self.assertLess(step, later)
        for wait in ("mChordWaits.add({ev.code, fd, hkcombo::kSwitchScreen, -1});",
                     "mChordWaits.add({ev.code, fd, ev.code == BTN_SELECT ? hkcombo::kShader : hkcombo::kApplications, -1});"):
            self.assertEqual(poll.count(wait), 1, wait)
        chords = self.body(inp, "void NanoMenu::menuChordRun(int hotkey, int fd) {")
        for act in ("screenSwap();", "bmapChordRun(fd);", 'property_set("persist.gammaos.shader.enable"',
                    "closeApplicationsView();"):
            self.assertIn(act, chords)
        lost = self.body(inp, "void NanoMenu::inputEventsLost(int fd) {")
        self.assertIn("mChordWaits.dropDevice(fd);", lost)
        self.assertIn("mPairHeld) h = false; mChordWaits.clear(); }", self.side(f"{NANO}/NanoMenu.h"))

    def test_the_quick_menu_button_asks_the_gate(self):
        inp = self.side(f"{NANO}/NanoMenuInput.cpp")
        rel = self.body(inp, "void NanoMenu::quickMenuButtonReleased() {")
        self.assertLess(rel.index("if (overlayGate(nanogate::Chord::QuickMenu) == nanogate::Verdict::Swallow) return;"),
                        rel.index("toggleQuickMenu();"))

    def test_a_summon_on_the_raised_layer_asks_the_gate(self):
        ov = self.side(f"{NANO}/NanoMenuOverlay.cpp")
        at = ov.index("if (overlayGate(nanogate::chordForSummon(summon)) == nanogate::Verdict::Swallow) {")
        self.assertLess(ov.index('property_set("sys.gammaos.nano.qs_summon", "0");'), at)
        self.assertLess(at, ov.index("if (!mOverlayWallpaper && !bmapActive()) bmapOpenOverApp();", at))
        self.assertLess(at, ov.index("if (!mOverlayWallpaper && menuOpen) overlayMenuRaised(", at))
        # Review: a swallowed summon on a pop-up's layer keeps the pop-up standalone (answering it still
        # lowers the layer and resumes the game); only a menu that opens clears it.
        drained = ov[ov.rindex('property_set("sys.gammaos.nano.qs_summon", "0");', 0, at):at]
        self.assertNotIn("mPromptStandalone = false;", drained)
        opened = ov.index("} else {\n            mPromptStandalone = false;   // the menu opens on the layer", at)
        self.assertLess(opened, ov.index("if (!mOverlayWallpaper && !bmapActive()) bmapOpenOverApp();", at))

    def test_a_pop_up_waits_for_every_overlay_over_a_game(self):
        """Review: a pop-up over Applications was two layers on screen; it waits as for the Quick Menu."""
        prompt = self.side(f"{NANO}/NanoMenuPrompt.cpp")
        busy = self.body(prompt, "const char* NanoMenu::promptBusyReason() {")
        self.assertLess(busy.index('if (quickMenuShowing()) return "Quick Menu";'),
                        busy.index("if (const char* up = nanogate::popUpWaitsFor(nanogate::current(overlayGateState()))) "
                                   "return up;"))

    def test_the_power_hold_replaces_the_map(self):
        ps3 = self.side(f"{NANO}/NanoMenuPS3Menu.cpp")
        power = self.body(ps3, "void NanoMenu::openQuickPowerMenu() {")
        self.assertLess(power.index('bmapClose(false, "a power hold");'), power.index("mPs3Stack.push_back(lvl);"))
        self.assertIn("if (mOverlayXmbDeferred) overlayPrepareXmb(0);", power)

    def test_the_back_hold_still_closes_everything(self):
        ov = self.side(f"{NANO}/NanoMenuOverlay.cpp")
        home = self.body(ov, "void NanoMenu::overlayGoToLauncher() {")
        self.assertIn('bmapClose(false, "Back held 3 s");', home)
        self.assertIn('overlayStayAsLauncher("Back held");', home)
        self.assertNotIn("overlayGate(", home)
