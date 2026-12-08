"""Switching to Dual Screen over a game keeps the game running, and an empty pacesetter doesn't flood
the log (test 43, item dualswitch). Docked -> Dual Screen over hakuX added the panel as display 3;
its "displayAdded" home start was moved to the nano target (display 0), whose exit path took a BACK
armed pending_exit for the game's exit and force-stopped it. Nano then dismissed its Quick Menu onto
the dead game, and SurfaceFlinger logged "Invalid present fence" for every frame of the empty
monitor. The home-start decisions run on the host, compiled from the methods the patch adds to
RootWindowContainer; the rest reads the patch's sections.
"""
import os
import re
import tempfile

from tests import util
from tests.unit import test_dual_screen as dual

REL_RWC = dual.REL_RWC
REL_SF = dual.REL_SF
REL_SF_H = "frameworks/native/services/surfaceflinger/SurfaceFlinger.h"
REL_OVERLAY = dual.NANO + "NanoMenuOverlay.cpp"

# The home-start decisions with stand-ins for what they read: the display ids, ActivityRecord and Task.
HARNESS = """
import java.lang.annotation.*;
import java.util.ArrayList;
import java.util.List;
import java.util.function.Predicate;

@Retention(RetentionPolicy.SOURCE) @interface Nullable {}

class Task {
    final List<ActivityRecord> activities = new ArrayList<>();   // top to bottom
    ActivityRecord getActivity(Predicate<ActivityRecord> callback) {
        for (ActivityRecord r : activities) {
            if (callback.test(r)) return r;
        }
        return null;
    }
}

class ActivityRecord {
    final String packageName;
    final boolean finishing;
    Task task;
    ActivityRecord(String packageName, boolean finishing) {
        this.packageName = packageName;
        this.finishing = finishing;
    }
    Task getTask() {
        return task;
    }
}

public class DualSwitchCheck {
    static final int INVALID_DISPLAY = -1;
    static final int DEFAULT_DISPLAY = 0;
    static int failures = 0;

    /** A task holding ACTIVITIES, top first; returns the top one. */
    static ActivityRecord task(ActivityRecord... activities) {
        Task t = new Task();
        for (ActivityRecord r : activities) {
            r.task = t;
            t.activities.add(r);
        }
        return activities[0];
    }

    static void check(String name, boolean got, boolean want) {
        if (got != want) {
            failures++;
            System.out.println("FAIL " + name + ": got " + got + ", want " + want);
        }
    }

%(methods)s

    public static void main(String[] args) {
        // Dual Screen's second screen added (a switch, a swap, a plug-in): it stays on its display.
        check("display added", gammaosRedirectsHomeStart(3, 3, 0, false), false);
        // startHomeOnAllDisplays at boot: the second screen stays; display 0 is the target already.
        check("boot, second screen", gammaosRedirectsHomeStart(3, 3, 0, false), false);
        check("boot, display 0", gammaosRedirectsHomeStart(0, 0, 0, false), false);
        // A start for the default display goes to a target elsewhere (two panels: the top one).
        check("default display", gammaosRedirectsHomeStart(0, 0, 2, false), true);
        // No display named: it resolved to the focused display, and goes to the target.
        check("no display named", gammaosRedirectsHomeStart(-1, 3, 0, false), true);
        // A Home press goes to the target from any display, as before.
        check("home press", gammaosRedirectsHomeStart(3, 3, 0, true), true);
        check("home press on the target", gammaosRedirectsHomeStart(0, 0, 0, true), false);
        // A monitor added beside two panels stays on its display.
        check("monitor beside two panels", gammaosRedirectsHomeStart(4, 4, 2, false), false);

        ActivityRecord game = new ActivityRecord("com.rfandango.haku_x", false);
        // The game still on top: no exit, whatever pending_exit says.
        check("game on top", gammaosNanoAppStillOnTop(game, "com.rfandango.haku_x", ""), true);
        check("game on top, no rom read", gammaosNanoAppStillOnTop(game, "com.rfandango.haku_x", null), true);
        // A Home press passes no top: the exit runs.
        check("home press exits", gammaosNanoAppStillOnTop(null, "com.rfandango.haku_x", ""), false);
        // The game finishing (BACK, ESC): the exit runs.
        check("game finishing", gammaosNanoAppStillOnTop(
                new ActivityRecord("com.rfandango.haku_x", true), "com.rfandango.haku_x", ""), false);
        // Another app on top, no launched app, or a new game asked for: as before.
        check("other app on top", gammaosNanoAppStillOnTop(
                new ActivityRecord("com.gammaos.shadercontrol", false), "com.rfandango.haku_x", ""), false);
        check("no launched app", gammaosNanoAppStillOnTop(game, "", ""), false);
        check("no launch_app read", gammaosNanoAppStillOnTop(game, null, ""), false);
        check("new game asked for", gammaosNanoAppStillOnTop(game, "com.rfandango.haku_x", "/sdcard/x.iso"),
                false);
        // An activity the game opened in its own task (a file picker) is on top: the game still runs.
        check("picker in the game's task", gammaosNanoAppStillOnTop(task(
                new ActivityRecord("com.android.documentsui", false),
                new ActivityRecord("com.rfandango.haku_x", false)), "com.rfandango.haku_x", ""), true);
        // The same with the game finishing under it: the exit runs.
        check("picker over a finishing game", gammaosNanoAppStillOnTop(task(
                new ActivityRecord("com.android.documentsui", false),
                new ActivityRecord("com.rfandango.haku_x", true)), "com.rfandango.haku_x", ""), false);
        // Another app in its own task on top (the game's task below it): as before, the exit runs.
        check("other app's own task on top", gammaosNanoAppStillOnTop(task(
                new ActivityRecord("com.gammaos.shadercontrol", false)), "com.rfandango.haku_x", ""), false);
        // The picker case with a new game asked for: as before.
        check("picker, new game asked for", gammaosNanoAppStillOnTop(task(
                new ActivityRecord("com.android.documentsui", false),
                new ActivityRecord("com.rfandango.haku_x", false)), "com.rfandango.haku_x", "/sdcard/x.iso"),
                false);
        System.out.println(failures == 0 ? "all passed" : failures + " failed");
        System.exit(failures == 0 ? 0 : 1);
    }
}
"""


def method(text, signature):
    """The Java method in TEXT whose declaration starts with SIGNATURE, up to its closing brace."""
    start = text.index(signature)
    return text[start:text.index("\n    }\n", start) + len("\n    }\n")]


class Sections(dual.Sections):
    def rwc(self):
        return self.left(REL_RWC)


class HomeStarts(Sections):
    def test_decisions(self):
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts")
        rwc = self.rwc()
        methods = "\n".join(method(rwc, sig) for sig in (
            "    static boolean gammaosRedirectsHomeStart(",
            "    static boolean gammaosNanoAppStillOnTop("))
        work = tempfile.mkdtemp(prefix="thimsy-dualswitch-")
        try:
            src = os.path.join(work, "DualSwitchCheck.java")
            with open(src, "w", encoding="utf-8") as f:
                f.write(HARNESS % {"methods": methods})
            classes = os.path.join(work, "classes")
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", classes, src],
                                   timeout=300))
            proc = self.assertOk(util.run([java, "-cp", classes, "DualSwitchCheck"]))
            self.assertIn("all passed", proc.stdout)
        finally:
            util.rmtree(work)

    def test_start_home_on_display_moves_only_what_the_decision_says(self):
        rwc = self.rwc()
        # The display asked for is kept before INVALID_DISPLAY resolves to the focused one.
        self.assertRegex(rwc, r"boolean fromHomeKey\) \{\n\s*final int requestedDisplayId = displayId;\n"
                              r"\s*// Fallback to top focused display[^\n]*\n"
                              r"\s*if \(displayId == INVALID_DISPLAY\) \{")
        self.assertRegex(rwc, r"final int nanoTarget = getNanoTargetDisplayId\(nanoApp\);\n"
                              r"\s*if \(gammaosRedirectsHomeStart\(requestedDisplayId, displayId, nanoTarget, "
                              r"fromHomeKey\)\n\s*&& getDisplayContent\(nanoTarget\) != null\) \{\n"
                              r"\s*Slog\.i\(TAG, \"GammaOS Nano: redirecting startHomeOnDisplay from \"")
        self.assertNotIn("nanoTarget != displayId", rwc)

    def test_pending_exit_needs_the_game_gone_or_a_home_press(self):
        rwc = self.rwc()
        start = rwc.index('"sys.gammaos.nano.launch_intent", "");\n'
                          '                // GammaOS Nano: the game still in the top task is no exit')
        part = rwc[start:rwc.index('Slog.i(TAG, "GammaOS Nano: pending_exit set, immediate cleanup");', start)]
        # A Home press passes no top; otherwise the target's top running activity.
        self.assertIn("final ActivityRecord nanoTop = fromHomeKey ? null\n"
                      "                        : taskDisplayArea.topRunningActivity();", part)
        # After the new-launch case, before the cleanup, and it returns: the game stays.
        self.assertRegex(part, r'if \("file"\.equals\(pendingIntent\)\) \{\n(?:\s*[^\n]*\n){5}'
                               r"\s*\} else if \(gammaosNanoAppStillOnTop\(nanoTop, "
                               r"android\.os\.SystemProperties\.get\(\n"
                               r'\s*"sys\.gammaos\.nano\.launch_app", ""\), getNanoLaunchRom\(\)\)\) \{\n'
                               r"(?:\s*[^\n]*\n){3}\s*return true;\n\s*\} else \{\n\s*$")
        self.assertIn('"GammaOS Nano: pending_exit set but the game runs on display "', part)
        # The flag is left armed for the exit that follows: the guard sets no property.
        guard = part[part.index("} else if (gammaosNanoAppStillOnTop("):]
        self.assertNotIn("SystemProperties.set(", guard)


class Overlay(Sections):
    def test_back_over_a_gone_app_keeps_the_launcher(self):
        o = self.left(REL_OVERLAY)
        # The same flip Quit makes: launcher mode with its presentation state, the paused app forgotten.
        # Whatever the raise held is let go first (an app Nano didn't launch never sets app_launched):
        # GamePause's abandon after the app has gone, which on Android still thaws an appctl freeze
        # (W34-1, the firmware's appctl driver in place of nano-144's overlayPauseApp(false)).
        at = o.index("void NanoMenu::overlayStayAsLauncher(const char* why) {")
        part = o[at:o.index("\n}\n", at)]
        self.assertIn("overlaypause::releaseCall(overlayGameRelease(), false, false, false);", part)
        self.assertLess(part.index("overlayPauseRelease(release);"), part.index("mOverlayPausedPkg.clear();"))
        for line in ("mOverlayPausedPkg.clear();", "unlink(kOverlayFrozenMarker);", "mOverlayWallpaper = true;",
                     "overlayApplyPresentMode();", "esdeReturnHome();",
                     'property_set("sys.gammaos.nano.show_overlay", "1");'):
            self.assertIn(line, part)
        self.assertNotIn("overlayHide();", part)
        self.assertNotIn('"sys.gammaos.nano.show_overlay", "0"', part)
        # Whether there is an app to return to is NanoFocus.h's rule (test 47: never onto the home, nor
        # with no task left), from the overlay's own state and fg_pkg.
        at = o.index("bool NanoMenu::overlayAppToReturnTo() const {")
        rule = o[at:o.index("\n}\n", at)]
        for line in ("in.asLauncher = mOverlayWallpaper;", "in.raisePkg = mRaiseFocus.pkg;",
                     'in.fgPkg = android::base::GetProperty("sys.gammaos.gamepad.fg_pkg", "");',
                     "in.fgPublished = overlayFgPublished();", "return nanofocus::appToReturnTo(in);"):
            self.assertIn(line, rule)
        # In overlayResume: after the launcher-mode no-op, before the dismiss.
        guard = ('    if (mOverlayShown && property_get_bool("persist.gammaos.nano.overlay_home", false) &&\n'
                 "        !overlayAppToReturnTo()) {\n"
                 '        overlayStayAsLauncher("resume");\n'
                 "        return;\n"
                 "    }\n")
        self.assertEqual(o.count(guard), 1)
        self.assertRegex(o, r'ALOGI\("overlay: resume ignored \(launcher mode, nothing to return to\)"\);\n'
                            r"\s*return;\n\s*\}\n(?:\s*//[^\n]*\n){7}" + re.escape(guard)
                            + r"\s*// Back / power at the XMB top level: dismiss the overlay and let the running\n"
                              r"\s*// app take input again\.\n"
                              r'\s*property_set\("sys\.gammaos\.nano\.show_overlay", "0"\);')
        # A cleared show_overlay never lowers the home onto nothing either: the render loop's hide.
        self.assertRegex(o, r"\} else if \(!want && mOverlayShown && !mOverlayLaunchPending &&\n"
                            r'\s*property_get_bool\("persist\.gammaos\.nano\.overlay_home", false\) && '
                            r"!overlayAppToReturnTo\(\)\) \{\n(?:\s*//[^\n]*\n){3}"
                            r'\s*overlayStayAsLauncher\("hide asked"\);\n\s*\} else if \(!want && mOverlayShown\) \{')


class SurfaceFlinger(Sections):
    def test_a_frame_with_no_present_fence_is_not_tracked(self):
        sf = self.left(REL_SF)
        # The tracker gets only valid fences; a run of unfenced frames is logged once, and its end once.
        self.assertEqual(sf.count("mPresentLatencyTracker.trackPendingFrame("), 1)
        self.assertRegex(sf, r"TimePoint::fromNs\(mCompositionEngine->getLastFrameRefreshTimestamp\(\)\);\n"
                             r"(?:\s*//[^\n]*\n){8}\s*Duration presentLatency = Duration::zero\(\);\n"
                             r"\s*if \(!getHwComposer\(\)\.hasCapability\(Capability::PRESENT_FENCE_IS_NOT_RELIABLE\)\) \{\n"
                             r"\s*constexpr uint32_t kGammaUnfencedLog = (\d+);\n"
                             r"\s*if \(mGammaUnfencedDisplay != pacesetterId\) \{[^\n]*\n"
                             r"\s*mGammaUnfencedDisplay = pacesetterId;\n\s*mGammaUnfencedFrames = 0;\n\s*\}\n"
                             r"\s*if \(pacesetterPresentFenceTime->isValid\(\)\) \{\n(?:\s*[^\n]*\n){4}"
                             r"\s*mGammaUnfencedFrames = 0;\n\s*presentLatency =\n"
                             r"\s*mPresentLatencyTracker\.trackPendingFrame\(compositeTime, "
                             r"pacesetterPresentFenceTime\);\n"
                             r"\s*\} else if \(mGammaUnfencedFrames < UINT32_MAX && "
                             r"\+\+mGammaUnfencedFrames == kGammaUnfencedLog\) \{")
        n = int(re.search(r"constexpr uint32_t kGammaUnfencedLog = (\d+);", sf).group(1))
        # More than a game's first frames (13 at test 43), at most a second at 120 Hz.
        self.assertGreater(n, 13)
        self.assertLessEqual(n, 120)
        h = self.left(REL_SF_H)
        self.assertIn("uint32_t mGammaUnfencedFrames GUARDED_BY(kMainThreadContext) = 0;", h)
        # The count starts again for a new pacesetter, so "presents again" names the right display.
        self.assertIn("std::optional<PhysicalDisplayId> mGammaUnfencedDisplay GUARDED_BY(kMainThreadContext);", h)

    def test_a_dock_notice_on_the_panel_is_arranged_as_mirror_mode(self):
        # Item docknotice2 (build 44): docked, Nano asks for the panel to show a dock notice on.
        # system_server then arranges the screens as in mirror mode (LogicalDisplayMapper, through
        # GammaosScreenArrangement.arrangedMode), and SurfaceFlinger follows what it applied
        # (sys.gammaos.display.arranged, review44 round 1), the asks only before it published one: the
        # panel takes the active display back, and a monitor still on shows the panel's frame.
        sf = self.left(REL_SF)
        self.assertIn('static bool gammaMirrorArranged() {\n'
                      '    const std::string arranged = base::GetProperty("sys.gammaos.display.arranged"s, ""s);\n'
                      '    if (!arranged.empty()) return arranged == "mirror";\n'
                      '    const std::string mode = base::GetProperty("persist.gammaos.display.mode"s, ""s);\n'
                      '    return mode == "mirror" ||\n'
                      '            (mode != "dual" && base::GetProperty("sys.gammaos.display.panel_notice"s, ""s) == "1");\n'
                      '}', sf)
        self.assertNotIn('GetProperty("persist.gammaos.display.mode"s, ""s) == "mirror"', sf)
        self.assertNotIn('GetProperty("persist.gammaos.display.mode"s, ""s) != "mirror"', sf)
        self.assertIn("    if (gammaMirrorArranged()) return false;\n", sf)   # no monitor pacesetter
        self.assertIn("!gammaIsMonitor(*idOpt) || !gammaMirrorArranged()) {", sf)   # the mirror's frame
        ldm = self.left(dual.REL_LDM)
        self.assertEqual(ldm.count("gammaosModeValue()"), 3)   # the arrange, the mode watch, the method
        self.assertIn('GammaosScreenArrangement.PANEL_NOTICE_PROP, ""));', ldm)
        # LogicalDisplayMapper publishes what it applied, after every layout update and mode watch.
        self.assertIn("SystemProperties.set(GammaosScreenArrangement.ARRANGED_PROP, arranged);", ldm)
        self.assertIn("                    // What is applied now (ARRANGED_PROP), also when nothing had to move.\n"
                      "                    gammaosPublishSecondLocked();\n", ldm)
        java = self.left(dual.SERVER + "display/GammaosScreenArrangement.java")
        self.assertIn('static final String PANEL_NOTICE_PROP = "sys.gammaos.display.panel_notice";', java)
        self.assertIn('static final String ARRANGED_PROP = "sys.gammaos.display.arranged";', java)
        nano = self.left("frameworks/base/cmds/gammaos-nano/NanoDisplayTarget.h")
        self.assertIn('constexpr const char* kPanelNoticeProp = "sys.gammaos.display.panel_notice";', nano)
        self.assertIn('constexpr const char* kArrangedProp = "sys.gammaos.display.arranged";', nano)

    def test_no_power_mode_warning_for_the_panel_beside_a_monitor(self):
        self.assertIn("activeDisplay->isPoweredOn() && !gammaIsMonitor(activeDisplay->getPhysicalId()),\n"
                      '             "Trying to change power mode on inactive display without powering off '
                      'active display");', self.left(REL_SF))

    def test_the_monitor_stays_active_when_the_panel_comes_on(self):
        # Unchanged: a panel powered on beside an active monitor in Dual Screen doesn't take the
        # active display (the pacesetter) unless the monitor is off, gone, or mirror mode takes it back.
        sf = self.added(REL_SF)
        self.assertIn('display->getLayerStack() == activeDisplay->getLayerStack() &&\n'
                      '                gammaMirrorArranged();', sf)
        self.assertIn("(!activeDisplay || !activeDisplay->isPoweredOn() || mGammaActiveDisplayRemoved ||\n"
                      "             gammaTakeOver || gammaTakeBack)) {", sf)
