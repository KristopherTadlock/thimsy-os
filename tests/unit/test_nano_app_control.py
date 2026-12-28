"""The overlay's suspend, resume and close of the app with focus through system_server (PLAN.md section 1:
thimsy_app_control, com.android.server.am.ThimsyAppControlService).

Runs AppControlCheck (tests/fixtures/nano_app_control) against NanoAppSuspendPolicy as
the Thimsy patch creates it: what may be suspended (D7: never the framework, SystemUI, the
Android launcher, the Nano Keyboard's ShaderControl, system uids, persistent apps or the keyboard), only
root may ask, a synchronous call while frozen resumes the app instead of killing it (D6), and a caller's
death resumes what it suspended. Text checks on the patch cover the service's wiring: the freeze is the
cached-app freezer's (binder first, then the cgroup, sticky), the service is registered in Nano mode only,
a suspended app's ANRs are dropped, Nano and nano-rescue call it with the same descriptor and codes, and
its SELinux type is in place.
"""
import os
import re
import shutil
import tempfile

from tests import util
from tests.unit import test_screen_arrangement as arrangement

FIX = os.path.join(util.TESTS, "fixtures", "nano_app_control")
GAMMAOS = "frameworks/base/services/core/java/com/android/server/gammaos"
AM = "frameworks/base/services/core/java/com/android/server/am"
POLICY = GAMMAOS + "/NanoAppSuspendPolicy.java"
SERVICE = AM + "/ThimsyAppControlService.java"
OPTIMIZER = AM + "/CachedAppOptimizer.java"
ANR = AM + "/ProcessErrorStateRecord.java"
AUDIO = "frameworks/base/services/core/java/com/android/server/audio"
MONITOR = AUDIO + "/PlaybackActivityMonitor.java"
AUDIOSERVICE = AUDIO + "/AudioService.java"
INTERNAL = "frameworks/base/media/java/android/media/AudioManagerInternal.java"
SYSSERVER = "frameworks/base/services/java/com/android/server/SystemServer.java"
NANO = "frameworks/base/cmds/gammaos-nano"
CLIENT = NANO + "/NanoAppSuspendClient.cpp"
RESCUE = NANO + "/rescue/nano_rescue.cpp"
AUDIO_CHECK = NANO + "/test/java/NanoAppSuspendPolicyAudioCheck.java"
SEPOLICY = "system/sepolicy/private/"
CHECKS = ("apps_may_be_suspended", "never_suspended", "only_root_may_ask", "sync_while_frozen_resumes_never_kills",
          "status_codes_distinct", "caller_death_resumes_what_it_suspended", "a_resume_ends_it_for_everyone",
          "terminate_ends_it_too", "app_has_focus", "a_late_suspend_never_refreezes_after_its_resume",
          "an_old_resume_never_thaws_a_newer_suspend", "a_close_always_goes_ahead_and_supersedes_older_requests",
          "a_superseded_suspend_leaves_its_players_to_a_newer_suspend",
          "a_start_not_reported_yet_still_counts_as_playing", "a_player_still_paused_after_its_resume_is_started_again",
          "a_player_that_played_and_then_paused_itself_is_left_paused",
          "a_check_of_an_earlier_resume_is_dropped_by_a_suspend_that_began_since",
          "a_suspend_that_froze_everything_is_ok", "a_busy_binder_is_tried_again_while_time_is_left",
          "a_busy_binder_with_no_time_or_round_left_is_not_frozen", "a_failed_freeze_is_not_tried_again",
          "not_frozen_is_its_own_status", "players_stay_paused_only_while_something_is_frozen",
          "a_resume_between_rounds_supersedes_the_next_round", "the_start_report_is_kept_for_the_logs",
          "audioflinger_is_told_which_uid_is_frozen", "a_late_thawed_never_follows_a_newer_suspends_frozen",
          "a_superseded_older_suspend_never_says_thawed_under_a_newer_freeze",
          "a_suspend_that_froze_nothing_says_thawed", "rapid_raises_end_thawed")


def section(patch, path):
    """The patch's diff of PATH (None when it has none)."""
    m = re.search(r"(?ms)^diff --git a/" + re.escape(path) + r" b/.*?(?=^diff --git a/|\Z)", patch)
    return m.group(0) if m else None


def added(patch, path):
    """The lines the patch adds to PATH, joined (without the leading +)."""
    sec = section(patch, path)
    assert sec is not None, f"the patch doesn't change {path}"
    return "\n".join(l[1:] for l in sec.splitlines() if l.startswith("+") and not l.startswith("+++"))


def javac_ok():
    """A javac that compiles Java 11 (Set.of): JAVA_HOME's, the PATH's, or the AOSP tree's JDK 17."""
    cands = []
    if os.environ.get("JAVA_HOME"):
        cands.append(os.path.join(os.environ["JAVA_HOME"], "bin"))
    p = shutil.which("javac")
    if p:
        cands.append(os.path.dirname(p))
    cands.append(os.path.join(util.AOSP, "prebuilts", "jdk", "jdk17", "linux-x86", "bin"))
    for d in cands:
        javac, java = os.path.join(d, "javac"), os.path.join(d, "java")
        if not (os.path.isfile(javac) and os.path.isfile(java)):
            continue
        proc = util.run([javac, "-version"])
        m = re.search(r"javac (\d+)(?:\.(\d+))?", proc.stdout + proc.stderr)
        if m and (int(m.group(1)) >= 11 or (m.group(1) == "1" and int(m.group(2) or 0) >= 11)):
            return javac, java
    return None


class Policy(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.error = None
        tools = javac_ok()
        if not tools:
            cls.error = "no javac for Java 11 or later (JAVA_HOME, PATH or the AOSP tree's JDK 17)"
            return
        cls.javac, cls.javabin = tools
        patch = util.thimsy_patch(text=True)
        cls.work = tempfile.mkdtemp(prefix="thimsy-appcontrol-")
        cls.classes = os.path.join(cls.work, "classes")
        os.makedirs(cls.classes)
        text = arrangement.new_file(patch, POLICY)
        assert text is not None, "the patch doesn't create NanoAppSuspendPolicy.java"
        src = os.path.join(cls.work, "NanoAppSuspendPolicy.java")
        with open(src, "w", encoding="utf-8") as f:
            f.write(text)
        text = arrangement.shipped_text(patch, AUDIO_CHECK)
        assert text is not None, "NanoAppSuspendPolicyAudioCheck.java is not there"
        audio = os.path.join(cls.work, "NanoAppSuspendPolicyAudioCheck.java")
        with open(audio, "w", encoding="utf-8") as f:
            f.write(text)
        proc = util.run([cls.javac, "-nowarn", "-encoding", "UTF-8", "-d", cls.classes, src, audio,
                         os.path.join(FIX, "AppControlCheck.java")], timeout=300)
        if proc.returncode:
            raise AssertionError("javac failed:\n" + proc.stdout + proc.stderr)

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "work", None):
            util.rmtree(cls.work)

    def setUp(self):
        super().setUp()
        if self.error:
            self.skipTest(self.error)

    def test_checks_pass(self):
        """See AppControlCheck.java for each check."""
        out = self.assertOk(util.run([self.javabin, "-cp", self.classes,
                                      "com.android.server.gammaos.AppControlCheck"])).stdout
        for name in CHECKS:
            self.assertIn(f"PASS {name}\n", out)
        self.assertNotIn("FAIL", out)
        self.assertTrue(out.endswith("ALL PASSED\n"), out)

    def test_the_players_a_suspend_paused_are_started_once(self):
        """See nano/test/java/NanoAppSuspendPolicyAudioCheck.java: a game's sound after the Quick Menu."""
        out = self.assertOk(util.run([self.javabin, "-cp", self.classes,
                                      "com.android.server.gammaos.NanoAppSuspendPolicyAudioCheck"])).stdout
        self.assertIn("NanoAppSuspendPolicyAudioCheck: all passed\n", out)


class Wiring(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)

    def test_the_policy_has_no_android_types(self):
        """The host tests compile it with a plain JDK: no android.* or com.android.* imports."""
        text = arrangement.new_file(self.patch, POLICY)
        self.assertIsNotNone(text)
        self.assertNotRegex(text, r"(?m)^import (android|com\.android)\.")

    def test_nano_and_the_service_name_the_same_system_packages(self):
        """A package only the service refuses would get a Close App row that does nothing, over a game
        that is not paused; one only Nano knows would still be frozen for another caller."""
        policy = arrangement.new_file(self.patch, POLICY)
        never = re.search(r"NEVER = Set\.of\(([^)]*)\);", policy).group(1)
        focus = arrangement.nano_file(NANO + "/NanoFocus.h")
        self.assertIsNotNone(focus)
        system = re.search(r"kSystem\[\] = \{([^}]*)\};", focus).group(1)
        names = re.findall(r'"([^"]+)"', never)
        self.assertIn("com.gammaos.shadercontrol", names)
        self.assertEqual(sorted(names), sorted(re.findall(r'"([^"]+)"', system)))

    def test_the_package_that_serves_storage_is_refused_but_keeps_focus(self):
        """MediaProvider (the photo picker's package): frozen, every app's file access hangs; force-stopped, files
        being written are cut off. A set of its own, as appHasFocus reads NEVER and the function button must
        open the Quick Menu over the picker. From the source, so it runs without a JDK."""
        text = arrangement.new_file(self.patch, POLICY)
        names = re.findall(r'"([^"]+)"', arrangement.block(text, "Set<String> SERVES_STORAGE = Set.of(", ");"))
        self.assertEqual(sorted(names), ["com.android.providers.media.module",
                                         "com.google.android.providers.media.module"])
        self.assertNotIn("providers.media", arrangement.block(text, "Set<String> NEVER = Set.of(", ");"))
        refusal = arrangement.block(text, "    public static String refusalReason(", "\n    }\n")
        self.assertIn("if (SERVES_STORAGE.contains(pkg)) return ", refusal)
        focus = arrangement.block(text, "    public static boolean appHasFocus(", "\n    }\n")
        self.assertIn("!NEVER.contains(topPkg)", focus)
        self.assertNotIn("SERVES_STORAGE", focus)

    def test_a_refused_package_is_neither_paused_nor_stopped(self):
        """The refusal comes before anything is done to the app: before suspend touches its players or freezes
        it, and before terminate's force-stop."""
        text = arrangement.new_file(self.patch, SERVICE)
        suspend = arrangement.block(text, "    private int suspend(IBinder token,", "\n    }\n")
        asked = suspend.index("NanoAppSuspendPolicy.refusalReason(pkg, uid, false, ime) != null")
        self.assertLess(asked, suspend.index("return NanoAppSuspendPolicy.REFUSED;"))
        self.assertLess(suspend.index("return NanoAppSuspendPolicy.REFUSED;"), suspend.index("audio.thimsyPausePlayers(uid)"))
        self.assertNotIn("thimsySuspendLSP", suspend[:asked])
        close = arrangement.block(text, "    private int terminate(String pkg,", "\n    }\n")
        refused = close.index("return NanoAppSuspendPolicy.REFUSED;")
        self.assertLess(close.index("NanoAppSuspendPolicy.refusalReason(pkg, uid, false, false) != null"), refused)
        self.assertLess(refused, close.index("resumeToClose(pkg)"))
        self.assertLess(refused, close.index("mAm.forceStopPackage(pkg, userId);"))
        self.assertEqual(text.count("forceStopPackage(pkg"), 1)

    def test_the_freeze_is_the_cached_app_freezers(self):
        """Binder first (calls into the app fail fast: the SIGSTOP deadlock), then the cgroup; sticky, so
        OomAdjuster leaves a TOP app frozen; the thaw is binder then cgroup and never kills (D6)."""
        text = added(self.patch, OPTIMIZER)
        suspend = text[text.index("int thimsySuspendLSP"):text.index("boolean thimsyResumeLSP")]
        self.assertIn("opt.setFreezeSticky(true);", suspend)
        self.assertLess(suspend.index("freezeBinder(pid, true"), suspend.index("Process.setProcessFrozen(pid, app.uid, true)"))
        resume = text[text.index("boolean thimsyResumeLSP"):]
        self.assertLess(resume.index("freezeBinder(pid, false"), resume.index("Process.setProcessFrozen(pid, app.uid, false)"))
        self.assertNotIn("killLocked", resume)
        self.assertIn("setFreezeSticky(false)", resume)

    def test_the_freezers_binder_error_kill_spares_a_suspended_app(self):
        """Android 14's binder-error check kills every frozen process that got a sync call (killProcess). A
        process Nano suspended is skipped there, as thimsyResumeLSP resumes it (D6): killing hakuX's core behind
        the Quick Menu restarted its game (owner, test 54)."""
        text = added(self.patch, OPTIMIZER)
        self.assertIn("if (proc.mOptRecord.isFreezeSticky()) {", text)
        self.assertIn("is suspended for Nano: not killed (", text)
        src = os.path.join(util.AOSP, OPTIMIZER)
        if not os.path.isfile(src):
            return
        src = util.slurp(src, text=True)
        kill = src[src.index("public void killProcess(int pid"):src.index("public void binderError(")]
        guard = kill.index("if (proc.mOptRecord.isFreezeSticky()) {")
        self.assertLess(guard, kill.index("proc.killLocked("))
        self.assertIn("return;", kill[guard:kill.index("proc.killLocked(")])

    def test_the_service_is_registered_in_nano_mode_only(self):
        text = added(self.patch, SYSSERVER)
        i = text.index("ThimsyAppControlService.SERVICE")
        # Inside the minimalBoot block that starts ThimsyPromptService.
        start = text.rfind("if (minimalBoot)", 0, i)
        self.assertNotEqual(start, -1)
        self.assertIn("ThimsyPromptService.start", text[start:i])

    def test_a_suspended_apps_anrs_are_dropped(self):
        text = added(self.patch, ANR)
        self.assertIn("ThimsyAppControlService.isSuspendedPid(mApp.getPid())", text)

    def test_the_service_checks_its_callers_and_closes_by_force_stop(self):
        text = arrangement.new_file(self.patch, SERVICE)
        self.assertIsNotNone(text)
        self.assertIn("NanoAppSuspendPolicy.callerAllowed(callingUid)", text)
        self.assertIn("data.enforceInterface(DESCRIPTOR)", text)
        self.assertIn("mAm.forceStopPackage(pkg, userId)", text)
        self.assertIn("thimsyClearStickyLSP", text)   # a sticky freeze would block the kill's cleanup
        self.assertIn("linkToDeath", text)

    def test_clients_speak_the_services_protocol(self):
        """Nano's client and nano-rescue use the service's name, descriptor and transaction codes."""
        service = arrangement.new_file(self.patch, SERVICE)
        desc = re.search(r'DESCRIPTOR = "([^"]+)"', service).group(1)
        name = re.search(r'SERVICE = "([^"]+)"', service).group(1)
        codes = {m.group(1): int(m.group(2) or 0) for m in re.finditer(
            r"public static final int (SUSPEND|RESUME|TERMINATE|STATE|PING) = IBinder\.FIRST_CALL_TRANSACTION(?: \+ (\d))?;",
            service)}
        self.assertEqual(sorted(codes), ["PING", "RESUME", "STATE", "SUSPEND", "TERMINATE"])
        header = arrangement.new_file(self.patch, NANO + "/NanoAppSuspendClient.h")
        self.assertIsNotNone(header)
        self.assertIn(f'"{desc}"', header)
        self.assertIn(f'"{name}"', header)
        for code, off in codes.items():
            self.assertRegex(header, r"k" + code.capitalize() + r"\s*=\s*android::IBinder::FIRST_CALL_TRANSACTION"
                             + (r"\s*\+\s*" + str(off) if off else r"\s*;"))
        rescue = arrangement.new_file(self.patch, RESCUE)
        self.assertIsNotNone(rescue)
        self.assertIn("NanoAppSuspendClient.h", rescue)
        # The status codes match, the new one included.
        policy = arrangement.new_file(self.patch, POLICY)
        # NanoOverlayPause.h's own copy decides what an answer means (sentOutcome); only an image build
        # holds it to the client's.
        shared = arrangement.nano_file(NANO + "/NanoOverlayPause.h")
        self.assertIsNotNone(shared)
        shared = shared[shared.index("namespace status {"):shared.index("}  // namespace status")]
        for name in ("OK", "PARTIAL", "UNSUPPORTED", "REFUSED", "NOT_RUNNING", "DENIED", "SUPERSEDED", "NOT_FROZEN"):
            value = re.search(r"public static final int " + name + r" = (\d+);", policy).group(1)
            const = "k" + "".join(w.capitalize() for w in name.split("_"))
            self.assertRegex(header, r"constexpr int " + const + r" = " + value + ";")
            self.assertRegex(shared, r"constexpr int " + const + r" = " + value + ";")

    def test_requests_carry_when_they_were_made(self):
        """A call the client stopped waiting for still runs: suspend, resume and close carry the client's
        CLOCK_BOOTTIME (SystemClock.elapsedRealtimeNanos on the service's side), and the service carries
        out only the latest for a package, under mAm, so a late suspend never freezes the app after its
        resume."""
        client = arrangement.new_file(self.patch, CLIENT)
        self.assertIn("clock_gettime(CLOCK_BOOTTIME", client)
        self.assertIn("data.writeInt64(requestNs)", client)
        service = arrangement.new_file(self.patch, SERVICE)
        self.assertIn("data.readLong()", service)
        self.assertIn("SystemClock.elapsedRealtimeNanos()", service)
        # suspend() pauses the app's audio outside mAm, then suspendFreeze() decides and freezes under it.
        for method in ("private int suspendFreeze(", "private int resumeInternal(String pkg, long requestNs)"):
            body = service[service.index(method):]
            body = body[:body.index("\n    private ", 1)] if "\n    private " in body[1:] else body
            sync = body.index("synchronized (mAm)")
            self.assertLess(sync, body.index("sOrdering.admitSuspend(" if "suspendFreeze" in method else "sOrdering.admit("),
                            method)
            self.assertIn("NanoAppSuspendPolicy.SUPERSEDED", body, method)
        term = service[service.index("private int terminate("):]
        self.assertLess(term.index("synchronized (mAm)"), term.index("sOrdering.closed("))

    def test_a_resumed_apps_audio_is_started_and_checked(self):
        """sndresume52-1: the players a suspend paused are started after the thaw and checked 300 ms and
        1 s later; a suspend soon after a resume pauses a player whose start is not reported yet; the
        check stops when the package is suspended again."""
        monitor = added(self.patch, MONITOR)
        pause = monitor[monitor.index("int[] thimsyPausePlayers("):monitor.index("private void thimsyAwaitPaused(")]
        self.assertIn("mThimsyStarted.playing(", pause)
        start = monitor[monitor.index("void thimsyStartPlayers("):monitor.index("boolean thimsyRecheckPlayers(")]
        # Noted before the start is sent, so a STARTED report that comes back at once is not wiped.
        self.assertLess(start.index("mThimsyStarted.started("), start.index("apc.getPlayerProxy().start();"))
        recheck = monitor[monitor.index("boolean thimsyRecheckPlayers("):]
        # review52 round 2: a player that reported STARTED after Nano's start and then paused itself is
        # not started again (StartedPlayers.reached, from playerEvent).
        self.assertIn("mThimsyStarted.startAgain(piid, apc.getPlayerState())", recheck)
        self.assertLess(recheck.index("mThimsyStarted.started("), recheck.index("apc.getPlayerProxy().start();"))
        self.assertIn("if (event == AudioPlaybackConfiguration.PLAYER_STATE_STARTED) {\n"
                      "                    mThimsyStarted.reached(piid);", monitor)
        self.assertIn("mThimsyStarted.released(piid)", monitor)
        self.assertIn("thimsyRecheckPlayers", added(self.patch, AUDIOSERVICE))
        self.assertIn("thimsyRecheckPlayers", added(self.patch, INTERNAL))
        service = arrangement.new_file(self.patch, SERVICE)
        # Both places that start players (the resume, and a suspend that froze nothing) go through it.
        self.assertEqual(service.count("audio.thimsyStartPlayers("), 1)
        self.assertEqual(service.count("startPlayers(pkg, uid, players, "), 2)
        # review53: every hand-over of held players is one step under sAudioLock, and a suspend in
        # flight (from its pause to its end) keeps a resume or an older suspend from starting them.
        for sig, start in (("private int suspend(", "startPlayers(pkg, uid, players, -1);"),
                           ("private int resumeInternal(String pkg, long requestNs)",
                            "startPlayers(pkg, uid, players, suspendedMs);")):
            body = service[service.index(sig):]
            at = body.index(start)
            lock = body.rindex("synchronized (sAudioLock) {", 0, at)
            self.assertLess(body.index("newestInFlight(pkg)", lock), at, sig)
        susp = service[service.index("private int suspend("):service.index("private int suspendFreeze(")]
        self.assertLess(susp.index("audio.thimsyPausePlayers(uid)"), susp.index("sSuspendsInFlight.computeIfAbsent(pkg"))
        self.assertLess(susp.index("} finally {"), susp.index("inFlightDone(pkg, whenNs);"))
        body = service[service.index("private void recheckPlayers("):service.index("private int terminate(")]
        self.assertIn("RECHECK_DELAYS_MS", body)
        # A suspend counts up before it pauses a player, and a check of an earlier resume is dropped by
        # that (the registry flag is set only after the pause and the freeze).
        self.assertIn("sChecks.due(pkg, count, sRegistry.isSuspended(pkg), sPaused.holds(pkg))", body)
        susp = service[service.index("private int suspend("):service.index("private int suspendFreeze(")]
        self.assertLess(susp.index("sChecks.suspending(pkg)"), susp.index("audio.thimsyPausePlayers(uid)"))
        # The check through its start and the suspend's count through its pause take one lock: a check's
        # start never lands between a suspend's count and its pause (it would play on in the frozen app).
        self.assertIn("private static final Object sAudioLock = new Object();", service)
        self.assertLess(susp.index("synchronized (sAudioLock) {"), susp.index("sChecks.suspending(pkg)"))
        self.assertLess(susp.index("audio.thimsyPausePlayers(uid)"), susp.index("suspendFreeze("))
        start = susp.index("synchronized (sAudioLock) {")
        held = susp[start:susp.index("\n        }\n", start)]   # the block itself: not the freeze
        self.assertIn("sChecks.suspending(pkg);", held)
        self.assertIn("audio.thimsyPausePlayers(uid)", held)
        self.assertNotIn("suspendFreeze(", held)
        self.assertLess(body.index("synchronized (sAudioLock) {"), body.index("sChecks.due("))
        self.assertLess(body.index("sChecks.due("), body.index("done = audio.thimsyRecheckPlayers(uid, players);"))
        self.assertIn("BackgroundThread.getHandler()", body)

    def test_a_busy_binder_is_tried_again_outside_the_locks(self):
        """pause53 (Dolphin ran on under the Quick Menu, build 52 08:39): one binder freeze of at most 20 ms per
        process under mAm, answered FROZEN, BUSY or FAILED; the service tries busy ones again in rounds with
        the locks let go between them (the sleep outside synchronized (mAm)), each round admitting the
        suspend again and checking its caller; the audio is paused once and started again only when
        nothing is frozen in the end; NOT_FROZEN when nothing could be."""
        opt = added(self.patch, OPTIMIZER)
        lsp = opt[opt.index("int thimsySuspendLSP"):opt.index("boolean thimsyResumeLSP")]
        self.assertEqual(lsp.count("freezeBinder(pid, true, THIMSY_FREEZE_BINDER_TIMEOUT_MS)"), 1)
        self.assertIn("THIMSY_FREEZE_BINDER_TIMEOUT_MS = 20;", opt)
        self.assertIn("return com.android.server.gammaos.NanoAppSuspendPolicy.FREEZE_BUSY;", lsp)
        self.assertNotIn("return true", lsp)
        self.assertNotIn("return false", lsp)
        service = arrangement.new_file(self.patch, SERVICE)
        freeze = service[service.index("private int suspendFreeze("):service.index("private void resumeFrozenLocked(")]
        loop = freeze[freeze.index("for (int round = 0; ; round++)"):]
        sleep = loop.index("SystemClock.sleep(NanoAppSuspendPolicy.FREEZE_ROUND_GAP_MS)")
        self.assertLess(sleep, loop.index("synchronized (mAm)"))
        self.assertLess(loop.index("synchronized (mAm)"), loop.index("sOrdering.admitSuspend("))
        self.assertLess(sleep, loop.index("token.isBinderAlive()"))
        self.assertIn("NanoAppSuspendPolicy.suspendRound(frozen, busy, total, round,", loop)
        self.assertIn("if (outcome == NanoAppSuspendPolicy.NOT_FROZEN) return outcome;", loop)
        self.assertIn('"suspend " + pkg + ": busy, try "', loop)
        susp = service[service.index("private int suspend("):service.index("private int suspendFreeze(")]
        self.assertEqual(susp.count("audio.thimsyPausePlayers(uid)"), 1)
        self.assertEqual(susp.count("suspendFreeze("), 1)
        self.assertIn("!NanoAppSuspendPolicy.keepPlayersPaused(status) || !sRegistry.isSuspended(pkg)", susp)
        self.assertIn("} finally {", susp)

    def test_audio_diagnostics_log_states_and_suspend_length(self):
        """pause53 (PPSSPP's sound after the Button Map): the start and each check log every player's state,
        and the service logs how long the app was suspended; only at a resume, never per frame."""
        monitor = added(self.patch, MONITOR)
        start = monitor[monitor.index("void thimsyStartPlayers("):monitor.index("boolean thimsyRecheckPlayers(")]
        self.assertIn('"Thimsy: starting uid:"', start)
        recheck = monitor[monitor.index("boolean thimsyRecheckPlayers("):]
        self.assertIn('"Thimsy: check uid:"', recheck)
        self.assertIn("mThimsyStarted.hasReached(piid)", recheck)
        service = arrangement.new_file(self.patch, SERVICE)
        self.assertIn("sSuspendedAtMs.putIfAbsent(pkg, SystemClock.uptimeMillis());", service)
        self.assertIn("final Long at = sSuspendedAtMs.remove(pkg);", service)
        self.assertIn('", suspended " + suspendedMs + " ms', service)

    def test_selinux_type_and_context(self):
        self.assertIn("type thimsy_app_control_service, system_server_service, service_manager_type;",
                      added(self.patch, SEPOLICY + "service.te"))
        ctx = added(self.patch, SEPOLICY + "service_contexts")
        self.assertRegex(ctx, r"(?m)^thimsy_app_control\s+u:object_r:thimsy_app_control_service:s0$")
        # Before the catch-all.
        sec = section(self.patch, SEPOLICY + "service_contexts")
        self.assertLess(sec.index("thimsy_app_control "), sec.index("u:object_r:default_android_service:s0"))
        self.assertIn("allow bootanim thimsy_app_control_service:service_manager find;",
                      added(self.patch, SEPOLICY + "bootanim.te"))
