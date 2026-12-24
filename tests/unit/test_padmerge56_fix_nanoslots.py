"""padmerge56 round 3, cluster nanoslots: the review's findings on Nano's session writes, the Quick Resume
runner and the RetroArch multitap files.

  X1 / GP-11   Nano writes "<seq>;<package>" to sys.gammaos.gamepad.session before it starts an app (every
               launch path), the DRM home waits for gammapad's answer on a worker (never on the render or
               input thread), and the home with no app left writes "<seq>;".
  NR-1         a runner session written before gammapad started (it ignores a value already set) is written
               again, bounded.
  NR-4         every Quick Resume exit that sets mExitRequested ends the runner session (the RetroArch
               hand-off replaces it with the app's).
  NR-5 / NM-9  the runner's sticks scale from each axis's own range; the right stick of a slot device is on
               ABS_Z/ABS_RZ.
  NR-6         input_state with a subclass device type reads the RetroPad underneath.
  NR-8         the runner serves the game's multitap core options (and only those).
  NR-2 / NR-3  the multitap writer's "written earlier" set is per RetroArch folder; one row that cannot be
               written does not stop the batch.
  NR-9         the table has a row for every multi-disc game's playlist (.m3u) title.
  NR-10        drastic-nano finds out whether a slot exists once per scan, not per fd per poll.

The C++ is host-built from the patch's sources (test_nano_units' runner: g++ -Wall -Werror, the GoogleTest
stand-in); what cannot link on the host (the Nano menu code, drastic-nano's input) is asserted against the
postimage of the patch, with a note on why.
"""
import json
import os
import pathlib
import re
import unittest

from tests import util
from tests.unit import test_nano_units as units
from tests.unit.test_padmerge56 import live_patch
from tests.unit.test_padmerge56_fix_nanomenus import function_text, section
from tests.unit.padmerge56_tier import slow_tier

ROOT = pathlib.Path(__file__).resolve().parents[2]
PATCH = ROOT / "patches/thimsy/0001-thimsy.patch"
NANO = "frameworks/base/cmds/gammaos-nano"
DRASTIC = "frameworks/base/cmds/drastic-nano"
TABLE = ROOT / "mods/retroarch-multitap/games.json"


@slow_tier
class HostPrograms(util.TestCase):
    """The pure code and the multitap writer, as shipped."""

    # test_nano_units' runner (g++ -Wall -Werror, the GoogleTest stand-in), without its other cases.
    build_and_run_sources = units.HostTests.build_and_run_sources

    def test_nano_slots_round3(self):
        headers, helpers, test = units.PLAIN["nanoslots"]
        proc = self.build_and_run_sources("nanoslots", headers, helpers, test, [],
                                          env_extra={"THIMSY_MULTITAP_TABLE": str(TABLE)})
        for name in (
                # X1: what a launch writes, and when the home ends it
                "NanoSlots.ALaunchWritesTheSessionOfAPlainAppNotOfAMenuAppOrDrasticsHost",
                "NanoSlots.TheHomeEndsAnAppSessionOnlyWhenNoAppIsLeft",
                "NanoSlots.ALaunchWaitsForTheSlotsFilesSessionLineToReachItsSeq",
                # NR-1
                "NanoSlots.ARunnerSessionWrittenBeforeGammapadStartedIsWrittenAgain",
                "NanoSlots.TheRunnerSessionRewriteIsBounded",
                # NR-5 / NM-9, NR-6, NR-8
                "NanoSlots.SticksScaleFromTheAxisOwnRange",
                "NanoSlots.TheRightStickOfASlotDeviceIsOnZAndRz",
                "NanoSlots.AnInputStateWithASubclassDeviceReadsTheUnderlyingDevice",
                "NanoSlots.TheRunnerServesTheGamesMultitapOptionsFromItsOptionsFile",
                "NanoSlots.EveryOptionKeyTheMultitapTableWritesIsServedByTheRunner"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertNotIn("SKIPPED", proc.stdout)   # the table-reading case ran

    def test_ra_multitap_round3(self):
        headers, helpers, test = units.PLAIN["ramultitap"]
        proc = self.build_and_run_sources("ramultitap", headers, helpers, test, [],
                                          env_extra={"THIMSY_MULTITAP_TABLE": str(TABLE)})
        for name in (
                "RaMultitap.AnotherConfigFolderGetsItsOwnFilesNotTheFirstFoldersMemory",
                "RaMultitap.ARecordOfAnOlderBuildHoldsItsFolderThroughItsId",
                "RaMultitap.ARowThatCannotBeWrittenDoesNotStopTheOthers",
                "RaMultitap.ARowTheFileSystemMayAcceptLaterIsRetriedAndWhatWasWrittenIsRecorded",
                "RaMultitap.AnUnsafeRowStillFailsButWhatWasWrittenStaysDeletedWhenDeleted"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        # The shipped table, with the playlist rows, still writes cleanly.
        self.assertIn("[       OK ] RaMultitap.TheShippedTableWritesCleanly\n", proc.stdout)


_PATCH_TEXT = []


def live(rel):
    """The postimage of REL's hunks in the patch ("" when it has none). The 18 MB patch is read once."""
    if not _PATCH_TEXT:
        _PATCH_TEXT.append(PATCH.read_text(errors="replace"))
    sec = section(_PATCH_TEXT[0], f"{rel}")
    return live_patch(sec) if sec else ""


class LaunchPathsWriteTheSession(unittest.TestCase):
    """X1 / GP-11, NR-1, NR-4. The Nano menu code does not link on the host: asserted on the postimage."""

    @classmethod
    def setUpClass(cls):
        cls.input_cpp = live(f"{NANO}/NanoMenuInput.cpp")
        cls.menu_cpp = live(f"{NANO}/NanoMenu.cpp")
        cls.overlay = live(f"{NANO}/NanoMenuOverlay.cpp")
        cls.cc = live(f"{NANO}/NanoControlCenter.cpp")
        cls.header = live(f"{NANO}/NanoMenu.h")

    def test_every_app_launch_funnel_writes_the_session_before_the_start(self):
        arm = function_text(self.input_cpp, "void NanoMenu::armAppLaunchTrigger(")
        # The session first, then the start: written before service.bootanim.nano_retroarch is set, on
        # every route out of the function (deferred home, held for the answer, plain).
        i = arm.index("appSessionWrite(")
        self.assertLess(i, arm.index("mLaunchTriggerDeferred = true"))
        self.assertLess(i, arm.index("mLaunchTriggerHeld.store(true)"))
        self.assertLess(i, arm.index('property_set("service.bootanim.nano_retroarch", "1")'))
        # An unset launch_app is the framework's default launch (RetroArch): the recent list launches it.
        self.assertIn('"com.retroarch.aarch64"', arm)
        # Every caller of the funnel the menus have (MENU_APPS, recents, the XMB games, apps, URLs).
        for rel in ("NanoMenuInput.cpp", "NanoMenuXmb.cpp", "NanoMenuPS3Menu.cpp"):
            text = live(f"{NANO}/{rel}")
            self.assertIn("armAppLaunchTrigger(", text, rel)

    def test_the_overlay_worker_writes_it_and_waits_off_the_render_thread(self):
        worker = self.overlay.split("void NanoMenu::overlayLaunchCommand(", 1)[1].split("bool NanoMenu::overlayLaunchPackage", 1)[0]
        i = worker.index("appSessionWrite(pkg)")
        self.assertLess(i, worker.index('property_set("sys.gammaos.nano.launch_app", pkg.c_str())'))
        self.assertLess(i, worker.index("system(finalCmd.c_str())"))
        # Inside the worker lambda (std::thread), never on the caller's thread: after the thread starts.
        self.assertLess(worker.index("std::thread(["), i)
        self.assertIn("appSessionWait(seq, nullptr)", worker)

    def test_the_wait_is_a_workers_and_the_exit_never_loses_the_start(self):
        wait_users = [m.start() for m in re.finditer(r"appSessionWait\(", self.input_cpp + self.overlay)]
        self.assertEqual(2, len(wait_users) - 1, "the definition and its two callers (the DRM home's worker, the overlay worker)")
        ack = function_text(self.input_cpp, "void NanoMenu::appSessionAckThenFire(")
        self.assertIn("std::thread(", ack)
        self.assertLess(ack.index("std::thread("), ack.index("appSessionWait("))
        # No gammapad to answer: nothing is waited for (test_padmerge56_fix_r7_nano runs it).
        self.assertLess(ack.index("!appSessionAnswered()"), ack.index("std::thread("))
        # The held start is released by whichever comes first: the worker, the exit, the end of the loop.
        # (pollInput's exit branch, right before it asks the loop to end.)
        exit_branch = self.input_cpp.split("fireHeldLaunchTrigger();   // review X1: a start still waiting", 1)[1][:200]
        self.assertIn("mExitRequested = true;", exit_branch)
        self.assertIn("fireHeldLaunchTrigger();   // review X1: an app start still waiting", self.menu_cpp)
        fire = function_text(self.input_cpp, "void NanoMenu::fireHeldLaunchTrigger() {")
        self.assertIn("mLaunchTriggerHeld.exchange(false)", fire)
        # The input thread's wait is nowhere: the only sleeping read of the slots file is appSessionWait's,
        # and its callers are the two workers above.
        self.assertEqual(1, self.input_cpp.count("usleep(5000)"))

    def test_the_home_ends_the_session_when_no_app_is_left(self):
        self.assertIn("if (!mOverlayMode) appSessionEndIfNoApp();", self.menu_cpp)
        became = function_text(self.overlay, "void NanoMenu::overlayBecameHome() {")
        self.assertIn("appSessionEndIfNoApp();", became)
        # A kept app is named (left_pkg) before the home takes over, so its session is not ended.
        quit_ = function_text(self.overlay, "void NanoMenu::overlayQuitToHome(bool keepApp) {")
        self.assertLess(quit_.index('if (keepAlive) property_set("sys.gammaos.nano.left_pkg"'),
                        quit_.index("overlayBecameHome();"))
        self.assertIn("if (mOverlayWallpaper) appSessionEndIfNoApp();", self.overlay)
        end = function_text(self.input_cpp, "void NanoMenu::appSessionEndIfNoApp() {")
        self.assertIn("appSessionEndWanted(", end)
        self.assertIn("sys.gammaos.nano.left_pkg", end)

    def test_a_dual_screen_top_app_gets_the_session_the_bottom_app_does_not(self):
        # An app that replaces the top (or both-panel) app has the pad; the bottom panel's app never
        # does (owner rule: the pad is never on the secondary screen), so it must not end the game's session.
        self.assertEqual(2, self.cc.count("appSessionWrite(pkg);"))
        for m in re.finditer(r"appSessionWrite\(pkg\);", self.cc):
            around = self.cc[max(0, m.start() - 700):m.end() + 300]
            self.assertIn('property_set("sys.gammaos.nano.launch_app", pkg.c_str());', around)
            self.assertNotIn("mCcBottomApp = pkg", around)   # the bottom-panel path is not one of them

    def test_quick_resume_exits_end_the_runner_session(self):
        # NR-4: every QR exit that sets mExitRequested ends it first (the loop's top call is never reached
        # again). The two RetroArch hand-offs hand the app's own session over in the same write.
        text = self.menu_cpp
        qr_exits = [m.start() for m in re.finditer(r"mExitRequested = true;", text)]
        covered = 0
        for pos in qr_exits:
            before = text[max(0, pos - 450):pos]
            if "runnerSessionEnd(" in before:
                covered += 1
        self.assertEqual(4, covered, "drastic fade-out, drastic-nano start, libretro hand-off, APK fallback")
        self.assertEqual(2, text.count('runnerSessionEnd(android::base::GetProperty("sys.gammaos.nano.launch_app", ""));'))
        end = function_text(self.input_cpp, "void NanoMenu::runnerSessionEnd(const std::string& handoffPkg) {")
        self.assertIn("launchSessionTarget(handoffPkg", end)
        self.assertIn("mRunnerRetry.end();", end)

    def test_the_runner_session_is_written_again_when_gammapad_missed_it(self):
        # NR-1: event driven (slots_gen) and once when the answer window ends; the check lives apart from
        # runnerSessionStart (which never waits or reads) and from the per-frame rescan (no property reads).
        check = function_text(self.input_cpp, "void NanoMenu::runnerSessionCheck(bool slotsMoved) {")
        self.assertIn("mRunnerRetry.rewrite(", check)
        self.assertIn("deadlineDue(", check)
        self.assertIn("nextSessionValue(cur, mRunnerTarget)", check)
        rescan = function_text(self.input_cpp, "void NanoMenu::qrSlotsRescan() {")
        self.assertIn("runnerSessionCheck(moved);", rescan)
        self.assertNotIn("property_get", rescan)


class RunnerCode(unittest.TestCase):
    """NR-5, NR-6, NR-8 in the runner and its loop."""

    @classmethod
    def setUpClass(cls):
        cls.runner = live(f"{NANO}/LibretroRunner.cpp")
        cls.menu_cpp = live(f"{NANO}/NanoMenu.cpp")

    def test_the_runner_answers_input_state_through_the_tested_helper(self):
        fn = function_text(self.runner, "int16_t LibretroRunner::onInputState(")
        self.assertIn("mInput.state(port, device, index, id)", fn)
        self.assertNotIn("== RETRO_DEVICE_JOYPAD", fn)   # no unmasked compare in the runner itself
        self.assertIn("kRetroPad == RETRO_DEVICE_JOYPAD", self.runner)   # the header's copies are pinned

    def test_the_loop_scales_sticks_from_the_axis_range(self):
        self.assertNotIn("(ev.value - 128) * 256", self.menu_cpp)
        self.assertIn("nanoslots::stickEvent(stickRangesOf(fd), ev.code, ev.value, &stick)", self.menu_cpp)

    def test_core_options_are_read_before_retro_init_and_served_for_the_multitap_keys(self):
        init = self.runner.split("bool LibretroRunner::init(", 1)[1]
        self.assertLess(init.index("retro_get_system_info(&sysInfo)"), init.index("    retro_init();"))
        self.assertLess(init.index("runnerOptionValues("), init.index("    retro_init();"))
        self.assertIn("sInstance->mOptions.find(std::string_view(var->key))", self.runner)
        # After the hard-coded keys the runner needs (no PROT_EXEC in the bootanim domain), never ahead of them.
        self.assertLess(self.runner.index('strncmp(var->key, "snes9x_", 7)'), self.runner.index("mOptions.find"))


class Table(unittest.TestCase):
    """NR-9: what RetroArch names a per-game file by is the content file's name."""

    def test_every_disc_tagged_game_has_a_row_for_its_playlist_title(self):
        games = json.loads(TABLE.read_text(encoding="utf-8"))["games"]
        tag = re.compile(r"\s*\((?:Disc|Disk) \d+(?: of \d+)?\)")
        have = {(g["system"], g["core"], g["game"]) for g in games}
        tagged = [g for g in games if tag.search(g["game"])]
        self.assertGreater(len(tagged), 40)   # 16 PSX games x 3 cores, and the NES compilations
        missing = []
        for g in tagged:
            base = " ".join(tag.sub("", g["game"]).split())
            if (g["system"], g["core"], base) not in have:
                missing.append((g["core"], g["game"], base))
        self.assertEqual([], missing)
        # The playlist row writes what the disc rows do.
        by = {(g["system"], g["core"], g["game"]): g for g in games}
        row = by[("psx", "Beetle PSX HW", "Tales of Destiny II (USA)")]
        disc = by[("psx", "Beetle PSX HW", "Tales of Destiny II (USA) (Disc 3 of 3)")]
        self.assertEqual(disc["options"], row["options"])
        self.assertEqual(disc["remap"], row["remap"])

    def test_coverage_counts_the_rows(self):
        d = json.loads(TABLE.read_text(encoding="utf-8"))
        for system, c in d["coverage"].items():
            if "excluded" in c:
                continue
            self.assertEqual(c["rows"], sum(1 for g in d["games"] if g["system"] == system), system)

    def test_the_runners_option_keys_are_the_ones_the_table_writes(self):
        d = json.loads(TABLE.read_text(encoding="utf-8"))
        written = {k for g in d["games"] for k in g["options"]}
        header = live(f"{NANO}/NanoSlots.h")
        listed = set(re.findall(r'"([A-Za-z0-9_]+)",\n',
                                header.split("kRunnerOptionKeys[] = {", 1)[1].split("};", 1)[0]))
        self.assertEqual(written, listed)


class DrasticInput(unittest.TestCase):
    """NR-10. drastic-nano's input does not link on the host: asserted on the postimage."""

    def test_anyslot_is_known_per_scan_not_walked_per_fd_per_poll(self):
        cpp = live(f"{DRASTIC}/InputMap.cpp")
        hdr = live(f"{DRASTIC}/InputMap.h")
        poll_loop = cpp.split("// ---- Drain gamepad event devices ----", 1)[1].split("while (nanotrig::readEvent(fd, &ev))", 1)[0]
        self.assertNotIn("fdPlayer.find(other)", poll_loop)       # no walk over the other fds
        self.assertIn("const bool anySlot = st->anySlot;", poll_loop)
        scan = cpp.split("closedir(d);", 1)[1]
        self.assertIn("st->anySlot = true;", scan[:600])
        self.assertIn("bool anySlot", hdr)
        close = function_text(cpp, "void closeDeviceFds(InputState* st) {")
        self.assertIn("st->fdPlayer.clear();", close)
        self.assertIn("st->anySlot = false;", close)


if __name__ == "__main__":
    unittest.main()
