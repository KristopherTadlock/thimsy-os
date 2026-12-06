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
            expect(NanoAppSuspendPolicy.refusalReason("com.gammaos.drasticsf", 10050, false, false) == null,
                    "Thimsy's own app packages are apps");
        });
        run("never_suspended", () -> {
            for (String p : new String[] {"android", "com.android.systemui", "com.android.launcher3",
                    "com.gammaos.shadercontrol"}) {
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
        run("a_close_always_goes_ahead_and_supersedes_older_requests", () -> {
            final NanoAppSuspendPolicy.Ordering o = new NanoAppSuspendPolicy.Ordering();
            expect(o.admit("com.retroarch.aarch64", 500, 1000), "a suspend");
            o.closed("com.retroarch.aarch64", 400, 1001);   // an older close still kills
            expect(!o.admit("com.retroarch.aarch64", 450, 1002), "older than the latest still loses");
            o.closed("com.retroarch.aarch64", 600, 1003);
            expect(!o.admit("com.retroarch.aarch64", 550, 1004), "a suspend made before the close");
            expect(o.admit("com.retroarch.aarch64", 700, 1005), "the next start's suspend");
        });
        if (sFails.isEmpty()) System.out.println("ALL PASSED");
    }
}
