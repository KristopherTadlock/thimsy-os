package com.android.server.gammaos;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Host checks of NanoAppSuspendPolicy for tests/unit/test_nano_app_control.py: what Nano's overlay
 * may suspend (PLAN.md D7), who may ask, the sync-while-frozen rule (D6), and who suspended what
 * (resumed when the caller dies). Prints "PASS name" or "FAIL name: why" per check, then
 * "ALL PASSED" when none failed.
 */
public final class AppControlCheck {
    private static final List<String> sFails = new ArrayList<>();
    private static String sCheck;

    private static void expect(boolean ok, String what) {
        if (!ok) sFails.add(sCheck + ": " + what);
    }

    private static void run(String name, Runnable r) {
        sCheck = name;
        final int before = sFails.size();
        try {
            r.run();
        } catch (RuntimeException e) {
            sFails.add(name + ": " + e);
        }
        System.out.println(sFails.size() == before ? "PASS " + name : "FAIL " + sFails.get(before));
    }

    public static void main(String[] args) {
        run("apps_may_be_suspended", () -> {
            expect(NanoAppSuspendPolicy.refusalReason("com.retroarch.aarch64", 10123, false, false) == null, "RetroArch");
            expect(NanoAppSuspendPolicy.refusalReason("com.brave.browser", 10200, false, false) == null, "Brave");
            expect(NanoAppSuspendPolicy.refusalReason("com.example.gamehost", 10050, false, false) == null,
                    "an ordinary app package is an app");
        });
        run("never_suspended", () -> {
            for (String p : new String[] {"android", "com.android.systemui", "com.android.launcher3",
                    "com.gammaos.shadercontrol"}) {
                expect(NanoAppSuspendPolicy.refusalReason(p, 10100, false, false) != null, p);
            }
            // MediaProvider: its process serves /storage to every app (the photo picker is only one screen of it).
            for (String p : new String[] {"com.android.providers.media.module",
                    "com.google.android.providers.media.module"}) {
                expect(NanoAppSuspendPolicy.refusalReason(p, 10100, false, false) != null, p);
            }
            expect(NanoAppSuspendPolicy.refusalReason("com.android.phone", 1001, false, false) != null, "system uid");
            expect(NanoAppSuspendPolicy.refusalReason("com.example.app", 10100, true, false) != null, "persistent");
            expect(NanoAppSuspendPolicy.refusalReason("com.example.ime", 10100, false, true) != null, "the keyboard");
            expect(NanoAppSuspendPolicy.refusalReason("", 10100, false, false) != null, "empty");
            expect(NanoAppSuspendPolicy.refusalReason(null, 10100, false, false) != null, "null");
            expect(NanoAppSuspendPolicy.refusalReason("nodots", 10100, false, false) != null, "no dot");
        });
        run("only_root_may_ask", () -> {
            expect(NanoAppSuspendPolicy.callerAllowed(0), "root");
            for (int uid : new int[] {1000, 2000, 10100, 99999}) {
                expect(!NanoAppSuspendPolicy.callerAllowed(uid), "uid " + uid);
            }
        });
        run("sync_while_frozen_resumes_never_kills", () -> {
            for (int info = 0; info < 8; info++) {
                expect(!NanoAppSuspendPolicy.killAfterResume(info), "info " + info);
            }
            expect(NanoAppSuspendPolicy.syncReceivedWhileFrozen(1), "bit 0 is a sync call");
            expect(NanoAppSuspendPolicy.syncReceivedWhileFrozen(5), "with others");
            expect(!NanoAppSuspendPolicy.syncReceivedWhileFrozen(2), "an async call only");
            expect(!NanoAppSuspendPolicy.syncReceivedWhileFrozen(0), "none");
        });
        run("status_codes_distinct", () -> {
            final int[] codes = {NanoAppSuspendPolicy.OK, NanoAppSuspendPolicy.PARTIAL, NanoAppSuspendPolicy.UNSUPPORTED,
                    NanoAppSuspendPolicy.REFUSED, NanoAppSuspendPolicy.NOT_RUNNING, NanoAppSuspendPolicy.DENIED,
                    NanoAppSuspendPolicy.SUPERSEDED};
            final long distinct = Arrays.stream(codes).distinct().count();
            expect(distinct == codes.length, "distinct");
            expect(NanoAppSuspendPolicy.OK == 0, "OK is 0 (Nano's client checks for 0)");
        });
        run("caller_death_resumes_what_it_suspended", () -> {
            final NanoAppSuspendPolicy.Registry r = new NanoAppSuspendPolicy.Registry();
            r.suspended(1, "com.retroarch.aarch64", Arrays.asList(500, 501));
            r.suspended(2, "com.brave.browser", Arrays.asList(600));
            expect(r.isSuspended("com.retroarch.aarch64"), "suspended");
            expect(r.isSuspendedPid(501), "its helper process too");
            expect(!r.isSuspendedPid(502), "another pid");
            expect(!r.isSuspendedPid(0), "pid 0");
            final List<String> resume = r.died(1);
            expect(resume.equals(Arrays.asList("com.retroarch.aarch64")), "resumes RetroArch: " + resume);
            expect(!r.isSuspended("com.retroarch.aarch64"), "forgotten");
            expect(!r.isSuspendedPid(500), "pids forgotten");
            expect(r.isSuspended("com.brave.browser"), "the other caller's app stays");
            expect(r.died(1).isEmpty(), "a second death resumes nothing");
            expect(r.died(42).isEmpty(), "an unknown token");
        });
        run("a_resume_ends_it_for_everyone", () -> {
            // The overlay and nano-rescue both froze the same app; one thaw counts.
            final NanoAppSuspendPolicy.Registry r = new NanoAppSuspendPolicy.Registry();
            r.suspended(1, "com.retroarch.aarch64", Arrays.asList(500));
            r.suspended(2, "com.retroarch.aarch64", Arrays.asList(500));
            r.ended("com.retroarch.aarch64");
            expect(!r.isSuspended("com.retroarch.aarch64"), "ended");
            expect(r.died(1).isEmpty(), "nothing left to resume for 1");
            expect(r.died(2).isEmpty(), "nothing left to resume for 2");
            expect(r.suspendedPackages().isEmpty(), "empty");
        });
        run("terminate_ends_it_too", () -> {
            final NanoAppSuspendPolicy.Registry r = new NanoAppSuspendPolicy.Registry();
            r.suspended(7, "com.brave.browser", Arrays.asList(600));
            r.ended("com.brave.browser");   // what the service does on TERMINATE
            expect(r.died(7).isEmpty(), "a killed app is not resumed when the caller dies later");
        });
        run("app_has_focus", () -> {
            // PhoneWindowManager's Quick Menu summon over an app (PLAN.md section 2.0, D13).
            expect(NanoAppSuspendPolicy.appHasFocus(true, null, false, false), "an app Nano launched");
            expect(NanoAppSuspendPolicy.appHasFocus(false, "com.brave.browser", true, false),
                    "an app opened outside Nano, the overlay waiting behind it");
            expect(!NanoAppSuspendPolicy.appHasFocus(false, "com.brave.browser", false, false),
                    "no overlay running: Nano's home has the screen");
            expect(!NanoAppSuspendPolicy.appHasFocus(false, "com.brave.browser", true, true),
                    "the cold-boot home is in front");
            for (String p : new String[] {"android", "com.android.systemui", "com.android.launcher3",
                    "com.gammaos.shadercontrol", "", "nodots"}) {
                expect(!NanoAppSuspendPolicy.appHasFocus(false, p, true, false), "not an app: " + p);
            }
            expect(!NanoAppSuspendPolicy.appHasFocus(false, null, true, false), "nothing on top");
            // Never suspended or closed, but on the screen: the function button opens the Quick Menu over it.
            for (String p : new String[] {"com.android.providers.media.module",
                    "com.google.android.providers.media.module"}) {
                expect(NanoAppSuspendPolicy.appHasFocus(false, p, true, false), "the photo picker: " + p);
            }
        });
        run("a_late_suspend_never_refreezes_after_its_resume", () -> {
            // The overlay's suspend (made at 100) timed out in the client and the menu was dismissed:
            // its resume (made at 200) reaches the service first, then the suspend finally does.
            final NanoAppSuspendPolicy.Ordering o = new NanoAppSuspendPolicy.Ordering();
            expect(o.admit("com.retroarch.aarch64", 200, 1000), "the resume");
            expect(!o.admit("com.retroarch.aarch64", 100, 1001), "the late suspend is superseded");
            // In order, both go ahead.
            expect(o.admit("com.brave.browser", 100, 1000), "a suspend");
            expect(o.admit("com.brave.browser", 200, 1001), "then its resume");
            // Another package's requests are its own.
            expect(o.admit("com.example.app", 50, 1002), "another package");
        });
        run("an_old_resume_never_thaws_a_newer_suspend", () -> {
            // nano-rescue thawed directly at 300 and keeps sending that resume until system_server
            // answers; meanwhile the overlay froze the app again at 400 (a new Quick Menu).
            final NanoAppSuspendPolicy.Ordering o = new NanoAppSuspendPolicy.Ordering();
            expect(o.admit("com.retroarch.aarch64", 400, 1000), "the newer suspend");
            expect(!o.admit("com.retroarch.aarch64", 300, 1001), "the older resume leaves it frozen");
            // A request with no time is taken as made now.
            expect(o.admit("com.retroarch.aarch64", 0, 1002), "no time: now");
            expect(!o.admit("com.retroarch.aarch64", 500, 1003), "older than that now");
        });
        run("a_superseded_suspend_leaves_its_players_to_a_newer_suspend", () -> {
            // review53: suspend S1 (100) paused the players and lost to suspend S2 (200), which may still
            // be freezing in rounds: S1's players go with S2 (its resume starts them), not started now.
            final NanoAppSuspendPolicy.Ordering o = new NanoAppSuspendPolicy.Ordering();
            expect(o.admitSuspend("com.retroarch.aarch64", 200, 1000), "the newer suspend");
            expect(!o.admitSuspend("com.retroarch.aarch64", 100, 1001), "the older suspend loses");
            expect(o.newerSuspendNs("com.retroarch.aarch64", 100) == 200, "a newer suspend won");
            expect(o.newerSuspendNs("com.retroarch.aarch64", 200) == -1, "a suspend is not newer than itself");
            // Lost to a resume (or a close): nothing newer to keep them for, they play on.
            expect(o.admit("com.retroarch.aarch64", 300, 1002), "a resume");
            expect(o.newerSuspendNs("com.retroarch.aarch64", 100) == -1, "the latest is a resume");
            expect(o.admitSuspend("com.retroarch.aarch64", 400, 1003), "a suspend again");
            o.closed("com.retroarch.aarch64", 500, 1004);
            expect(o.newerSuspendNs("com.retroarch.aarch64", 100) == -1, "the latest is a close");
            // PausedPlayers: moved to the newer suspend's time, a resume after it takes them.
            final NanoAppSuspendPolicy.PausedPlayers p = new NanoAppSuspendPolicy.PausedPlayers();
            p.paused("com.retroarch.aarch64", 100, new int[] {7});
            p.paused("com.retroarch.aarch64", 200, p.takeUpTo("com.retroarch.aarch64", 100));
            expect(p.takeUpTo("com.retroarch.aarch64", 150).length == 0, "an older resume leaves them");
            expect(p.takeUpTo("com.retroarch.aarch64", 250).length == 1, "the newer suspend's resume starts them");
        });
        run("a_close_always_goes_ahead_and_supersedes_older_requests", () -> {
            final NanoAppSuspendPolicy.Ordering o = new NanoAppSuspendPolicy.Ordering();
            expect(o.admit("com.retroarch.aarch64", 500, 1000), "a suspend");
            o.closed("com.retroarch.aarch64", 400, 1001);   // an older close still kills
            expect(!o.admit("com.retroarch.aarch64", 450, 1002), "older than the latest still loses");
            o.closed("com.retroarch.aarch64", 600, 1003);
            expect(!o.admit("com.retroarch.aarch64", 550, 1004), "a suspend made before the close");
            expect(o.admit("com.retroarch.aarch64", 700, 1005), "the next start's suspend");
        });
        run("a_start_not_reported_yet_still_counts_as_playing", () -> {
            // The Quick Menu closed (start sent at 1000 ms) and opened again 200 ms later: the app has
            // not reported the start, AudioService still has the player "paused". The suspend must
            // pause it, or the app is frozen with the start handled and the track running.
            final NanoAppSuspendPolicy.StartedPlayers s = new NanoAppSuspendPolicy.StartedPlayers();
            expect(!s.playing(7, NanoAppSuspendPolicy.PLAYER_PAUSED, 1200), "paused and never started by Nano");
            s.started(new int[] {7}, 1000);
            expect(s.playing(7, NanoAppSuspendPolicy.PLAYER_PAUSED, 1200), "paused, start sent 200 ms ago");
            expect(s.playing(7, NanoAppSuspendPolicy.PLAYER_STARTED, 1200), "reported playing");
            expect(!s.playing(8, NanoAppSuspendPolicy.PLAYER_PAUSED, 1200), "another player");
            expect(!s.playing(7, 4, 1200), "stopped by the app: left stopped");
            expect(!s.playing(7, NanoAppSuspendPolicy.PLAYER_PAUSED, 1000 + 1501),
                    "an old start no longer counts: the app paused it itself");
            expect(!s.startPending(7, 1000 + 1502), "forgotten once old");
            s.started(new int[] {9}, 5000);
            s.released(9);
            expect(!s.playing(9, NanoAppSuspendPolicy.PLAYER_PAUSED, 5100), "a released player");
            s.started(null, 5000);
        });
        run("a_player_still_paused_after_its_resume_is_started_again", () -> {
            expect(NanoAppSuspendPolicy.startAgain(NanoAppSuspendPolicy.PLAYER_PAUSED), "still paused");
            expect(!NanoAppSuspendPolicy.startAgain(NanoAppSuspendPolicy.PLAYER_STARTED), "playing");
            expect(!NanoAppSuspendPolicy.startAgain(4), "stopped by the app");
            expect(!NanoAppSuspendPolicy.startAgain(0), "released");
            expect(!NanoAppSuspendPolicy.startAgain(1), "idle");
            expect(NanoAppSuspendPolicy.RECHECK_DELAYS_MS.length == 2
                    && NanoAppSuspendPolicy.RECHECK_DELAYS_MS[0] < NanoAppSuspendPolicy.RECHECK_DELAYS_MS[1],
                    "two checks, the second later");
        });
        run("a_player_that_played_and_then_paused_itself_is_left_paused", () -> {
            // review52 round 2: the app handled Nano's start (reported STARTED), then paused its own
            // player (it went to the background) within 1.5 s: neither the recheck nor the next suspend
            // treats it as a lost start.
            final NanoAppSuspendPolicy.StartedPlayers s = new NanoAppSuspendPolicy.StartedPlayers();
            s.started(new int[] {7}, 1000);
            expect(s.startAgain(7, NanoAppSuspendPolicy.PLAYER_PAUSED), "paused, no STARTED yet: the start was lost");
            s.reached(7);
            expect(!s.startAgain(7, NanoAppSuspendPolicy.PLAYER_PAUSED), "played, then paused itself");
            expect(!s.playing(7, NanoAppSuspendPolicy.PLAYER_PAUSED, 1200), "the next suspend leaves it paused");
            expect(s.playing(7, NanoAppSuspendPolicy.PLAYER_STARTED, 1200), "still playing: paused by a suspend");
            // The next start Nano sends clears it: a PAUSED after that is a lost start again.
            s.started(new int[] {7}, 2000);
            expect(s.startAgain(7, NanoAppSuspendPolicy.PLAYER_PAUSED), "a new start, not reached yet");
            expect(s.playing(7, NanoAppSuspendPolicy.PLAYER_PAUSED, 2200), "a new start, not reported yet");
            // A STARTED report for a player Nano never started is not kept.
            s.reached(8);
            s.started(new int[] {8}, 3000);
            expect(s.startAgain(8, NanoAppSuspendPolicy.PLAYER_PAUSED), "no report before the start");
            s.reached(9);
            expect(s.startAgain(9, NanoAppSuspendPolicy.PLAYER_PAUSED), "never started by Nano: not kept");
            // A released player forgets it.
            s.started(new int[] {10}, 4000);
            s.reached(10);
            s.released(10);
            s.started(new int[] {10}, 4100);
            expect(s.startAgain(10, NanoAppSuspendPolicy.PLAYER_PAUSED), "released: its report is forgotten");
        });
        run("a_check_of_an_earlier_resume_is_dropped_by_a_suspend_that_began_since", () -> {
            final NanoAppSuspendPolicy.ResumeChecks c = new NanoAppSuspendPolicy.ResumeChecks();
            final NanoAppSuspendPolicy.PausedPlayers held = new NanoAppSuspendPolicy.PausedPlayers();
            final int scheduled = c.current("p");
            expect(c.due("p", scheduled, false, held.holds("p")), "nothing since: the check runs");
            // The menu opens again: the count goes up before the pause, the registry flag is not set yet.
            c.suspending("p");
            expect(!c.due("p", scheduled, false, false), "a suspend began since: dropped");
            expect(c.due("p", c.current("p"), false, false), "a check of the new resume runs");
            expect(!c.due("p", c.current("p"), true, false), "suspended: dropped");
            held.paused("p", 1, new int[] {3});
            expect(!c.due("p", c.current("p"), false, held.holds("p")), "players held paused: dropped");
            held.take("p");
            expect(c.due("p", c.current("p"), false, held.holds("p")), "nothing held again");
            expect(c.due("q", c.current("q"), false, false), "another package");
        });
        run("a_suspend_that_froze_everything_is_ok", () -> {
            final int ok = NanoAppSuspendPolicy.suspendRound(1, 0, 1, 0, 0);
            expect(ok == NanoAppSuspendPolicy.OK, "one process, frozen at once: " + ok);
            expect(NanoAppSuspendPolicy.suspendRound(2, 0, 2, 3, 60) == NanoAppSuspendPolicy.OK,
                    "frozen in a later round");
            expect(NanoAppSuspendPolicy.suspendRound(1, 0, 1, 7, 500) == NanoAppSuspendPolicy.OK,
                    "frozen however late");
        });
        run("a_busy_binder_is_tried_again_while_time_is_left", () -> {
            // Dolphin, build 52: binder transactions in flight at the raise (EAGAIN).
            expect(NanoAppSuspendPolicy.suspendRound(0, 1, 1, 0, 20) == NanoAppSuspendPolicy.ROUND_AGAIN,
                    "the first round busy");
            expect(NanoAppSuspendPolicy.suspendRound(1, 1, 2, 2, 90) == NanoAppSuspendPolicy.ROUND_AGAIN,
                    "one of two frozen, the other busy");
            expect(NanoAppSuspendPolicy.suspendRound(0, 1, 1, 0, NanoAppSuspendPolicy.FREEZE_BUDGET_MS
                    - NanoAppSuspendPolicy.FREEZE_ROUND_GAP_MS) == NanoAppSuspendPolicy.ROUND_AGAIN,
                    "the last round that still fits the budget");
        });
        run("a_busy_binder_with_no_time_or_round_left_is_not_frozen", () -> {
            expect(NanoAppSuspendPolicy.suspendRound(0, 1, 1, 0, NanoAppSuspendPolicy.FREEZE_BUDGET_MS)
                    == NanoAppSuspendPolicy.NOT_FROZEN, "the budget spent");
            expect(NanoAppSuspendPolicy.suspendRound(0, 1, 1, NanoAppSuspendPolicy.FREEZE_ROUNDS - 1, 30)
                    == NanoAppSuspendPolicy.NOT_FROZEN, "the rounds spent");
            expect(NanoAppSuspendPolicy.FREEZE_ROUNDS >= 4 && NanoAppSuspendPolicy.FREEZE_BUDGET_MS <= 200,
                    "a few tries within about 150 ms");
            // Rounds are bounded however the clock runs: FREEZE_ROUNDS at most.
            int rounds = 0;
            while (NanoAppSuspendPolicy.suspendRound(0, 1, 1, rounds, 0) == NanoAppSuspendPolicy.ROUND_AGAIN) rounds++;
            expect(rounds + 1 == NanoAppSuspendPolicy.FREEZE_ROUNDS, "rounds " + (rounds + 1));
        });
        run("a_failed_freeze_is_not_tried_again", () -> {
            expect(NanoAppSuspendPolicy.suspendRound(0, 0, 1, 0, 0) == NanoAppSuspendPolicy.NOT_FROZEN,
                    "nothing frozen, nothing busy");
            expect(NanoAppSuspendPolicy.suspendRound(1, 0, 2, 0, 0) == NanoAppSuspendPolicy.PARTIAL,
                    "one of two frozen, the other failed");
            expect(NanoAppSuspendPolicy.suspendRound(1, 1, 2, NanoAppSuspendPolicy.FREEZE_ROUNDS - 1, 0)
                    == NanoAppSuspendPolicy.PARTIAL, "one frozen, the other still busy at the end");
        });
        run("not_frozen_is_its_own_status", () -> {
            final int[] all = {NanoAppSuspendPolicy.OK, NanoAppSuspendPolicy.PARTIAL, NanoAppSuspendPolicy.UNSUPPORTED,
                    NanoAppSuspendPolicy.REFUSED, NanoAppSuspendPolicy.NOT_RUNNING, NanoAppSuspendPolicy.DENIED,
                    NanoAppSuspendPolicy.SUPERSEDED, NanoAppSuspendPolicy.NOT_FROZEN};
            for (int i = 0; i < all.length; i++) {
                for (int j = i + 1; j < all.length; j++) expect(all[i] != all[j], all[i] + " twice");
                expect(all[i] != NanoAppSuspendPolicy.ROUND_AGAIN, "ROUND_AGAIN is never a reply");
            }
            expect(NanoAppSuspendPolicy.FREEZE_FROZEN != NanoAppSuspendPolicy.FREEZE_BUSY
                    && NanoAppSuspendPolicy.FREEZE_BUSY != NanoAppSuspendPolicy.FREEZE_FAILED
                    && NanoAppSuspendPolicy.FREEZE_FROZEN != NanoAppSuspendPolicy.FREEZE_FAILED, "freeze results");
        });
        run("players_stay_paused_only_while_something_is_frozen", () -> {
            expect(NanoAppSuspendPolicy.keepPlayersPaused(NanoAppSuspendPolicy.OK), "ok");
            expect(NanoAppSuspendPolicy.keepPlayersPaused(NanoAppSuspendPolicy.PARTIAL), "partial");
            for (int st : new int[] {NanoAppSuspendPolicy.NOT_FROZEN, NanoAppSuspendPolicy.SUPERSEDED,
                    NanoAppSuspendPolicy.REFUSED, NanoAppSuspendPolicy.NOT_RUNNING, NanoAppSuspendPolicy.UNSUPPORTED}) {
                expect(!NanoAppSuspendPolicy.keepPlayersPaused(st), "status " + st + ": started again");
            }
        });
        run("a_resume_between_rounds_supersedes_the_next_round", () -> {
            // A round admits the suspend again with the time it was made: the same time is admitted, a
            // resume made later and carried out between rounds wins (the next round is SUPERSEDED).
            final NanoAppSuspendPolicy.Ordering o = new NanoAppSuspendPolicy.Ordering();
            expect(o.admit("p", 100, 0), "round 1");
            expect(o.admit("p", 100, 0), "round 2, nothing since");
            expect(o.admit("p", 150, 0), "the resume made after it");
            expect(!o.admit("p", 100, 0), "round 3: superseded");
        });
        run("the_start_report_is_kept_for_the_logs", () -> {
            final NanoAppSuspendPolicy.StartedPlayers s = new NanoAppSuspendPolicy.StartedPlayers();
            expect(!s.hasReached(5), "nothing yet");
            s.started(new int[] {5}, 0);
            expect(!s.hasReached(5), "started, not reported");
            s.reached(5);
            expect(s.hasReached(5), "reported STARTED");
            s.started(new int[] {5}, 10);
            expect(!s.hasReached(5), "a new start clears it");
        });
        run("audioflinger_is_told_which_uid_is_frozen", () -> {
            // armsnd53: AudioFlinger keeps a frozen app's tracks (ThimsyFrozenUids.h parses these).
            expect("thimsy_frozen_uid=10090".equals(NanoAppSuspendPolicy.audioFlingerFrozenParameter(10090, true)),
                    "frozen");
            expect("thimsy_thawed_uid=10090".equals(NanoAppSuspendPolicy.audioFlingerFrozenParameter(10090, false)),
                    "thawed");
            expect("thimsy_thawed_uid=all".equals(NanoAppSuspendPolicy.AUDIOFLINGER_THAW_ALL), "thaw all");
        });
        run("a_late_thawed_never_follows_a_newer_suspends_frozen", () -> {
            // armsnd53 review: resume R thaws, a new suspend S2 begins (frozen) before R tells
            // AudioFlinger; R's thawed must not be sent.
            final NanoAppSuspendPolicy.AudioFlingerHold h = new NanoAppSuspendPolicy.AudioFlingerHold();
            expect(h.begin("g"), "S1 says frozen");
            expect(h.end("g", true), "S1 froze it: still frozen");
            // R: registry ended, thawed...
            expect(h.begin("g"), "S2 begins before R tells AudioFlinger");
            expect(h.frozen("g", false), "R stays quiet: S2 is under way");
            expect(h.end("g", true), "S2 froze it: frozen");
            // ...and the next resume, with nothing under way, says thawed.
            expect(!h.frozen("g", false), "the next resume says thawed");
        });
        run("a_superseded_older_suspend_never_says_thawed_under_a_newer_freeze", () -> {
            final NanoAppSuspendPolicy.AudioFlingerHold h = new NanoAppSuspendPolicy.AudioFlingerHold();
            expect(h.begin("g"), "older S1 begins");
            expect(h.begin("g"), "newer S2 begins");
            expect(h.end("g", true), "S2 froze it");
            expect(h.frozen("g", false), "S1 is still under way: counted, not just noted");
            expect(h.end("g", true), "S1 ends SUPERSEDED while S2 holds it frozen: frozen, not thawed");
            expect(!h.frozen("g", false), "resumed: thawed");
        });
        run("a_suspend_that_froze_nothing_says_thawed", () -> {
            final NanoAppSuspendPolicy.AudioFlingerHold h = new NanoAppSuspendPolicy.AudioFlingerHold();
            expect(h.begin("g"), "begins");
            expect(!h.end("g", false), "busy every round / refused: thawed");
            expect(h.begin("a") && !h.frozen("b", false), "another package is its own");
        });
        run("rapid_raises_end_thawed", () -> {
            final NanoAppSuspendPolicy.AudioFlingerHold h = new NanoAppSuspendPolicy.AudioFlingerHold();
            for (int i = 0; i < 50; i++) {
                expect(h.begin("g"), "begin " + i);
                expect(h.end("g", true), "frozen " + i);
                expect(!h.frozen("g", false), "resume " + i + " says thawed");
            }
        });
        if (sFails.isEmpty()) System.out.println("ALL PASSED");
    }
}
