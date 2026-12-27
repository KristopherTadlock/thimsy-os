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

package com.android.server.display;

import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * The screens with a monitor (GammaosScreenArrangement.java): which display is display 0, which are
 * switched off or on beside it, or show it (docked, dual screen or mirror), dual screen mode's main
 * screen, where its controller goes and when a swap is refused, a monitor's mode (Auto,
 * Auto from the native size in its EDID (GammaosEdid.java), stored, trial, what "try" refuses, the
 * store and the crashes that count against a mode), and the one-time cleanup of the old external
 * display modes (test/README.md has the command). Exits 1 on a failure.
 */
public final class GammaosScreenArrangementCheck {
    private static int sChecks;
    private static int sFailures;

    /** Compares as text; null equals only null, never the text "null". */
    private static void check(String what, Object expected, Object actual) {
        sChecks++;
        final boolean same = expected == null || actual == null ? expected == actual
                : expected.toString().equals(actual.toString());
        if (!same) {
            System.out.println("FAIL " + what + ": expected " + expected + ", got " + actual);
            sFailures++;
        }
    }

    private static List<String> list(String... items) {
        return Arrays.asList(items);
    }

    /** E with a stack of these methods ("package.Class.method"), the innermost first. */
    private static Throwable crash(Throwable e, String... methods) {
        final StackTraceElement[] frames = new StackTraceElement[methods.length];
        for (int i = 0; i < methods.length; i++) {
            final int dot = methods[i].lastIndexOf('.');
            frames[i] = new StackTraceElement(methods[i].substring(0, dot),
                    methods[i].substring(dot + 1), null, -1);
        }
        e.setStackTrace(frames);
        return e;
    }

    private static final GammaosScreenArrangement.Mode DOCKED = GammaosScreenArrangement.Mode.DOCKED;
    private static final GammaosScreenArrangement.Mode DUAL = GammaosScreenArrangement.Mode.DUAL;
    private static final GammaosScreenArrangement.Mode MIRROR = GammaosScreenArrangement.Mode.MIRROR;
    private static final long NEVER = Long.MAX_VALUE;   // no swap yet

    private static String tryReply(boolean trial, String mainNow, boolean pending, boolean panel,
            boolean resolutionTrial, boolean presentation, boolean gameRestarts, long sinceLastMs) {
        return GammaosScreenArrangement.tryMainReply(trial, mainNow, pending, panel,
                resolutionTrial, presentation, gameRestarts, sinceLastMs);
    }

    private static String plan(String current, List<String> panels, List<String> monitors,
            String panel) {
        return plan(current, panels, monitors, panel, DOCKED);
    }

    private static String plan(String current, List<String> panels, List<String> monitors,
            String panel, GammaosScreenArrangement.Mode mode) {
        return describe(GammaosScreenArrangement.plan(current, panels, monitors, panel, mode));
    }

    private static String mainPanel(String current, List<String> panels, List<String> monitors,
            String panel, GammaosScreenArrangement.Mode mode) {
        return describe(GammaosScreenArrangement.plan(current, panels, monitors, panel, mode, true));
    }

    private static String describe(GammaosScreenArrangement.Plan<String> p) {
        if (p == null) return "leave";
        return p.display0 + " off=" + p.off + (p.on.isEmpty() ? "" : " on=" + p.on) + " panel=" + p.panel
                + (p.mirrored.isEmpty() ? "" : " mirrored=" + p.mirrored);
    }

    public static void main(String[] args) {
        final List<String> none = Collections.emptyList();

        // No monitor: the layout is the stock one, unless a monitor had display 0.
        check("panel alone", "leave", plan("panel", list("panel"), none, null));
        check("no displays yet", "leave", plan(null, none, none, null));
        check("monitor unplugged", "panel off=[] panel=null",
                plan("tv", list("panel"), none, "panel"));

        // A monitor plugged in takes display 0 and the panel is switched off.
        check("monitor plugged in", "tv off=[panel] panel=panel",
                plan("panel", list("panel"), list("tv"), null));
        // At boot the monitor's device can come before the panel's.
        check("monitor first at boot", "tv off=[] panel=null", plan("tv", none, list("tv"), null));
        check("then the panel", "tv off=[panel] panel=panel",
                plan("tv", list("panel"), list("tv"), null));
        // The panel remembered is the one that was display 0, not the first panel found.
        check("two panels", "tv off=[top, bottom] panel=bottom",
                plan("bottom", list("top", "bottom"), list("tv"), null));
        check("remembered panel kept", "tv off=[panel] panel=panel",
                plan("tv", list("panel"), list("tv"), "panel"));

        // Two monitors: the one with display 0 keeps it, the other is switched off too.
        check("second monitor", "tv off=[panel, tv2] panel=panel",
                plan("tv", list("panel"), list("tv2", "tv"), "panel"));
        check("display 0's monitor unplugged", "tv2 off=[panel] panel=panel",
                plan("tv", list("panel"), list("tv2"), "panel"));
        check("two monitors at once", "tv off=[panel, tv2] panel=panel",
                plan("panel", list("panel"), list("tv", "tv2"), null));

        // Already arranged: nothing to rebuild.
        final GammaosScreenArrangement.Plan<String> p =
                GammaosScreenArrangement.plan("tv", list("panel"), list("tv"), "panel", DOCKED);
        check("arranged", true, GammaosScreenArrangement.arranged(p, "tv", 2, a -> a.equals("panel") ? Boolean.FALSE : null));
        check("panel still on", false, GammaosScreenArrangement.arranged(p, "tv", 2, a -> Boolean.TRUE));
        check("panel display 0", false,
                GammaosScreenArrangement.arranged(p, "panel", 2, a -> a.equals("panel") ? Boolean.FALSE : null));
        check("extra entry", false,
                GammaosScreenArrangement.arranged(p, "tv", 3, a -> a.equals("panel") ? Boolean.FALSE : null));
        final GammaosScreenArrangement.Plan<String> back =
                GammaosScreenArrangement.plan("tv", list("panel"), none, "panel", DOCKED);
        check("restore not arranged", false, GammaosScreenArrangement.arranged(back, "tv", 2, a -> Boolean.TRUE));
        check("restore arranged", true, GammaosScreenArrangement.arranged(back, "panel", 1, a -> Boolean.TRUE));

        // Two panels: once the monitor is gone, the other panel is switched back on.
        check("two panels, monitor unplugged", "bottom off=[] on=[top] panel=null",
                plan("tv", list("top", "bottom"), none, "bottom"));
        final GammaosScreenArrangement.Plan<String> both =
                GammaosScreenArrangement.plan("tv", list("top", "bottom"), none, "bottom", DOCKED);
        check("other panel still off", false,
                GammaosScreenArrangement.arranged(both, "bottom", 2, a -> Boolean.FALSE));
        check("other panel missing", false,
                GammaosScreenArrangement.arranged(both, "bottom", 1, a -> null));
        check("other panel back on", true,
                GammaosScreenArrangement.arranged(both, "bottom", 2, a -> Boolean.TRUE));
        // Plugged in again: both off, the panel at display 0 remembered.
        check("two panels, plugged in again", "tv off=[top, bottom] panel=bottom",
                plan("bottom", list("top", "bottom"), list("tv"), null));

        // Dual screen: the panels stay on beside the monitor, which is display 0.
        check("dual: monitor plugged in", "tv off=[] on=[panel] panel=panel",
                plan("panel", list("panel"), list("tv"), null, DUAL));
        check("dual: second monitor off", "tv off=[tv2] on=[panel] panel=panel",
                plan("tv", list("panel"), list("tv", "tv2"), "panel", DUAL));
        check("dual: unplugged", "panel off=[] panel=null",
                plan("tv", list("panel"), none, "panel", DUAL));
        check("dual: no monitor, nothing to do", "leave", plan("panel", list("panel"), none, null, DUAL));

        // Dual screen with the panel as the main screen: the panel is display 0, the monitor first
        // in on (it takes the second screen's id), the panel still the one to give display 0 back to.
        check("main panel: swap from the monitor", "panel off=[] on=[tv] panel=panel",
                mainPanel("tv", list("panel"), list("tv"), "panel", DUAL));
        check("main panel: monitor plugged in", "panel off=[] on=[tv] panel=panel",
                mainPanel("panel", list("panel"), list("tv"), null, DUAL));
        check("main panel: second monitor off", "panel off=[tv2] on=[tv] panel=panel",
                mainPanel("tv", list("panel"), list("tv", "tv2"), "panel", DUAL));
        check("main panel: other panels after the monitor", "top off=[] on=[tv, bottom] panel=top",
                mainPanel("tv", list("top", "bottom"), list("tv"), "top", DUAL));
        check("main panel: unplugged", "panel off=[] panel=null",
                mainPanel("panel", list("panel"), none, "panel", DUAL));
        check("main panel: no monitor, nothing to do", "leave",
                mainPanel("panel", list("panel"), none, null, DUAL));
        check("main panel: no panel, the monitor stays display 0", "tv off=[] panel=null",
                mainPanel("tv", none, list("tv"), null, DUAL));
        check("main panel: docked ignores it", "tv off=[panel] panel=panel",
                mainPanel("panel", list("panel"), list("tv"), "panel", DOCKED));
        check("main panel: mirror ignores it", "panel off=[tv] panel=panel mirrored=[tv]",
                mainPanel("panel", list("panel"), list("tv"), "panel", MIRROR));
        check("main panel: back to the monitor", "tv off=[] on=[panel] panel=panel",
                plan("panel", list("panel"), list("tv"), "panel", DUAL));
        final GammaosScreenArrangement.Plan<String> swapped = GammaosScreenArrangement.plan(
                "tv", list("panel"), list("tv"), "panel", DUAL, true);
        check("main panel: the monitor's layout is not swapped", false,
                GammaosScreenArrangement.arranged(swapped, "tv", 2, a -> Boolean.TRUE));
        check("main panel: swapped arranged", true,
                GammaosScreenArrangement.arranged(swapped, "panel", 2, a -> Boolean.TRUE));
        check("main: kept", true, GammaosScreenArrangement.wantMainPanel("panel", null));
        check("main: default", false, GammaosScreenArrangement.wantMainPanel("", null));
        check("main: a trial wins", false, GammaosScreenArrangement.wantMainPanel("panel", "monitor"));
        check("main: a trial of the panel", true, GammaosScreenArrangement.wantMainPanel("monitor", "panel"));
        check("main: other values are the monitor", false, GammaosScreenArrangement.mainIsPanel("Panel"));

        // A swap of the main screen is refused while it would break something.
        check("swap: allowed", null, GammaosScreenArrangement.swapRefusal(true, false, false, false,
                Long.MAX_VALUE));
        check("swap: not dual", "not-dual", GammaosScreenArrangement.swapRefusal(false, false, false,
                false, Long.MAX_VALUE));
        check("swap: resolution trial", "resolution-trial", GammaosScreenArrangement.swapRefusal(
                true, true, false, false, Long.MAX_VALUE));
        check("swap: presentation", "presentation", GammaosScreenArrangement.swapRefusal(true, false,
                true, false, Long.MAX_VALUE));
        check("swap: a game that restarts", "game", GammaosScreenArrangement.swapRefusal(true, false,
                false, true, Long.MAX_VALUE));
        check("swap: too soon", "busy", GammaosScreenArrangement.swapRefusal(true, false, false, false,
                GammaosScreenArrangement.SWAP_GAP_MS - 1));
        check("swap: soon enough", null, GammaosScreenArrangement.swapRefusal(true, false, false,
                false, GammaosScreenArrangement.SWAP_GAP_MS));

        // A try of the main screen ("cmd display gammaos-main try"), before anything changes.
        final long gap = GammaosScreenArrangement.SWAP_GAP_MS;
        check("try: the panel", null,
                tryReply(false, "monitor", false, true, false, false, false, NEVER));
        check("try: the monitor", null,
                tryReply(false, "panel", false, false, false, false, false, NEVER));
        check("try: during a trial", "error: trial",
                tryReply(true, "panel", false, false, false, false, false, NEVER));
        check("try: a trial outside dual screen", "error: trial",
                tryReply(true, "", false, true, false, false, false, NEVER));
        check("try: a revert still to come", "error: busy",
                tryReply(false, "panel", true, true, false, false, false, NEVER));
        check("try: the panel, main already", "main panel",
                tryReply(false, "panel", false, true, false, false, false, NEVER));
        check("try: the monitor, main already", "main monitor",
                tryReply(false, "monitor", false, false, false, false, false, 0));
        check("try: not dual", "error: not-dual",
                tryReply(false, "", false, true, false, false, false, NEVER));
        check("try: not dual, nothing published", "error: not-dual",
                tryReply(false, null, true, false, false, false, false, NEVER));
        check("try: a resolution trial", "error: resolution-trial",
                tryReply(false, "monitor", false, true, true, false, false, NEVER));
        check("try: a presentation", "error: presentation",
                tryReply(false, "monitor", false, true, false, true, false, NEVER));
        check("try: a game that restarts", "error: game",
                tryReply(false, "monitor", false, true, false, false, true, NEVER));
        check("try: back, a game that restarts", "error: game",
                tryReply(false, "panel", false, false, false, false, true, NEVER));
        check("try: too soon", "error: busy",
                tryReply(false, "monitor", false, true, false, false, false, gap - 1));
        check("try: soon enough", null,
                tryReply(false, "monitor", false, true, false, false, false, gap));
        check("settled: never", true, GammaosScreenArrangement.swapSettled(NEVER));
        check("settled: too soon", false, GammaosScreenArrangement.swapSettled(gap - 1));
        // The trial: its seconds after the swap, its timeout, its end, and keep.
        check("trial seconds: all", 15L, GammaosScreenArrangement.trialSecondsLeft(115000, 100000));
        check("trial seconds: rounded down", 14L,
                GammaosScreenArrangement.trialSecondsLeft(115000, 100400));
        check("trial seconds: over", 0L, GammaosScreenArrangement.trialSecondsLeft(115000, 115500));
        check("trial timeout: its trial", true,
                GammaosScreenArrangement.trialTimeoutApplies(3, 3, true));
        check("trial timeout: a later trial", false,
                GammaosScreenArrangement.trialTimeoutApplies(3, 4, true));
        check("trial timeout: kept or reverted", false,
                GammaosScreenArrangement.trialTimeoutApplies(3, 3, false));
        check("trial end: back at once", true, GammaosScreenArrangement.swapBackNow(true, NEVER));
        check("trial end: back after the gap", false,
                GammaosScreenArrangement.swapBackNow(true, gap - 1));
        check("trial end: nothing to swap", false,
                GammaosScreenArrangement.swapBackNow(false, NEVER));
        check("keep: no trial", "no trial", GammaosScreenArrangement.keepRefusal(null, "panel"));
        check("keep: not arranged", "not arranged",
                GammaosScreenArrangement.keepRefusal("panel", "monitor"));
        check("keep: kept", null, GammaosScreenArrangement.keepRefusal("panel", "panel"));
        // Switching while the monitor is in: the layout no longer matches, so it is rebuilt.
        final GammaosScreenArrangement.Plan<String> docked =
                GammaosScreenArrangement.plan("tv", list("panel"), list("tv"), "panel", DOCKED);
        final GammaosScreenArrangement.Plan<String> dual =
                GammaosScreenArrangement.plan("tv", list("panel"), list("tv"), "panel", DUAL);
        check("docked layout is not dual", false,
                GammaosScreenArrangement.arranged(dual, "tv", 2, a -> Boolean.FALSE));
        check("dual layout is not docked", false,
                GammaosScreenArrangement.arranged(docked, "tv", 2, a -> Boolean.TRUE));
        check("dual arranged", true,
                GammaosScreenArrangement.arranged(dual, "tv", 2, a -> Boolean.TRUE));

        // Mirror: the panel stays display 0 and the monitors, disabled for apps, show it.
        check("mirror: monitor plugged in", "panel off=[tv] panel=panel mirrored=[tv]",
                plan("panel", list("panel"), list("tv"), null, MIRROR));
        check("mirror: from docked", "panel off=[tv] panel=panel mirrored=[tv]",
                plan("tv", list("panel"), list("tv"), "panel", MIRROR));
        check("mirror: two monitors", "panel off=[tv, tv2] panel=panel mirrored=[tv, tv2]",
                plan("panel", list("panel"), list("tv", "tv2"), null, MIRROR));
        check("mirror: two panels", "bottom off=[tv] on=[top] panel=bottom mirrored=[tv]",
                plan("bottom", list("top", "bottom"), list("tv"), null, MIRROR));
        check("mirror: unplugged", "panel off=[] panel=null",
                plan("panel", list("panel"), none, "panel", MIRROR));
        check("mirror: no panel, docked", "tv off=[] panel=null",
                plan("tv", none, list("tv"), null, MIRROR));
        final GammaosScreenArrangement.Plan<String> mirror =
                GammaosScreenArrangement.plan("panel", list("panel"), list("tv"), null, MIRROR);
        check("mirror arranged", true,
                GammaosScreenArrangement.arranged(mirror, "panel", 2, a -> Boolean.FALSE));
        check("docked layout is not mirror", false,
                GammaosScreenArrangement.arranged(mirror, "tv", 2, a -> Boolean.FALSE));
        check("dual layout is not mirror", false,
                GammaosScreenArrangement.arranged(mirror, "tv", 2, a -> Boolean.TRUE));
        check("mode", DUAL, GammaosScreenArrangement.mode("dual"));
        check("mode mirror", MIRROR, GammaosScreenArrangement.mode("mirror"));
        check("mode default", DOCKED, GammaosScreenArrangement.mode("docked"));
        check("mode unset", DOCKED, GammaosScreenArrangement.mode(""));
        check("mode unknown", DOCKED, GammaosScreenArrangement.mode("other"));
        // A dock notice on the Cube's own screen (build 44): docked is arranged as mirror while Nano
        // asks for the panel, and goes back to docked once it stops asking.
        check("notice: docked as mirror", "mirror", GammaosScreenArrangement.arrangedMode("docked", "1"));
        check("notice: unset mode as mirror", "mirror", GammaosScreenArrangement.arrangedMode("", "1"));
        check("notice: none", "docked", GammaosScreenArrangement.arrangedMode("docked", ""));
        // What LogicalDisplayMapper publishes as applied (ARRANGED_PROP), review44 round 1.
        check("arranged: notice", "mirror", GammaosScreenArrangement.arrangedName(
                GammaosScreenArrangement.arrangedMode("docked", "1"), true));
        check("arranged: docked", "docked", GammaosScreenArrangement.arrangedName("docked", true));
        check("arranged: unset", "docked", GammaosScreenArrangement.arrangedName("", true));
        check("arranged: null", "docked", GammaosScreenArrangement.arrangedName(null, true));
        check("arranged: dual", "dual", GammaosScreenArrangement.arrangedName("dual", true));
        check("arranged: mirror", "mirror", GammaosScreenArrangement.arrangedName("mirror", true));
        check("arranged: no monitor", "", GammaosScreenArrangement.arrangedName("mirror", false));
        check("arranged prop", "sys.gammaos.display.arranged", GammaosScreenArrangement.ARRANGED_PROP);
        check("notice: not 1", "docked", GammaosScreenArrangement.arrangedMode("docked", "0"));
        check("notice: unset", "docked", GammaosScreenArrangement.arrangedMode("docked", null));
        check("notice: dual stays", "dual", GammaosScreenArrangement.arrangedMode("dual", "1"));
        check("notice: mirror stays", "mirror", GammaosScreenArrangement.arrangedMode("mirror", "1"));
        check("notice: the plan is mirror's", "panel off=[tv] panel=panel mirrored=[tv]",
                plan("tv", list("panel"), list("tv"), "panel",
                        GammaosScreenArrangement.mode(GammaosScreenArrangement.arrangedMode("docked", "1"))));
        check("notice: then docked again", "tv off=[panel] panel=panel",
                plan("panel", list("panel"), list("tv"), "panel",
                        GammaosScreenArrangement.mode(GammaosScreenArrangement.arrangedMode("docked", ""))));

        // What counts as a monitor.
        check("EDID", true, GammaosScreenArrangement.externalIsMonitor(true, true));
        check("one panel, no EDID", true, GammaosScreenArrangement.externalIsMonitor(false, false));
        check("second panel called external", false,
                GammaosScreenArrangement.externalIsMonitor(false, true));

        // Auto: 1080p60 when the monitor has it.
        check("1080p60 among others", 2, autoMode(
                new int[] {2560, 1920, 1920, 1280}, new int[] {1440, 1080, 1080, 720},
                new float[] {60f, 120f, 60f, 60f}, -1));
        check("59.94 Hz", 0, autoMode(
                new int[] {1920, 1920}, new int[] {1080, 1080}, new float[] {59.94f, 50f}, -1));
        check("closest to 60", 1, autoMode(
                new int[] {1920, 1920}, new int[] {1080, 1080}, new float[] {59.5f, 60.0f}, -1));
        // The Y420 driver's modes, with UHD: 1080p60 whatever else the monitor has.
        check("Y420 driver: 1080p60", 4, GammaosScreenArrangement.autoMode(
                new int[] {3840, 3840, 2560, 1920, 1920, 1280},
                new int[] {2160, 2160, 1440, 1080, 1080, 720},
                new float[] {60f, 30f, 59.93f, 120f, 60f, 60f}, 0, false, true));
        check("1080p near 60 before 1080p50", 0, autoMode(
                new int[] {1920, 1920}, new int[] {1080, 1080}, new float[] {56f, 50f}, -1));
        // Without 1080p60: 1080p at 50 Hz, then at 120 Hz, before any other size.
        check("no 1080p60: 1080p50", 0, autoMode(
                new int[] {1920, 2560, 1280, 3840}, new int[] {1080, 1440, 720, 2160},
                new float[] {50f, 60f, 60f, 30f}, 3));
        check("no 1080p60: 1080p50 before 720p60", 1, autoMode(
                new int[] {1280, 1920}, new int[] {720, 1080}, new float[] {60f, 50f}, -1));
        check("TV with 1080p50: not 1080p24, 720p or 4K30", 1, GammaosScreenArrangement.autoMode(
                new int[] {3840, 1920, 1920, 1280, 1280}, new int[] {2160, 1080, 1080, 720, 720},
                new float[] {30f, 50f, 24f, 60f, 50f}, 0, false, true));
        // Within each of those steps, the rate nearest 50 or 120 Hz, in either list order.
        check("1080p50 before 1080p49.5", 1, autoMode(
                new int[] {1920, 1920}, new int[] {1080, 1080}, new float[] {49.5f, 50f}, -1));
        check("1080p50 before 1080p49.5, other order", 0, autoMode(
                new int[] {1920, 1920}, new int[] {1080, 1080}, new float[] {50f, 49.5f}, -1));
        check("1080p120 before 1080p119.88", 1, autoMode(
                new int[] {1920, 1920}, new int[] {1080, 1080}, new float[] {119.88f, 120f}, -1));
        check("1080p120 before 1080p119.88, other order", 0, autoMode(
                new int[] {1920, 1920}, new int[] {1080, 1080}, new float[] {120f, 119.88f}, -1));
        check("1080p50 and 120: the steps stay apart", 1, autoMode(
                new int[] {1920, 1920}, new int[] {1080, 1080}, new float[] {120f, 49.5f}, -1));
        check("no 1080p60 or 50: 1080p120 before 720p60", 1, autoMode(
                new int[] {1280, 1920}, new int[] {720, 1080}, new float[] {60f, 120f}, -1));
        // Then 1080p at another rate of 50 Hz or more, the nearest 60 Hz.
        check("1080p120 before 1080p75", 1, autoMode(
                new int[] {1920, 1920}, new int[] {1080, 1080}, new float[] {75f, 120f}, -1));
        check("1080p75 before 1080p100 and 720p60", 2, autoMode(
                new int[] {1920, 1280, 1920}, new int[] {1080, 720, 1080},
                new float[] {100f, 60f, 75f}, -1));
        // No 1080p at 50 Hz or more: the next lower resolution at 60 Hz, the largest.
        check("720p-only TV", 1, autoMode(
                new int[] {1280, 1280, 640}, new int[] {720, 720, 480},
                new float[] {50f, 60f, 60f}, -1));
        check("lower: the one nearest 1080p", 1, autoMode(
                new int[] {1280, 1680, 1920}, new int[] {720, 1050, 1080},
                new float[] {60f, 60f, 30f}, -1));
        check("lower: at one size the rate nearest 60 Hz", 1, autoMode(
                new int[] {1280, 1280}, new int[] {720, 720}, new float[] {56f, 60f}, -1));
        check("lower: 59.94 before 56", 1, autoMode(
                new int[] {1280, 1280}, new int[] {720, 720}, new float[] {56f, 59.94f}, -1));
        check("lower at 60 before higher", 1, autoMode(
                new int[] {2560, 1280}, new int[] {1440, 720}, new float[] {60f, 60f}, 0));
        // Nothing lower at 60 Hz: the next higher resolution at 60 or 50 Hz, the nearest first.
        check("1440p-only monitor", 0, autoMode(
                new int[] {2560}, new int[] {1440}, new float[] {59.93f}, -1));
        check("higher: 1440p before 4K60", 1, GammaosScreenArrangement.autoMode(
                new int[] {3840, 2560}, new int[] {2160, 1440}, new float[] {60f, 60f}, 0,
                false, true));
        check("higher: at 60 before 50", 1, autoMode(
                new int[] {1920, 1920}, new int[] {1200, 1200}, new float[] {50f, 60f}, -1));
        check("higher: at one size the rate nearest 60 Hz", 1, autoMode(
                new int[] {2560, 2560}, new int[] {1440, 1440}, new float[] {56f, 60f}, -1));
        check("higher: 60 before 56 before 50", 2, autoMode(
                new int[] {2560, 2560, 2560}, new int[] {1440, 1440, 1440},
                new float[] {50f, 56f, 60f}, -1));
        check("higher: 1440p50 before 4K60", 1, GammaosScreenArrangement.autoMode(
                new int[] {3840, 2560}, new int[] {2160, 1440}, new float[] {60f, 50f}, 0,
                false, true));
        check("higher at 60 before 1080p30", 1, autoMode(
                new int[] {1920, 2560}, new int[] {1080, 1440}, new float[] {30f, 60f}, -1));
        check("4K TV: 4K60 before 4K30", 1, GammaosScreenArrangement.autoMode(
                new int[] {3840, 3840}, new int[] {2160, 2160}, new float[] {30f, 60f}, 0,
                false, true));
        check("no 1080p60: DCI 4096 never", 1, autoMode(
                new int[] {4096, 1280}, new int[] {2160, 720}, new float[] {60f, 60f}, 0));
        // Then any other mode at 50 Hz or more, lower before higher; then one under 50 Hz, 1080p
        // first, then lower, then higher (4K30 last).
        check("720p50 before 1440p120", 1, autoMode(
                new int[] {2560, 1280}, new int[] {1440, 720}, new float[] {120f, 50f}, -1));
        check("720p50 before 4K30", 1, GammaosScreenArrangement.autoMode(
                new int[] {3840, 1280}, new int[] {2160, 720}, new float[] {30f, 50f}, 0,
                false, true));
        check("1440p120 before 1080p30", 0, autoMode(
                new int[] {2560, 1920}, new int[] {1440, 1080}, new float[] {120f, 30f}, -1));
        check("1080p30 before 4K30", 1, GammaosScreenArrangement.autoMode(
                new int[] {3840, 1920}, new int[] {2160, 1080}, new float[] {30f, 30f}, 0,
                false, true));
        check("1080p24 before 4K30", 1, GammaosScreenArrangement.autoMode(
                new int[] {3840, 1920}, new int[] {2160, 1080}, new float[] {30f, 24f}, 0,
                false, true));
        check("1080p30 before 1440p30", 1, autoMode(
                new int[] {2560, 1920}, new int[] {1440, 1080}, new float[] {30f, 30f}, 0));
        check("under 50 Hz: lower before higher", 1, autoMode(
                new int[] {2560, 1280}, new int[] {1440, 720}, new float[] {30f, 30f}, 0));
        check("only 30 Hz, higher: 1440p30 before 4K30", 1, GammaosScreenArrangement.autoMode(
                new int[] {3840, 2560}, new int[] {2160, 1440}, new float[] {30f, 30f}, 0,
                false, true));
        check("only 30 Hz, 4K filtered", 1, GammaosScreenArrangement.autoMode(
                new int[] {3840, 2560}, new int[] {2160, 1440}, new float[] {30f, 30f}, 0,
                false, false));
        check("4K30 in dual screen: 720p", 1, GammaosScreenArrangement.autoMode(
                new int[] {3840, 1280}, new int[] {2160, 720}, new float[] {30f, 60f}, 0,
                true, true));
        check("720p50 before 1080p30", 1, autoMode(
                new int[] {1920, 1280}, new int[] {1080, 720}, new float[] {30f, 50f}, 0));
        check("only 1080p30 and 24: 30, whatever was at connect", 0, autoMode(
                new int[] {1920, 1920}, new int[] {1080, 1080}, new float[] {30f, 24f}, 1));
        check("only 1080p24 and 25: 25", 1, autoMode(
                new int[] {1920, 1920}, new int[] {1080, 1080}, new float[] {24f, 25f}, -1));
        // Nothing offered: the mode at connect, else the first.
        check("nothing offered: the one at connect", 0, autoMode(
                new int[] {4096}, new int[] {2160}, new float[] {30f}, 0));
        check("nothing offered, at connect unknown", 0, autoMode(
                new int[] {4096}, new int[] {2160}, new float[] {30f}, -1));
        check("no modes", -1, autoMode(new int[0], new int[0], new float[0], -1));

        // Auto from the monitor's native size (auto_native_resolution_plan.md): the EDID's
        // preferred mode at the rate nearest 60 Hz; native 4K gets 1080p60; wider than 16:9 is
        // cropped to 16:9 at its own height. The plan's examples:
        check("KTC H27S17 (1440p)", "2560x1440@60", nativeAuto(2560, 1440, false, false,
                "2560x1440@60", "1920x1080@120", "1920x1080@60", "1280x720@60"));
        check("Hisense 6Series65 (4K TV)", "1920x1080@60", nativeAuto(3840, 2160, false, true,
                "3840x2160@60", "3840x2160@30", "1920x1080@60", "1920x1080@50", "1280x720@60"));
        check("4K TV, a build without UHD", "1920x1080@60", nativeAuto(3840, 2160, false, false,
                "3840x2160@60", "3840x2160@30", "1920x1080@60", "1280x720@60"));
        check("1080p monitor", "1920x1080@60", nativeAuto(1920, 1080, false, false,
                "1920x1080@60", "1280x720@60"));
        check("144 Hz 1080p monitor: nearest 60", "1920x1080@60", nativeAuto(1920, 1080, false,
                false, "1920x1080@144", "1920x1080@120", "1920x1080@60", "1280x720@60"));
        check("3440 x 1440 ultrawide: cropped", "2560x1440@60", nativeAuto(3440, 1440, false,
                false, "3440x1440@60", "2560x1440@60", "1920x1080@60", "1280x720@60"));
        check("2560 x 1080 ultrawide: cropped", "1920x1080@60", nativeAuto(2560, 1080, false,
                false, "2560x1080@60", "1920x1080@60", "1280x720@60"));
        check("5120 x 1440 super-ultrawide: cropped", "2560x1440@60", nativeAuto(5120, 1440,
                false, false, "2560x1440@60", "1920x1080@60", "1280x720@60"));
        check("5120 x 2160: cropped to 4K, then 1080p60", "1920x1080@60", nativeAuto(5120, 2160,
                false, true, "3840x2160@60", "3840x2160@30", "2560x1440@60", "1920x1080@60"));
        check("DCI 4096 x 2160: 1080p60", "1920x1080@60", nativeAuto(4096, 2160, false, true,
                "3840x2160@60", "2560x1440@60", "1920x1080@60"));
        check("ultrawide, cropped size not listed: 1080p60, never the uncropped",
                "1920x1080@60", nativeAuto(3440, 1440, false, false, "3440x1440@60",
                        "1920x1080@60", "1280x720@60"));
        // At the native size, the rate nearest 60 Hz (the higher of two as near), 50 Hz or more.
        check("native: 59.94 before 75 and 50", "2560x1440@59.94", nativeAuto(2560, 1440, false,
                false, "2560x1440@75", "2560x1440@50", "2560x1440@59.94", "1920x1080@60"));
        check("native: 60 before 59.94", "2560x1440@60", nativeAuto(2560, 1440, false, false,
                "2560x1440@59.94", "2560x1440@60"));
        check("native: 65 before 55", "2560x1440@65", nativeAuto(2560, 1440, false, false,
                "2560x1440@55", "2560x1440@65"));
        check("native: 50 before 120", "2560x1440@50", nativeAuto(2560, 1440, false, false,
                "2560x1440@120", "2560x1440@50", "1920x1080@60"));
        check("native only at 30 Hz: 1080p60", "1920x1080@60", nativeAuto(2560, 1440, false,
                false, "2560x1440@30", "1920x1080@60"));
        check("native listed though not 16:9", "1920x1200@60", nativeAuto(1920, 1200, false,
                false, "1920x1200@60", "1920x1080@60"));
        // Fallback: 1080p60 when the native size isn't offered, then test 42's order.
        check("1366 x 768 panel: 1080p60", "1920x1080@60", nativeAuto(1366, 768, false, false,
                "1920x1080@60", "1280x720@60"));
        check("1920 x 1200 panel: 1080p60", "1920x1080@60", nativeAuto(1920, 1200, false, false,
                "1280x720@60", "1920x1080@60"));
        check("no native, no 1080p60: test 42's 1080p50", "1920x1080@50", nativeAuto(1920, 1200,
                false, false, "1920x1080@50", "1280x720@60"));
        check("4K TV without 1080p at 50 Hz or more: test 42's 720p60", "1280x720@60",
                nativeAuto(3840, 2160, false, true, "3840x2160@60", "1920x1080@30",
                        "1280x720@60"));
        check("unknown native: test 42's 1080p60", "1920x1080@60", nativeAuto(0, 0, false,
                false, "2560x1440@60", "1920x1080@60"));
        check("unknown native, no modes", "none", nativeAuto(0, 0, false, false));
        check("native, no modes", "none", nativeAuto(2560, 1440, false, false));
        // Dual Screen keeps its rule: nothing under 50 Hz.
        check("dual: native 1440p", "2560x1440@60", nativeAuto(2560, 1440, true, false,
                "2560x1440@60", "1920x1080@60"));
        check("dual: native 1080p only at 30 Hz: 720p", "1280x720@60", nativeAuto(1920, 1080,
                true, false, "1920x1080@30", "1280x720@60"));
        check("dual: 4K TV", "1920x1080@60", nativeAuto(3840, 2160, true, true, "3840x2160@30",
                "1920x1080@60"));
        // A saved choice still wins; a trial wins over both.
        final int[] kw = {2560, 1920, 1280};
        final int[] kh = {1440, 1080, 720};
        final float[] kr = {60f, 60f, 60f};
        check("native: auto", "0 auto", held(kw, kh, kr, null, null, false, 2560, 1440));
        check("native: the saved 1080p60 wins", "1 user",
                held(kw, kh, kr, null, mode("1920x1080@60"), false, 2560, 1440));
        check("native: a saved mode no longer offered", "0 auto",
                held(kw, kh, kr, null, mode("3840x2160@30"), false, 2560, 1440));
        check("native: a trial wins", "2 trial",
                held(kw, kh, kr, mode("1280x720@60"), mode("1920x1080@60"), false, 2560, 1440));
        check("native: unknown, auto as test 42", "1 auto",
                held(kw, kh, kr, null, null, false, 0, 0));
        check("native, dual: a saved 30 Hz mode is not offered", "0 auto",
                held(new int[] {2560, 1920}, new int[] {1440, 1080}, new float[] {60f, 30f}, null,
                        mode("1920x1080@30"), true, 2560, 1440));

        // The native size Auto uses, and what Output Resolution marks.
        check("size 3440x1440", "2560x1440", size(GammaosScreenArrangement.nativeSize(3440, 1440)));
        check("size 2560x1080", "1920x1080", size(GammaosScreenArrangement.nativeSize(2560, 1080)));
        check("size 5120x1440", "2560x1440", size(GammaosScreenArrangement.nativeSize(5120, 1440)));
        check("size 5120x2160", "3840x2160", size(GammaosScreenArrangement.nativeSize(5120, 2160)));
        check("size 4096x2160", "3840x2160", size(GammaosScreenArrangement.nativeSize(4096, 2160)));
        check("size 3840x2160", "3840x2160", size(GammaosScreenArrangement.nativeSize(3840, 2160)));
        check("size 1920x1200", "1920x1200", size(GammaosScreenArrangement.nativeSize(1920, 1200)));
        check("size 1280x1024", "1280x1024", size(GammaosScreenArrangement.nativeSize(1280, 1024)));
        check("size 1366x768, a hair wider", "1365x768",
                size(GammaosScreenArrangement.nativeSize(1366, 768)));
        check("size unknown", "null", size(GammaosScreenArrangement.nativeSize(0, 0)));
        check("auto size 4K", "1920x1080", size(GammaosScreenArrangement.autoSize(
                GammaosScreenArrangement.nativeSize(3840, 2160))));
        check("auto size 5120x2160", "1920x1080", size(GammaosScreenArrangement.autoSize(
                GammaosScreenArrangement.nativeSize(5120, 2160))));
        check("auto size 1440p", "2560x1440", size(GammaosScreenArrangement.autoSize(
                GammaosScreenArrangement.nativeSize(2560, 1440))));
        check("auto size unknown", "null", size(GammaosScreenArrangement.autoSize(null)));

        // The EDID: the base blocks of the owner's monitors (the TV's serial number zeroed).
        final byte[] ktc = hex(
                "00ffffffffffff004d674827010000000e230103803c2178af2b85ac5343a226",
                "0a5054a5cb0081c081fc9500a9c0b300d1c0d1fca9fc565e00a0a0a029503020",
                "350055502100001a000000ff0030303030303030303030303030000000fd0030",
                "901ef03c000a202020202020000000fc004832375331370a202020202020017a");
        final byte[] tv = hex(
                "00ffffffffffff0020a300000000000025210103808f50780a3041a5554d9c27",
                "105054adcf00714f8140818081009500b300d1c081c004740030f2705a80b058",
                "8a0020c23100001e023a801871382d40582c450020c23100001e000000fc0036",
                "53657269657336350a202020000000fd00174c0f5122000a20202020202001a6");
        check("EDID KTC H27S17", "SKG 10056 2560x1440@59.95", parsed(ktc));
        check("EDID Hisense 6Series65", "HEC 0 3840x2160@30.0", parsed(tv));
        check("EDID KTC is the H27S17", true, GammaosEdid.parse(ktc).sameMonitor("SKG", "10056"));
        check("EDID KTC, product code in hex", false,
                GammaosEdid.parse(ktc).sameMonitor("SKG", "2748"));
        check("EDID KTC, another maker", false, GammaosEdid.parse(ktc).sameMonitor("HEC", "10056"));
        check("EDID KTC, no product info", false, GammaosEdid.parse(ktc).sameMonitor(null, null));
        check("EDID Hisense is the TV", true, GammaosEdid.parse(tv).sameMonitor("HEC", "0"));
        final GammaosEdid tvEdid = GammaosEdid.parse(tv);
        check("Hisense end to end: 1080p60", "1920x1080@60", nativeAuto(tvEdid.width,
                tvEdid.height, false, true, "3840x2160@60", "3840x2160@30", "1920x1080@60",
                "1280x720@60"));
        final GammaosEdid ktcEdid = GammaosEdid.parse(ktc);
        check("KTC end to end: 1440p60", "2560x1440@60", nativeAuto(ktcEdid.width,
                ktcEdid.height, false, false, "2560x1440@60", "1920x1080@120", "1920x1080@60",
                "1280x720@60"));
        final byte[] ktc256 = Arrays.copyOf(ktc, 256);
        check("EDID with an extension block", "SKG 10056 2560x1440@59.95", parsed(ktc256));
        // Made-up EDIDs: maker AAA (0x0421), product 1.
        final byte[] fhd = dtd(14850, 1920, 280, 1080, 45, false);
        check("EDID 1080p60", "AAA 1 1920x1080@60.0", parsed(edid(0x0421, 1, fhd)));
        check("EDID name first, timing second", "AAA 1 1920x1080@60.0",
                parsed(edid(0x0421, 1, nameDescriptor(), fhd)));
        check("EDID 1080i: both fields' lines", "AAA 1 1920x1080@30.03",
                parsed(edid(0x0421, 1, dtd(7425, 1920, 280, 540, 22, true))));
        check("EDID 3440x1440", "AAA 1 3440x1440@59.97",
                parsed(edid(0x0421, 1, dtd(31975, 3440, 160, 1440, 41, false))));
        check("EDID no timing", "null", parsed(edid(0x0421, 1, nameDescriptor())));
        check("EDID no descriptors", "null", parsed(edid(0x0421, 1)));
        check("EDID zero width", "null",
                parsed(edid(0x0421, 1, dtd(14850, 0, 280, 1080, 45, false))));
        check("EDID maker not letters", "null", parsed(edid(0, 1, fhd)));
        final byte[] badSum = edid(0x0421, 1, fhd);
        badSum[20] ^= 1;
        check("EDID bad checksum", "null", parsed(badSum));
        final byte[] badHeader = edid(0x0421, 1, fhd);
        badHeader[3] = 0;
        badHeader[127] = (byte) (badHeader[127] + 0xff);
        check("EDID bad header", "null", parsed(badHeader));
        check("EDID short", "null", parsed(Arrays.copyOf(ktc, 127)));

        // dock53: the identity and native size from the EDID when the composer gives no product info
        // (the RG Cube's never does: the owner's 1440p monitor started at 1080p and its chosen mode was
        // kept only until the unplug).
        check("EDID KTC name", "H27S17", ktcEdid.name);
        check("EDID KTC: a manufacture year, not a model year", -1, ktcEdid.modelYear);
        check("EDID Hisense name", "6Series65", tvEdid.name);
        check("EDID KTC key = a composer-given key of the same fields", GammaosScreenArrangement.monitorKey(
                "SKG", "10056", -1, "H27S17"), ktcEdid.key());
        check("EDID KTC key is stable", ktcEdid.key(), GammaosEdid.parse(ktc256).key());
        check("EDID KTC key is 16 hex digits", true, ktcEdid.key().matches("[0-9a-f]{16}"));
        // The key itself, as every console has it in MODES_FILE: with another key for the same
        // monitor an update would forget the mode its owner chose.
        check("EDID KTC key, as stored", "9a0f97044f3c5cf7", ktcEdid.key());
        check("EDID KTC and Hisense keys differ", false, ktcEdid.key().equals(tvEdid.key()));
        final int[] kw2 = {2560, 1920, 1920, 1280};
        final int[] kh2 = {1440, 1080, 1080, 720};
        check("no product info, KTC's size offered: used", true,
                GammaosEdid.forMonitor(ktcEdid, null, null, kw2, kh2) == ktcEdid);
        check("no product info, KTC opted in (EDID_NATIVE_PROP): Auto picks 1440p60", "2560x1440@60", nativeAuto(ktcEdid.width,
                ktcEdid.height, false, false, "2560x1440@60", "1920x1080@120", "1920x1080@60",
                "1280x720@60"));
        check("no product info, KTC's size not offered (stale, or another display): ignored", null,
                GammaosEdid.forMonitor(ktcEdid, null, null, new int[] {1920, 1280},
                        new int[] {1080, 720}));
        check("no product info, no modes: ignored", null,
                GammaosEdid.forMonitor(ktcEdid, null, null, new int[0], new int[0]));
        check("no EDID: nothing (session-only choice)", null,
                GammaosEdid.forMonitor(null, null, null, kw2, kh2));
        check("product info: still the maker and product check", null,
                GammaosEdid.forMonitor(ktcEdid, "HEC", "0", kw2, kh2));
        check("product info, the same monitor: used", true,
                GammaosEdid.forMonitor(ktcEdid, "SKG", "10056", kw2, kh2) == ktcEdid);
        // A 4K TV with no product info: its native 3840 x 2160 maps to 1080p, which is offered.
        check("no product info, Hisense: used (1080p offered)", true,
                GammaosEdid.forMonitor(tvEdid, null, null, new int[] {3840, 1920, 1280},
                        new int[] {2160, 1080, 720}) == tvEdid);
        check("no product info, Hisense: Auto 1080p60", "1920x1080@60", nativeAuto(tvEdid.width,
                tvEdid.height, false, true, "3840x2160@30", "1920x1080@60", "1280x720@60"));
        // review dock53: from the EDID alone, Auto never starts a monitor above 1080p until the owner opts
        // in (EDID_NATIVE_PROP): the KTC 1440p keeps 1080p60 first, as in the last build; its key still keeps
        // a stored mode. The Hisense 4K TV (Auto size 1080p) and a monitor at or under 1080p keep native.
        final int[] ktcNative = {ktcEdid.width, ktcEdid.height};
        check("autoNative: KTC 1440p, no product info, not opted in: none", null,
                GammaosEdid.autoNative(ktcNative, false, false));
        check("autoNative: KTC, no product info, opted in: native", "[2560, 1440]",
                Arrays.toString(GammaosEdid.autoNative(ktcNative, false, true)));
        check("autoNative: KTC with product info: native (as before dock53)", "[2560, 1440]",
                Arrays.toString(GammaosEdid.autoNative(ktcNative, true, false)));
        check("no product info, KTC not opted in: Auto 1080p60", "1920x1080@60", nativeAuto(0, 0, false,
                false, "2560x1440@60", "1920x1080@120", "1920x1080@60", "1280x720@60"));
        check("autoNative: Hisense 4K, no product info: native (maps to 1080p)", "[3840, 2160]",
                Arrays.toString(GammaosEdid.autoNative(new int[] {tvEdid.width, tvEdid.height}, false,
                        false)));
        check("autoNative: 1080p, no product info: native", "[1920, 1080]",
                Arrays.toString(GammaosEdid.autoNative(new int[] {1920, 1080}, false, false)));
        check("autoNative: 1680x1050, no product info: native", "[1680, 1050]",
                Arrays.toString(GammaosEdid.autoNative(new int[] {1680, 1050}, false, false)));
        check("autoNative: 1920x1200, no product info: none", null,
                GammaosEdid.autoNative(new int[] {1920, 1200}, false, false));
        // A 21:9 2560 x 1080: Auto's size for it is its 16:9 crop, 1920 x 1080, so it keeps its native step.
        check("autoNative: 2560x1080 (Auto size 1920x1080), no product info: native", "[2560, 1080]",
                Arrays.toString(GammaosEdid.autoNative(new int[] {2560, 1080}, false, false)));
        check("autoNative: no EDID: none", null, GammaosEdid.autoNative(null, false, true));
        // review dock53: the EDID taken at connect stays for the life of the device without product info.
        check("keepFirst: a key, no product info: kept", true, GammaosEdid.keepFirst(ktcEdid.key(), false));
        check("keepFirst: no key yet: read", false, GammaosEdid.keepFirst(null, false));
        check("keepFirst: product info: read (the composer's key is used)", false,
                GammaosEdid.keepFirst(ktcEdid.key(), true));

        // An EDID with no name descriptor and no year: the key is still made.
        final GammaosEdid bare = GammaosEdid.parse(edid(0x0421, 1, fhd));
        check("EDID no name", null, bare.name);
        check("EDID no year", -1, bare.modelYear);
        check("EDID no name or year: key made", GammaosScreenArrangement.monitorKey("AAA", "1", -1, null),
                bare.key());
        check("EDID no name or year: key, as stored", "dc6aa5074cd4016e", bare.key());
        // A model year (week 0xFF) and a blank name.
        final byte[] model = edid(0x0421, 1, fhd, nameDescriptor());
        model[16] = (byte) 0xff;
        model[17] = 33;
        model[127] = (byte) (model[127] - 0xff - 33);
        final GammaosEdid modelEdid = GammaosEdid.parse(model);
        check("EDID model year", 2023, modelEdid.modelYear);
        check("EDID blank name", "", modelEdid.name);
        check("EDID empty", "null", parsed(new byte[0]));
        check("EDID null", "null", parsed(null));

        // The held mode: a trial, else the stored mode if still listed, else Auto.
        final int[] w = {1920, 2560, 1920, 3840, 1920, 1280};
        final int[] h = {1080, 1440, 1080, 2160, 1080, 720};
        final float[] r = {60f, 60f, 120f, 30f, 30f, 60f};
        final GammaosScreenArrangement.MonitorMode qhd = mode("2560x1440@60");
        final GammaosScreenArrangement.MonitorMode fhd120 = mode("1920x1080@120");
        final GammaosScreenArrangement.MonitorMode fhd30 = mode("1920x1080@30");
        check("auto", "0 auto", held(w, h, r, null, null, false));
        check("stored", "1 user", held(w, h, r, null, qhd, false));
        check("trial over stored", "2 trial", held(w, h, r, fhd120, qhd, false));
        check("stored no longer listed", "0 auto",
                held(w, h, r, null, mode("3440x1440@60"), false));
        check("trial no longer listed", "1 user",
                held(w, h, r, mode("1600x900@60"), qhd, false));
        check("stored at 59.94 Hz", "1 user", held(w, h, r, null, mode("2560x1440@59.94"), false));
        check("stored 30 Hz, docked", "4 user", held(w, h, r, null, fhd30, false));
        check("stored 30 Hz, dual screen: auto", "0 auto", held(w, h, r, null, fhd30, true));
        check("stored 4K30 without UHD", "0 auto",
                held(w, h, r, null, mode("3840x2160@30"), false));
        final GammaosScreenArrangement.Choice uhd = GammaosScreenArrangement.monitorMode(w, h, r,
                -1, null, mode("3840x2160@30"), false, true, 0, 0);
        check("stored 4K30 with UHD", "3 user", uhd.index + " " + uhd.why);
        check("dual screen, 120 Hz", "2 user", held(w, h, r, null, fhd120, true));
        // A rate kept with the old Refresh Rate chooser is a stored mode like any other: kept
        // while the monitor has it, else Auto.
        check("stored 1080p120, monitor without it: auto", "1 auto",
                held(new int[] {1280, 1920}, new int[] {720, 1080}, new float[] {60f, 60f},
                        null, fhd120, false));
        check("stored 1080p50, still offered", "1 user",
                held(new int[] {1920, 1920}, new int[] {1080, 1080}, new float[] {60f, 50f},
                        null, mode("1920x1080@50"), false));

        // What "try" refuses.
        check("try 1440p", null, refusal(w, h, r, "2560x1440@60", false, false));
        check("try DCI", "wider than 3840", refusal(w, h, r, "4096x2160@30", false, true));
        check("try 720x400", "smaller than 640x480", refusal(w, h, r, "720x400@70", false, false));
        check("try 4K without UHD",
                "3840 wide needs a build that composes it into one layer (ro.gammaos.display.uhd)",
                refusal(w, h, r, "3840x2160@30", false, false));
        check("try 4K with UHD", null, refusal(w, h, r, "3840x2160@30", false, true));
        check("try 30 Hz in dual screen", "below 50 Hz in Dual Screen",
                refusal(w, h, r, "1920x1080@30", true, false));
        check("try 30 Hz docked", null, refusal(w, h, r, "1920x1080@30", false, false));
        check("try an unlisted mode", "not one of the monitor's modes",
                refusal(w, h, r, "1920x1200@60", false, false));
        check("try an unlisted rate", "not one of the monitor's modes",
                refusal(w, h, r, "2560x1440@75", false, false));

        // What "list" shows: offered modes, largest first, then the higher rate.
        check("list", "[3, 1, 2, 0, 4, 5]", Arrays.toString(
                GammaosScreenArrangement.listOrder(w, h, r, false, true)));
        check("list without UHD", "[1, 2, 0, 4, 5]", Arrays.toString(
                GammaosScreenArrangement.listOrder(w, h, r, false, false)));
        check("list in dual screen", "[1, 2, 0, 5]", Arrays.toString(
                GammaosScreenArrangement.listOrder(w, h, r, true, false)));

        // Which modes a monitor lists at all.
        check("listed 1080p", true, GammaosScreenArrangement.listed(1920, 1080, false));
        check("listed 640x480", true, GammaosScreenArrangement.listed(640, 480, false));
        check("listed 720x400", false, GammaosScreenArrangement.listed(720, 400, false));
        check("listed DCI", false, GammaosScreenArrangement.listed(4096, 2160, true));
        check("listed 4K", false, GammaosScreenArrangement.listed(3840, 2160, false));
        check("listed 4K with UHD", true, GammaosScreenArrangement.listed(3840, 2160, true));
        check("offered 1080p50 in dual", true,
                GammaosScreenArrangement.offered(1920, 1080, 50f, true, false));
        check("offered 1080p49.95 in dual", true,
                GammaosScreenArrangement.offered(1920, 1080, 49.95f, true, false));
        check("offered 1080p25 in dual", false,
                GammaosScreenArrangement.offered(1920, 1080, 25f, true, false));
        check("offered 1080p25 in mirror", true,
                GammaosScreenArrangement.offered(1920, 1080, 25f, false, false));

        // Monitor modes as text.
        check("mode text", "2560x1440@60", mode("2560x1440@60"));
        check("mode text 59.94", "1920x1080@59.94", mode("1920x1080@59.94"));
        check("mode text 23.976", "1920x1080@23.98", mode("1920x1080@23.976"));
        check("mode text 29.9", "1920x1080@29.9", mode("1920x1080@29.90"));
        check("mode text 60.001", "1920x1080@60", mode("1920x1080@60.001"));
        check("mode try args", "1920x1080@120",
                GammaosScreenArrangement.MonitorMode.of("1920", "1080", "120"));
        check("mode bad width", null,
                GammaosScreenArrangement.MonitorMode.of("wide", "1080", "60"));
        check("mode bad rate", null,
                GammaosScreenArrangement.MonitorMode.of("1920", "1080", "NaN"));
        check("mode missing rate", null,
                GammaosScreenArrangement.MonitorMode.of("1920", "1080", null));
        check("mode zero rate", null, GammaosScreenArrangement.MonitorMode.of("1920", "1080", "0"));
        check("mode zero width", null, mode("0x1080@60"));
        check("mode no rate", null, mode("1920x1080@"));
        check("mode no size", null, mode("@60"));
        check("mode garbage", null, mode("auto"));
        check("mode null", null, mode(null));
        check("mode equals", true, mode("1920x1080@60").equals(mode("1920x1080@60.0")));
        check("mode matches 59.94", true, mode("1920x1080@60").matches(1920, 1080, 59.94f));
        check("mode matches 50", false, mode("1920x1080@60").matches(1920, 1080, 50f));
        check("prop", "2560x1440@60;user", GammaosScreenArrangement.monitorModeProp(qhd, "user"));
        check("prop no monitor", "", GammaosScreenArrangement.monitorModeProp(null, "auto"));

        // A monitor's key: its EDID, never the port; none without a PnP or product id.
        final String key = GammaosScreenArrangement.monitorKey("DEL", "41200", 2021, "DELL U2720Q");
        check("key", 16, key.length());
        check("key stable", key,
                GammaosScreenArrangement.monitorKey("DEL", "41200", 2021, "DELL U2720Q"));
        check("key other model", false, key.equals(
                GammaosScreenArrangement.monitorKey("DEL", "41201", 2021, "DELL U2720Q")));
        check("key other year", false, key.equals(
                GammaosScreenArrangement.monitorKey("DEL", "41200", 2022, "DELL U2720Q")));
        check("key without name", true,
                GammaosScreenArrangement.monitorKey("DEL", "41200", -1, null) != null);
        check("no key", null, GammaosScreenArrangement.monitorKey(null, "", 2021, "TV"));

        // The store, and its applying markers. The file's name stays too: an update reads it.
        check("store file", "gammaos_monitor_modes.txt", GammaosScreenArrangement.MODES_FILE);
        final GammaosScreenArrangement.MonitorModes store =
                GammaosScreenArrangement.MonitorModes.parse("mode 00ff 2560x1440@60\n"
                        + "mode 0a0b 1920x1080@120\n# note\nmode BAD 1920x1080@60\n"
                        + "mode 0c0d auto\napplying 0a0b\napplying\nother 1 2\n");
        check("store", "mode 00ff 2560x1440@60\nmode 0a0b 1920x1080@120\napplying 0a0b\n",
                store.format());
        check("store round trip", store.format(),
                GammaosScreenArrangement.MonitorModes.parse(store.format()).format());
        check("store empty", "", GammaosScreenArrangement.MonitorModes.parse(null).format());
        check("connect, no marker", false, store.dropIfApplying("00ff"));
        check("connect, no key", false, store.dropIfApplying(null));
        check("connect, marker left", true, store.dropIfApplying("0a0b"));
        check("marker and mode dropped, Auto skips the native step",
                "mode 00ff 2560x1440@60\nnonative 0a0b\n", store.format());

        // A marker left by an Auto mode the native step picked (no stored mode): from then on the
        // monitor's Auto skips the native step (as with an unknown native size). That keeps
        // through a reread and a forget (which clears the modes and markers only).
        final GammaosScreenArrangement.MonitorModes nativeLeft =
                GammaosScreenArrangement.MonitorModes.parse("applying 0c0d\nnonative 0e0f\n"
                        + "nonative\nnonative BAD\n");
        check("native store", "applying 0c0d\nnonative 0e0f\n", nativeLeft.format());
        check("native, connect, marker left", true, nativeLeft.dropIfApplying("0c0d"));
        check("native, connect again", false, nativeLeft.dropIfApplying("0c0d"));
        final GammaosScreenArrangement.MonitorModes nativeReread =
                GammaosScreenArrangement.MonitorModes.parse(nativeLeft.format());
        check("native, reread", "nonative 0c0d\nnonative 0e0f\n", nativeReread.format());
        check("native, skips", true, nativeReread.noNative.contains("0c0d"));
        nativeReread.modes.clear();
        nativeReread.applying.clear();
        check("native, forget keeps it", "nonative 0c0d\nnonative 0e0f\n",
                nativeReread.format());
        check("native, skipped: test 42's 1080p60", "1920x1080@60", nativeAuto(0, 0, false,
                false, "2560x1440@60", "1920x1080@120", "1920x1080@60", "1280x720@60"));

        // Connect at the stored mode, unplug within APPLYING_MS, connect again: the mode stays.
        final GammaosScreenArrangement.MonitorModes replug =
                GammaosScreenArrangement.MonitorModes.parse("mode 00ff 2560x1440@60\n");
        check("replug, connect", false, replug.dropIfApplying("00ff"));
        replug.applying.add("00ff");
        check("replug, unplugged", true, replug.unplugged("00ff"));
        check("replug, unplugged: Auto keeps the native step", 0, replug.noNative.size());
        check("replug, unplugged again", false, replug.unplugged("00ff"));
        check("replug, no key", false, replug.unplugged(null));
        final GammaosScreenArrangement.MonitorModes reread =
                GammaosScreenArrangement.MonitorModes.parse(replug.format());
        check("replug, connect again", false, reread.dropIfApplying("00ff"));
        check("replug, mode kept", "mode 00ff 2560x1440@60\n", reread.format());

        // When system_server starts: the markers the boot before left. After a clean end (a
        // reboot or power off within APPLYING_MS of a connect) they only go, and the stored mode
        // and the native step stay; after any other end each counts as a mode that didn't get
        // through.
        final GammaosScreenArrangement.MonitorModes cleanBoot =
                GammaosScreenArrangement.MonitorModes.parse("mode 00ff 2560x1440@60\n"
                        + "applying 00ff\napplying 0c0d\nnonative 0e0f\n");
        check("clean end, nothing dropped", "[]", cleanBoot.settle(true, false).toString());
        check("clean end, markers cleared", "mode 00ff 2560x1440@60\nnonative 0e0f\n",
                cleanBoot.format());
        check("clean end, then a connect", false, cleanBoot.dropIfApplying("0c0d"));
        final GammaosScreenArrangement.MonitorModes crashBoot =
                GammaosScreenArrangement.MonitorModes.parse("mode 00ff 2560x1440@60\n"
                        + "mode 0a0b 1920x1080@120\napplying 00ff\napplying 0c0d\n");
        check("other end, both dropped", "[00ff, 0c0d]",
                crashBoot.settle(false, false).toString());
        check("other end, modes and native step dropped",
                "mode 0a0b 1920x1080@120\nnonative 00ff\nnonative 0c0d\n", crashBoot.format());
        check("other end, settled once", "[]", crashBoot.settle(false, false).toString());
        check("no markers", "[]", GammaosScreenArrangement.MonitorModes.parse(
                "mode 00ff 2560x1440@60\n").settle(false, false).toString());

        // system_server dying of a Java exception known to be outside any mode counts as a clean
        // end: test 42's docked boot crash loop (AudioService, 158 restarts) must not drop the
        // stored mode or the native step. The two crashes of that loop, as logged.
        check("framework crash file", "gammaos_framework_crash",
                GammaosScreenArrangement.FRAMEWORK_CRASH_FILE);
        final Throwable brokerCrash = crash(new NullPointerException("Attempt to invoke virtual"
                + " method 'android.os.Message android.os.Handler.obtainMessage(int, int, int,"
                + " java.lang.Object)' on a null object reference"),
                "com.android.server.audio.AudioService.sendMsg",
                "com.android.server.audio.AudioService.postAccessoryPlugMediaUnmute",
                "com.android.server.audio.AudioDeviceBroker.postAccessoryPlugMediaUnmute",
                "com.android.server.audio.AudioDeviceInventory.handleDeviceConnection",
                "com.android.server.audio.AudioDeviceBroker.handleDeviceConnection",
                "com.android.server.audio.AudioDeviceBroker$BrokerHandler.handleMessage",
                "android.os.Handler.dispatchMessage", "android.os.Looper.loopOnce",
                "android.os.Looper.loop",
                "com.android.server.audio.AudioDeviceBroker$BrokerThread.run");
        final Throwable zenCrash = crash(new NullPointerException(),
                "com.android.server.audio.AudioService.onAccessoryPlugMediaUnmute",
                "com.android.server.audio.AudioService$AudioHandler.handleMessage",
                "android.os.Handler.dispatchMessage", "android.os.Looper.loop",
                "com.android.server.audio.AudioService$AudioSystemThread.run");
        check("audio broker crash: not the display", false,
                GammaosScreenArrangement.displayCrash(brokerCrash));
        check("audio handler crash: not the display", false,
                GammaosScreenArrangement.displayCrash(zenCrash));
        check("display service crash", true, GammaosScreenArrangement.displayCrash(crash(
                new IllegalStateException(), "java.util.ArrayList.get",
                "com.android.server.display.LocalDisplayAdapter$LocalDisplayDevice.applyMode",
                "android.os.Handler.dispatchMessage")));
        check("window manager's display", true, GammaosScreenArrangement.displayCrash(crash(
                new RuntimeException(),
                "com.android.server.wm.DisplayContent.updateBaseDisplayMetrics",
                "com.android.server.wm.WindowManagerService.onDisplayChanged")));
        check("a display listener", true, GammaosScreenArrangement.displayCrash(crash(
                new RuntimeException(), "com.example.Listener.onDisplayChanged",
                "android.hardware.display.DisplayManagerGlobal$DisplayListenerDelegate"
                        + ".handleMessage")));
        check("SurfaceControl", true, GammaosScreenArrangement.displayCrash(crash(
                new RuntimeException(), "android.view.SurfaceControl.setDisplayMode")));
        check("the display code only as a cause", true, GammaosScreenArrangement.displayCrash(
                crash(new RuntimeException("wrapped", crash(new IllegalArgumentException(),
                        "com.android.server.display.DisplayManagerService.setUserPreferredMode")),
                        "com.android.server.SystemServer.run")));
        check("windows, not displays", false, GammaosScreenArrangement.displayCrash(crash(
                new RuntimeException(), "com.android.server.wm.WindowState.relayout",
                "com.android.server.wm.ActivityRecord.onDisplayed")));
        check("no stack", false, GammaosScreenArrangement.displayCrash(crash(new Error())));
        final Throwable loop = crash(new RuntimeException("loop"), "a.B.c");
        final Throwable loopBack = crash(new RuntimeException("back"), "a.B.d");
        loop.initCause(loopBack);
        loopBack.initCause(loop);
        check("a cause loop ends", false, GammaosScreenArrangement.displayCrash(loop));
        check("crash line", "AudioDeviceBroker: java.lang.NullPointerException: a b",
                GammaosScreenArrangement.crashLine("AudioDeviceBroker",
                        new NullPointerException("a\nb")));
        check("crash line, at most 200", 200, GammaosScreenArrangement.crashLine("t",
                new RuntimeException(String.join("", Collections.nCopies(300, "x")))).length());
        // The audio crashes are known to be outside any mode (knownCrash); the file says so.
        check("audio broker crash: known", true, GammaosScreenArrangement.knownCrash(brokerCrash));
        check("audio handler crash: known", true, GammaosScreenArrangement.knownCrash(zenCrash));
        check("audio crash file line", true, GammaosScreenArrangement.crashFileLine(
                "AudioDeviceBroker", brokerCrash).startsWith(
                GammaosScreenArrangement.KNOWN_CRASH_TAG + "AudioDeviceBroker: "));
        final Throwable layoutCrash = crash(new IllegalStateException(),
                "com.android.server.wm.WindowState.relayout",
                "com.android.server.wm.WindowManagerService.relayoutWindow");
        check("a window crash: not known", false,
                GammaosScreenArrangement.knownCrash(layoutCrash));
        check("a window crash file line", "android.ui: java.lang.IllegalStateException",
                GammaosScreenArrangement.crashFileLine("android.ui", layoutCrash));
        check("an audio crash in the display code: not known", false,
                GammaosScreenArrangement.knownCrash(crash(new RuntimeException(),
                        "com.android.server.audio.AudioService.onDisplayChanged",
                        "com.android.server.display.DisplayManagerService.deliverDisplayEvent")));
        check("a display crash writes no file", null, GammaosScreenArrangement.crashFileLine(
                "t", crash(new RuntimeException(), "android.view.SurfaceControl.setDisplayMode")));
        // The loop: each start settles the marker the last one left after an audio crash, and
        // the connect marks the monitor again. The stored mode and the native step stay, however
        // long it loops.
        final GammaosScreenArrangement.MonitorModes audioLoop =
                GammaosScreenArrangement.MonitorModes.parse("mode 00ff 2560x1440@60\n");
        for (int restart = 0; restart < 5; restart++) {
            audioLoop.applying.add("00ff");
            audioLoop.applying.add("0c0d");
            check("audio crash loop, start " + restart + ", nothing dropped", "[]", audioLoop
                    .settle(GammaosScreenArrangement.knownCrash(brokerCrash), true).toString());
        }
        check("audio crash loop, mode and native step kept", "mode 00ff 2560x1440@60\n",
                audioLoop.format());
        // A display crash in the same place drops them, as before.
        audioLoop.applying.add("00ff");
        final Throwable voteCrash = crash(new RuntimeException(),
                "com.android.server.display.DisplayModeDirector.vote");
        check("display crash at connect, dropped", "[00ff]", audioLoop.settle(
                GammaosScreenArrangement.knownCrash(voteCrash),
                GammaosScreenArrangement.crashFileLine("t", voteCrash) != null).toString());
        // Another crash outside the display code (a window's layout): the marker is kept at most
        // CRASH_KEEPS starts in a row, then the mode is dropped as after a panic, so a mode that
        // crashes system_server with no display frame does not loop for ever.
        check("crash keeps", 2, GammaosScreenArrangement.CRASH_KEEPS);
        final GammaosScreenArrangement.MonitorModes otherLoop =
                GammaosScreenArrangement.MonitorModes.parse("mode 00ff 2560x1440@60\n");
        for (int restart = 1; restart <= GammaosScreenArrangement.CRASH_KEEPS; restart++) {
            otherLoop.applying.add("00ff");
            check("other crash, start " + restart + ", kept", "[]", otherLoop.settle(
                    GammaosScreenArrangement.knownCrash(layoutCrash), true).toString());
            check("other crash, start " + restart + ", counted",
                    "mode 00ff 2560x1440@60\ncrashkeep 00ff " + restart + "\n",
                    GammaosScreenArrangement.MonitorModes.parse(otherLoop.format()).format());
        }
        otherLoop.applying.add("00ff");
        check("other crash, one more, dropped", "[00ff]", otherLoop.settle(false, true)
                .toString());
        check("other crash, dropped and not counted", "nonative 00ff\n", otherLoop.format());
        // In a row only: a start whose boot left no marker (the mode got through), or a clean
        // end, starts the count again.
        final GammaosScreenArrangement.MonitorModes reset =
                GammaosScreenArrangement.MonitorModes.parse("mode 00ff 2560x1440@60\n"
                        + "crashkeep 00ff 2\ncrashkeep 0c0d 1\ncrashkeep 0e0f x\n"
                        + "crashkeep 0e0f 0\n");
        check("crash counts read", "mode 00ff 2560x1440@60\ncrashkeep 00ff 2\n"
                + "crashkeep 0c0d 1\n", reset.format());
        reset.applying.add("0c0d");
        check("no marker for 00ff: its count goes", "[]", reset.settle(false, true).toString());
        check("0c0d counted on", "mode 00ff 2560x1440@60\ncrashkeep 0c0d 2\n",
                reset.format());
        reset.applying.add("0c0d");
        check("clean end: counts go", "[]", reset.settle(true, false).toString());
        check("clean end: nothing counted", "mode 00ff 2560x1440@60\n", reset.format());

        // How the boot before ended (CLEAN_END_FILE, init's shutdown trigger): clean only when no
        // power-button hold started the shutdown. The hold out of a stuck console or a monitor
        // with no picture ("power_hold=1") drops the marked modes like a crash.
        check("end: clean", true, GammaosScreenArrangement.isCleanEnd("power_hold=0"));
        check("end: clean, newline", true, GammaosScreenArrangement.isCleanEnd("power_hold=0\n"));
        check("end: power held", false, GammaosScreenArrangement.isCleanEnd("power_hold=1"));
        check("end: no file", false, GammaosScreenArrangement.isCleanEnd(null));
        check("end: empty file", false, GammaosScreenArrangement.isCleanEnd(""));
        check("end: round 1's mark", false, GammaosScreenArrangement.isCleanEnd("1"));
        final GammaosScreenArrangement.MonitorModes heldBoot =
                GammaosScreenArrangement.MonitorModes.parse("mode 00ff 2560x1440@60\n"
                        + "applying 00ff\n");
        // No framework crash file either: the hold is not a crash outside the display code.
        check("power held, dropped", "[00ff]", heldBoot.settle(
                GammaosScreenArrangement.isCleanEnd("power_hold=1"), false).toString());
        check("power held, mode and native step dropped", "nonative 00ff\n", heldBoot.format());
        // A hold while system_server was down after a crash outside the display code, before its
        // next start took FRAMEWORK_CRASH_FILE: that crash's rule applies, as
        // DisplayManagerService's settle(cleanEnd || knownCrash, crash != null) gives it. The
        // audio crash keeps the mode; another counts as one of the CRASH_KEEPS.
        final GammaosScreenArrangement.MonitorModes heldAudio =
                GammaosScreenArrangement.MonitorModes.parse("mode 00ff 2560x1440@60\n"
                        + "applying 00ff\n");
        check("power held after the audio crash, kept", "[]", heldAudio.settle(
                GammaosScreenArrangement.isCleanEnd("power_hold=1")
                        || GammaosScreenArrangement.knownCrash(brokerCrash), true).toString());
        check("power held after the audio crash, nothing counted", "mode 00ff 2560x1440@60\n",
                heldAudio.format());
        final GammaosScreenArrangement.MonitorModes heldOther =
                GammaosScreenArrangement.MonitorModes.parse("mode 00ff 2560x1440@60\n"
                        + "applying 00ff\n");
        check("power held after another crash, kept", "[]", heldOther.settle(
                GammaosScreenArrangement.isCleanEnd("power_hold=1")
                        || GammaosScreenArrangement.knownCrash(layoutCrash), true).toString());
        check("power held after another crash, counted",
                "mode 00ff 2560x1440@60\ncrashkeep 00ff 1\n", heldOther.format());

        // The marker goes APPLYING_MS after the stored mode is first active with no trial.
        final long ms = GammaosScreenArrangement.APPLYING_MS;
        final GammaosScreenArrangement.Applying applying =
                new GammaosScreenArrangement.Applying("00ff");
        check("applying, not at it yet", -1L, applying.update(false, 1000));
        check("applying, at it", ms, applying.update(true, 30000));
        check("applying, still timing", ms - 5000, applying.update(true, 35000));
        check("applying, trial", -1L, applying.update(false, 36000));
        check("applying, back from the trial", ms, applying.update(true, 40000));
        check("applying, not yet", 1L, applying.update(true, 40000 + ms - 1));
        check("applying, done", 0L, applying.update(true, 40000 + ms));

        // A monitor's density follows its resolution.
        check("1080p", 213, GammaosScreenArrangement.monitorDensity(213.33f, 1920, 1080));
        check("720p", 142, GammaosScreenArrangement.monitorDensity(213.33f, 1280, 720));
        check("1440p ultrawide", 284, GammaosScreenArrangement.monitorDensity(213.33f, 3440, 1440));
        check("4K", 427, GammaosScreenArrangement.monitorDensity(213.33f, 3840, 2160));
        check("portrait", 213, GammaosScreenArrangement.monitorDensity(213.33f, 1080, 1920));
        check("no mode", 213, GammaosScreenArrangement.monitorDensity(213.33f, 0, 0));

        // The old external display modes, cleared with the panel as display 0. External as Primary
        // was on by default from build.prop, with no property set: any forced size goes, once.
        final Map<String, String> props = new HashMap<>();
        check("nothing set, first time", "[] true", oldModes(props, true));
        check("monitor is display 0", "[] false", oldModes(props, false));
        props.put("persist.gammaos.ext.cleared", "1");
        check("nothing set, done before", "[] false", oldModes(props, true));
        props.put("persist.gammaos.ext.mirror_resize", "true");
        props.put("persist.gammaos.ext.force_mirror", "false");
        props.put("persist.gammaos.ext.half_4k", "");
        check("mirror_resize on",
                "[persist.gammaos.ext.mirror_resize, persist.gammaos.ext.force_mirror] true",
                oldModes(props, true));
        check("monitor is display 0, mode on", "[] false", oldModes(props, false));
        props.clear();
        props.put("persist.gammaos.ext.cleared", "1");
        props.put("persist.gammaos.ext.primary", "1");
        check("primary on", "[persist.gammaos.ext.primary] true", oldModes(props, true));
        props.put("persist.gammaos.ext.primary", "0");
        props.put("persist.gammaos.ext.forced_default", "1");
        props.put("persist.gammaos.nano.ext_ask", "1");
        check("only set, not on",
                "[persist.gammaos.ext.primary, persist.gammaos.ext.forced_default, "
                        + "persist.gammaos.nano.ext_ask] false",
                oldModes(props, true));

        if (sFailures > 0) {
            System.out.println(sFailures + " failed");
            System.exit(1);
        }
        System.out.println("GammaosScreenArrangementCheck: all passed, " + sChecks + " checks");
    }

    private static int autoMode(int[] widths, int[] heights, float[] rates, int atConnect) {
        return GammaosScreenArrangement.autoMode(widths, heights, rates, atConnect, false, false);
    }

    private static GammaosScreenArrangement.MonitorMode mode(String value) {
        return GammaosScreenArrangement.MonitorMode.parse(value);
    }

    private static String held(int[] widths, int[] heights, float[] rates,
            GammaosScreenArrangement.MonitorMode trial, GammaosScreenArrangement.MonitorMode stored,
            boolean dual) {
        return held(widths, heights, rates, trial, stored, dual, 0, 0);
    }

    private static String held(int[] widths, int[] heights, float[] rates,
            GammaosScreenArrangement.MonitorMode trial, GammaosScreenArrangement.MonitorMode stored,
            boolean dual, int nativeWidth, int nativeHeight) {
        final GammaosScreenArrangement.Choice c = GammaosScreenArrangement.monitorMode(widths,
                heights, rates, -1, trial, stored, dual, false, nativeWidth, nativeHeight);
        return c.index + " " + c.why;
    }

    /**
     * Auto on a monitor of native size nw x nh (0 for unknown), the modes given as WxH@HZ: the
     * mode it picks, as given, or "none".
     */
    private static String nativeAuto(int nw, int nh, boolean dual, boolean uhd, String... modes) {
        final int[] widths = new int[modes.length];
        final int[] heights = new int[modes.length];
        final float[] rates = new float[modes.length];
        for (int i = 0; i < modes.length; i++) {
            final GammaosScreenArrangement.MonitorMode m = mode(modes[i]);
            widths[i] = m.width;
            heights[i] = m.height;
            rates[i] = m.hz;
        }
        final int i = GammaosScreenArrangement.autoMode(widths, heights, rates, -1, dual, uhd, nw,
                nh);
        return i < 0 ? "none" : modes[i];
    }

    private static String size(int[] s) {
        return s == null ? "null" : s[0] + "x" + s[1];
    }

    private static byte[] hex(String... parts) {
        final String s = String.join("", parts);
        final byte[] out = new byte[s.length() / 2];
        for (int i = 0; i < out.length; i++) {
            out[i] = (byte) Integer.parseInt(s.substring(2 * i, 2 * i + 2), 16);
        }
        return out;
    }

    /** A detailed timing descriptor: the pixel clock in 10 kHz, active and blanking sizes. */
    private static byte[] dtd(int clock, int ha, int hb, int va, int vb, boolean interlaced) {
        final byte[] d = new byte[18];
        d[0] = (byte) clock;
        d[1] = (byte) (clock >> 8);
        d[2] = (byte) ha;
        d[3] = (byte) hb;
        d[4] = (byte) ((ha >> 8) << 4 | (hb >> 8));
        d[5] = (byte) va;
        d[6] = (byte) vb;
        d[7] = (byte) ((va >> 8) << 4 | (vb >> 8));
        d[17] = (byte) (interlaced ? 0x98 : 0x18);
        return d;
    }

    /** A display descriptor (a monitor name): no timing. */
    private static byte[] nameDescriptor() {
        final byte[] d = new byte[18];
        d[3] = (byte) 0xfc;
        for (int i = 5; i < 18; i++) d[i] = ' ';
        return d;
    }

    /** A base EDID block from maker bytes 8 and 9, a product code and up to four descriptors. */
    private static byte[] edid(int maker, int product, byte[]... descriptors) {
        final byte[] e = new byte[128];
        for (int i = 1; i < 7; i++) e[i] = (byte) 0xff;
        e[8] = (byte) (maker >> 8);
        e[9] = (byte) maker;
        e[10] = (byte) product;
        e[11] = (byte) (product >> 8);
        e[18] = 1;
        e[19] = 4;
        for (int i = 0; i < descriptors.length; i++) {
            System.arraycopy(descriptors[i], 0, e, 54 + 18 * i, 18);
        }
        int sum = 0;
        for (int i = 0; i < 127; i++) sum += e[i] & 0xff;
        e[127] = (byte) (-sum);
        return e;
    }

    private static String parsed(byte[] data) {
        final GammaosEdid e = GammaosEdid.parse(data);
        if (e == null) return "null";
        return e.pnpId + " " + e.productId + " " + e.width + "x" + e.height + "@"
                + Math.round(e.hz * 100f) / 100f;
    }

    private static String refusal(int[] widths, int[] heights, float[] rates, String m,
            boolean dual, boolean uhd) {
        return GammaosScreenArrangement.tryRefusal(widths, heights, rates, mode(m), dual, uhd);
    }

    private static String oldModes(Map<String, String> props, boolean panelIsDisplay0) {
        final GammaosScreenArrangement.OldModes m =
                GammaosScreenArrangement.oldModes(props, panelIsDisplay0);
        return m.clear + " " + m.clearForcedSize;
    }
}
