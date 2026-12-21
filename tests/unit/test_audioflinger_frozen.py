"""armsnd53: ARMSX2's sound gone for good after Nano's overlays (build 52, owner 2026-12-16).

ARMSX2 (and Dolphin) play through AAudio/Oboe, whose IPlayer pause is a stub: Thimsy's pause before
the freeze does nothing for them, and their fast track runs empty while the app is frozen. After about
1 s AudioFlinger disabled it and signalled the client by storing a fixed value in the futex word; the
wake was lost to the freezer, and from the second such disable on the fixed value equalled what the
frozen thread waited for, so after the thaw it slept for good: silence until the app was closed.

Two fixes, both in Thimsy's AudioFlinger patch (ARMSX2 untouched):
- Track::signalClientFlag and RecordTrack::invalidate set the wake bit (as ServerProxy::releaseBuffer
  does) instead of the fixed store, so a wake lost to the freezer is caught when the wait restarts.
- system_server tells AudioFlinger which uid Nano froze (thimsy_frozen_uid / thimsy_thawed_uid); its
  tracks' empty underruns do not count, so no track of a frozen app is disabled at all
  (ThimsyFrozenUids.h, host-tested here with g++).
"""
import os
import re
import shutil
import tempfile

from tests import util
from tests.unit import test_nano_app_control as appcontrol
from tests.unit import test_nano_units as nano
from tests.unit import test_screen_arrangement as arrangement

PATCH = arrangement.PATCH
AF = "frameworks/av/services/audioflinger/"
HEADER = AF + "ThimsyFrozenUids.h"
TEST = os.path.join(util.TESTS, "fixtures", "audioflinger", "ThimsyFrozenUids_test.cpp")


def removed(patch, path):
    sec = appcontrol.section(patch, path)
    assert sec is not None, f"the patch doesn't change {path}"
    return "\n".join(l[1:] for l in sec.splitlines() if l.startswith("-") and not l.startswith("---"))


class FrozenUids(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.slurp(PATCH, text=True)

    def test_host_test(self):
        """Freeze, thaw, rapid toggles, other apps untouched, other parameters left for the HAL, malformed
        ones dropped; and the futex word model: the old fixed store loses the second frozen disable, the
        wake bit never does."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        text = arrangement.new_file(self.patch, HEADER)
        self.assertIsNotNone(text, "the patch doesn't create " + HEADER)
        work = tempfile.mkdtemp(prefix="thimsy-af-")
        try:
            with open(os.path.join(work, "ThimsyFrozenUids.h"), "w", encoding="utf-8") as f:
                f.write(text)
            exe = os.path.join(work, "frozen")
            self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", nano.GTEST,
                                    "-I", work, TEST, "-o", exe], timeout=300))
            proc = self.assertOk(util.run([exe]))
        finally:
            util.rmtree(work)
        self.assertRegex(proc.stdout, r"\n12 tests, 0 failed\n$")
        for name in ("ThimsyFrozenUids.NothingFrozenAtStart", "ThimsyFrozenUids.AFrozenAppsUnderrunsDoNotCount",
                     "ThimsyFrozenUids.AThawCountsThemAgain", "ThimsyFrozenUids.RapidToggles",
                     "ThimsyFrozenUids.AThawOfAnotherAppLeavesTheFrozenOne",
                     "ThimsyFrozenUids.SeveralAppsUpToTheSlots", "ThimsyFrozenUids.OtherParametersAreLeftForTheHal",
                     "ThimsyFrozenUids.MalformedOnesAreOursButDropped", "ThimsyFrozenUids.NegativeUidsAreNeverHeld",
                     "ThimsyFrozenUids.ThawAllClearsEveryHeldUid",
                     "ThimsyFutexWake.TheOldFixedStoreLosesTheSecondFrozenDisable",
                     "ThimsyFutexWake.SettingTheWakeBitNeverLosesIt"):
            self.assertIn("[       OK ] %s\n" % name, proc.stdout)

    def test_header_stands_alone(self):
        """No Android types: the host test runs the shipped file."""
        text = arrangement.new_file(self.patch, HEADER)
        self.assertEqual(re.findall(r"#include .*", text),
                         ["#include <atomic>", "#include <cstdint>", "#include <cstdlib>", "#include <cstring>"])

    def test_the_wake_bit_replaces_the_fixed_store(self):
        """Both stores of 0x40000000 (a disabled or invalidated playback track, an invalidated record
        track) set CBLK_FUTEX_WAKE instead; none is left."""
        gone = removed(self.patch, AF + "Tracks.cpp")
        self.assertEqual(gone.count("android_atomic_release_store(0x40000000, &cblk->mFutex);"), 2)
        new = appcontrol.added(self.patch, AF + "Tracks.cpp")
        self.assertEqual(new.count("android_atomic_or(CBLK_FUTEX_WAKE, &cblk->mFutex);"), 2)
        self.assertNotIn("0x40000000", new)

    def test_a_frozen_apps_tracks_are_never_disabled(self):
        """The fast-track and the normal-track underrun countdowns both skip a frozen uid, and only on an
        empty underrun (never per frame otherwise)."""
        new = appcontrol.added(self.patch, AF + "Threads.cpp")
        self.assertIn('#include "ThimsyFrozenUids.h"', new)
        self.assertIn("if (!thimsy::underrunCounts(thimsy::frozenUids(),\n"
                      "                                static_cast<int32_t>(track->uid()))\n"
                      "                            || --(track->retryCount()) > 0) {", new)
        self.assertIn("const bool thimsyCounts = thimsy::underrunCounts(thimsy::frozenUids(),\n"
                      "                        static_cast<int32_t>(track->uid()));\n"
                      "                if (thimsyCounts && --(track->retryCount()) <= 0) {", new)
        # A frozen app's normal track never makes the mixer wait for it (review: other normal tracks
        # on the output would stutter for the whole overlay); every other track as stock.
        self.assertIn("} else if (thimsyCounts && (mMixerStatusIgnoringFastTracks == MIXER_TRACKS_READY ||\n"
                      "                                mixerStatus != MIXER_TRACKS_READY)) {", new)
        self.assertEqual(new.count("thimsy::underrunCounts("), 2)

    def test_audioflinger_takes_the_parameter_from_system_server_only(self):
        """Global setParameters, from system_server or audioserver, handled before the HAL and the lock."""
        new = appcontrol.added(self.patch, AF + "AudioFlinger.cpp")
        self.assertIn("FrozenUids& frozenUids() {\n    static FrozenUids sFrozen;", new)
        block = new[new.index("if (ioHandle == AUDIO_IO_HANDLE_NONE\n"):]
        self.assertIn("isAudioServerOrSystemServerUid(IPCThreadState::self()->getCallingUid())", block)
        self.assertIn("thimsy::frozenUids().handleParameter(keyValuePairs.c_str())", block)
        self.assertIn("return NO_ERROR;", block)

    def test_system_server_tells_audioflinger(self):
        """Frozen before the freeze, then what the state is when the suspend ends; thawed after the thaw
        and at a close, but never while a newer suspend is under way or holds the app (one lock, one
        order: AudioFlingerHold); and "thawed all" once at start, before any suspend's frozen."""
        service = arrangement.new_file(self.patch, appcontrol.SERVICE)
        self.assertIn("AudioSystem.setParameters(NanoAppSuspendPolicy.audioFlingerFrozenParameter(uid, frozen));",
                      service)
        susp = service[service.index("private int suspend("):service.index("private int suspendFreeze(")]
        lock = susp[susp.index("synchronized (sAudioLock) {"):]
        self.assertLess(lock.index("thawAllOnce();"), lock.index("tellAudioFlinger(uid, sAfHold.begin(pkg));"))
        self.assertLess(susp.index("audio.thimsyPausePlayers(uid)"), susp.index("tellAudioFlinger(uid, sAfHold.begin(pkg));"))
        self.assertLess(susp.index("tellAudioFlinger(uid, sAfHold.begin(pkg));"), susp.index("suspendFreeze("))
        fin = susp[susp.index("} finally {"):]
        self.assertIn("synchronized (sAudioLock) {\n                tellAudioFlinger(uid, sAfHold.end(pkg, "
                      "sRegistry.isSuspended(pkg)));\n            }", fin)
        guarded = ("synchronized (sAudioLock) {\n"
                   "                if (!sAfHold.frozen(pkg, sRegistry.isSuspended(pkg))) tellAudioFlinger(uid, false);")
        res = service[service.index("private int resumeInternal(String pkg, long requestNs)"):
                      service.index("private void startPlayers(")]
        self.assertLess(res.index("thimsyResumeLSP(app)"), res.index(guarded))
        term = service[service.index("private int terminate("):service.index("private static void tellAudioFlinger(")]
        self.assertLess(term.index("mAm.forceStopPackage(pkg, userId);"),
                        term.index(guarded.replace("\n                ", "\n            ")))
        self.assertEqual(service.count("tellAudioFlinger(uid, true);"), 0)
        self.assertEqual(service.count("tellAudioFlinger(uid, false);"), 2)
        self.assertEqual(service.count("tellAudioFlinger("), 5)   # the two above, begin, end, the method
        self.assertIn("BackgroundThread.getHandler().post(ThimsyAppControlService::thawAllOnce);", service)
        once = service[service.index("private static void thawAllOnce() {"):]
        self.assertIn("synchronized (sAudioLock) {\n            if (sThawAllSent) return;\n"
                      "            sThawAllSent = true;\n            tellAudioFlingerThawAll();", once)
        self.assertIn("AudioSystem.setParameters(NanoAppSuspendPolicy.AUDIOFLINGER_THAW_ALL);", service)

    def test_aaudio_players_are_named_in_the_log(self):
        """'paused/AAudio' is Thimsy's own report, not a real pause: the pause says so."""
        monitor = appcontrol.added(self.patch, appcontrol.MONITOR)
        pause = monitor[monitor.index("int[] thimsyPausePlayers("):monitor.index("private void thimsyAwaitPaused(")]
        self.assertIn("AudioPlaybackConfiguration.PLAYER_TYPE_AAUDIO", pause)
        self.assertIn("cannot be paused (IPlayer is a stub for AAudio)", pause)
