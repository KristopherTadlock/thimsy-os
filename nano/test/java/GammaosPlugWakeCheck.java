/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package com.android.server.power;

/**
 * Wake on plug (GammaosPlugWake.java): a real plug-in or unplug wakes the screen as before, a
 * power source that keeps dropping out and coming back does not, and neither do flips with the
 * battery full (test/README.md has the command). Exits 1 on a failure.
 */
public final class GammaosPlugWakeCheck {
    private static final int IGNORE = GammaosPlugWake.IGNORE;
    private static final int ACTIVITY = GammaosPlugWake.ACTIVITY;
    private static final int WAKE = GammaosPlugWake.WAKE;
    private static final int LATER = GammaosPlugWake.WAKE_LATER;
    private static final long W = GammaosPlugWake.WINDOW_MS;
    private static final long U = GammaosPlugWake.UNPLUG_WAIT_MS;
    private static final int FULL = GammaosPlugWake.FULL_LEVEL;

    private static int sFailures;

    private static void check(String what, Object expected, Object actual) {
        if (!String.valueOf(expected).equals(String.valueOf(actual))) {
            System.out.println("FAIL " + what + ": expected " + expected + ", got " + actual);
            sFailures++;
        }
    }

    private static int plug(GammaosPlugWake p, long t, int level, boolean screenOn) {
        return p.onChange(t, false, true, level, screenOn);
    }

    private static int unplug(GammaosPlugWake p, long t, int level, boolean screenOn) {
        return p.onChange(t, true, false, level, screenOn);
    }

    private static int type(GammaosPlugWake p, long t, int level, boolean screenOn) {
        return p.onChange(t, true, true, level, screenOn);
    }

    public static void main(String[] args) {
        check("window", 20_000L, W);
        check("unplug wait", 10_000L, U);
        check("full level", 95, FULL);
        check("the wait ends before the window", true, U < W);

        // As before: the first plug-in since boot wakes, at any level, the screen on or off.
        check("first plug-in", WAKE, plug(new GammaosPlugWake(), 5_000, 50, false));
        check("first plug-in, full", WAKE, plug(new GammaosPlugWake(), 5_000, 100, false));
        check("first plug-in, at time 0", WAKE, plug(new GammaosPlugWake(), 0, 50, true));

        // A real unplug and plug-in: each wakes, as before.
        GammaosPlugWake p = new GammaosPlugWake();
        check("plug-in", WAKE, plug(p, 1_000, 50, false));
        check("unplug after an hour, screen on", WAKE, unplug(p, 3_600_000, 50, true));
        check("plug-in after a minute out", WAKE, plug(p, 3_660_000, 50, false));
        check("plug-in after exactly the window out", WAKE,
                plug(plugOut(3_000_000, 60), 3_000_000 + W, 60, false));

        // A power bank cutting out at full charge: one wake for the plug-in, none after.
        p = new GammaosPlugWake();
        long t = 10_000;
        check("power bank plugged in", WAKE, plug(p, t, 100, false));
        for (int i = 0; i < 20; i++) {
            t += 45_000;   // on long enough to be steady
            check("power bank cuts out " + i, ACTIVITY, unplug(p, t, 100, false));
            check("nothing waits after it " + i, false, p.waiting());
            t += 3_000;    // and back a few seconds later
            check("power bank back " + i, IGNORE, plug(p, t, 100, false));
        }

        // A power bank or dock that switches off at full charge for longer than the window: one wake
        // for the plug-in, none for its returns within FULL_REPLUG_MS (review round 2).
        check("full replug", 300_000L, GammaosPlugWake.FULL_REPLUG_MS);
        check("the full replug outlasts the window", true, W < GammaosPlugWake.FULL_REPLUG_MS);
        for (long off : new long[] {W, 60_000, GammaosPlugWake.FULL_REPLUG_MS - 1}) {
            p = new GammaosPlugWake();
            t = 10_000;
            check("long cuts: plugged in at 90 %", WAKE, plug(p, t, 90, false));
            for (int i = 0; i < 10; i++) {
                t += 600_000;   // charges to full, then switches off
                check("long cuts: off " + i, ACTIVITY, unplug(p, t, 100, false));
                t += off;
                check("long cuts: on after " + off + " ms, " + i, IGNORE, plug(p, t, 100, false));
            }
        }
        // Out FULL_REPLUG_MS or longer, an unplug below full, or below full now: a real plug-in.
        p = new GammaosPlugWake();
        plug(p, 0, 100, true);
        unplug(p, 600_000, 100, true);
        check("full, out the full replug time", WAKE,
                plug(p, 600_000 + GammaosPlugWake.FULL_REPLUG_MS, 100, false));
        p = new GammaosPlugWake();
        plug(p, 0, 90, true);
        unplug(p, 600_000, FULL - 1, true);
        check("unplugged below full", WAKE, plug(p, 660_000, FULL, false));
        p = new GammaosPlugWake();
        plug(p, 0, 100, true);
        unplug(p, 600_000, 100, true);
        check("below full at the plug-in", WAKE, plug(p, 660_000, FULL - 1, false));
        // No plug-in woke the screen since boot: the first one still does, full or not.
        p = new GammaosPlugWake();
        unplug(p, 600_000, 100, true);
        check("first plug-in after an unplug at full", WAKE, plug(p, 660_000, 100, false));
        check("dump says full", true, p.toString().contains("(full) plugWoke=660000"));

        // A source that drops out every few seconds: nothing after the first plug-in, at any level.
        for (int level : new int[] {5, 50, 94, 100}) {
            p = new GammaosPlugWake();
            t = 100_000;
            check("flapping plugged in, " + level + " %", WAKE, plug(p, t, level, true));
            for (int i = 0; i < 10; i++) {
                t += 4_000;
                check("flapping out " + i + ", " + level + " %", IGNORE, unplug(p, t, level, false));
                t += 2_000;
                check("flapping in " + i + ", " + level + " %", IGNORE, plug(p, t, level, false));
            }
        }

        // Nano's monitor try with a charger that does not negotiate: out 5 to 12 s, 4 s in.
        for (long cut : new long[] {5_000, 12_000}) {
            p = new GammaosPlugWake();
            check("charger plugged in", WAKE, plug(p, 0, 50, false));
            check("the try cuts it", IGNORE, unplug(p, 4_000, 50, false));
            check("back after " + cut + " ms", IGNORE, plug(p, 4_000 + cut, 50, false));
        }

        // AC and USB: a type change soon after the plug-in (detection) or with the battery full
        // does not wake; a steady one with the battery not full does, as before.
        p = new GammaosPlugWake();
        check("plug-in as USB", WAKE, plug(p, 0, 50, false));
        check("detected again as AC at once", IGNORE, type(p, 1_500, 50, false));
        check("AC to USB, steady, not full", WAKE, type(p, 600_000, 50, false));
        check("USB to AC, steady, full", ACTIVITY, type(p, 1_200_000, 100, false));
        check("and back at once, full", IGNORE, type(p, 1_202_000, 100, false));
        check("type flips at full, screen on", ACTIVITY, type(p, 1_300_000, FULL, true));
        check("just below full", WAKE, type(p, 1_400_000, FULL - 1, false));

        // An unplug with the screen off waits, and wakes only if the power is still out.
        p = new GammaosPlugWake();
        plug(p, 0, 50, false);
        check("unplug, screen off", LATER, unplug(p, 600_000, 50, false));
        check("waiting", true, p.waiting());
        check("still out after the wait: wake", true, p.takeLater(600_000 + U, false));
        check("only once", false, p.takeLater(600_000 + U, false));
        check("nothing waits after it", false, p.waiting());

        p = new GammaosPlugWake();
        plug(p, 0, 50, false);
        check("a blip out, screen off", LATER, unplug(p, 600_000, 50, false));
        check("back within the wait", IGNORE, plug(p, 603_000, 50, false));
        check("the blip does not wake", false, p.takeLater(600_000 + U, true));
        check("nor would a late check", false, p.takeLater(600_000 + U, false));

        p = new GammaosPlugWake();
        plug(p, 0, 50, false);
        unplug(p, 600_000, 50, false);
        check("power back on at the check", false, p.takeLater(600_000 + U, true));

        p = new GammaosPlugWake();
        plug(p, 0, 50, false);
        unplug(p, 600_000, 50, false);
        check("a check much too late (asleep between)", false,
                p.takeLater(600_000 + U + W + 1, false));
        p = new GammaosPlugWake();
        check("a check with no wait", false, p.takeLater(5_000, false));

        // Power tapped during the wait to look at the screen, and again to sleep: the unplug was
        // seen, and the check no longer lights the screen against the second tap.
        p = new GammaosPlugWake();
        plug(p, 0, 50, false);
        check("the screen on with nothing waiting", false, p.screenOn());
        unplug(p, 600_000, 50, false);
        check("the screen on during the wait", true, p.screenOn());
        check("nothing waits after it was seen", false, p.waiting());
        check("a seen unplug does not wake", false, p.takeLater(600_000 + U, false));
        check("the plug-in after it still wakes", WAKE, plug(p, 660_000, 50, false));
        check("and the next unplug waits again", LATER, unplug(p, 1_200_000, 50, false));
        check("and wakes", true, p.takeLater(1_200_000 + U, false));

        // With the screen on the unplug wakes at once (it is on: user activity), as before.
        p = new GammaosPlugWake();
        plug(p, 0, 50, true);
        check("unplug, screen on", WAKE, unplug(p, 600_000, 50, true));
        check("nothing waits", false, p.waiting());

        // An unplug soon after the plug-in is a flip: nothing, the screen on or off.
        p = new GammaosPlugWake();
        plug(p, 0, 50, true);
        check("unplug soon after, screen on", IGNORE, unplug(p, W - 1, 50, true));
        p = new GammaosPlugWake();
        plug(p, 0, 50, true);
        check("unplug just after the window", WAKE, unplug(p, W, 50, true));

        // A plug-in after a short time out, whatever happened before, is a flip.
        p = plugOut(0, 50);
        check("plug-in just inside the window", IGNORE, plug(p, W - 1, 50, false));

        // Times since boot count deep sleep: a long sleep unplugged is a real unplug.
        p = new GammaosPlugWake();
        plug(p, 1_000, 50, false);
        unplug(p, 100_000, 50, false);
        p.takeLater(100_000 + U, false);
        check("plug-in after an hour asleep", WAKE, plug(p, 3_700_000, 50, false));

        check("dump", true, p.toString().startsWith("GammaosPlugWake{lastChange=3700000"));
        check("dump before any change", true,
                new GammaosPlugWake().toString().contains("lastChange=never unplugged=never"));

        if (sFailures > 0) {
            System.out.println("GammaosPlugWakeCheck: " + sFailures + " failed");
            System.exit(1);
        }
        System.out.println("GammaosPlugWakeCheck: all passed");
    }

    /** A helper that saw a plug-in long before T and an unplug at T, at LEVEL %. */
    private static GammaosPlugWake plugOut(long t, int level) {
        GammaosPlugWake p = new GammaosPlugWake();
        plug(p, t - 3_600_000, level, true);
        unplug(p, t, level, true);
        return p;
    }
}
