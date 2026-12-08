"""Dual screen mode has one IME owner (build 44, item imeloop). Both screens keep a focused window,
and Thimsy let the focused windows of both be the IME client. InputMethodManagerService serves one
client: each app took the keyboard back as soon as it was deactivated, about a thousand times a
second, and both main threads starved (the game's input ran up to 71 s late, the panel's app froze).

Now only the screen that owns the IME lets its focused window in (GammaosImeOwner, used by
WindowManagerService.hasInputMethodClientFocus). A touch, a window gaining focus and a Controller
Focus change move the owner; a restart IMMS caused never does. The owner's decisions run on the host,
compiled from the file the patch creates, with a model of IMMS and its clients that loops with the
old rule and settles with the new one. The rest reads the patch's sections.
"""
import os
import re
import tempfile

from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_screen_arrangement as arrangement

SERVER = dual.SERVER
REL_OWNER = SERVER + "wm/GammaosImeOwner.java"
REL_WMS = dual.REL_WMS
REL_RWC = dual.REL_RWC
REL_DC = dual.REL_DC
REL_IMMI = SERVER + "inputmethod/InputMethodManagerInternal.java"
REL_IMMS = SERVER + "inputmethod/InputMethodManagerService.java"

# The decisions, and a model of IMMS with two clients: RetroArch on the main screen (display 0) and
# Brave on the panel (display 3). As in InputMethodManager, a client deactivated while its window
# keeps focus starts input again, an activation restarts it only after a deactivation, and an unbind
# restarts it only while it is active. An accepted start from another client makes it the current
# one: IMMS deactivates and unbinds the old client and activates the new one.
HARNESS = """
package com.android.server.wm;

import java.util.ArrayDeque;

public class ImeOwnerCheck {
    static int failures = 0;

    static void check(String name, Object got, Object want) {
        if (!String.valueOf(got).equals(String.valueOf(want))) {
            failures++;
            System.out.println("FAIL " + name + ": got " + got + ", want " + want);
        }
    }

    static final class Client {
        final String name;
        final int display;
        boolean active;
        boolean restartPending;
        Client(String name, int display) {
            this.name = name;
            this.display = display;
        }
    }

    static final int DEACTIVATE = 0, ACTIVATE = 1, UNBIND = 2;
    static final int SECOND = 3;

    /** IMMS and its two clients. OLD_RULE: both focused windows pass, as before. */
    static final class Model {
        final boolean oldRule;
        final Client game = new Client("RetroArch", GammaosImeOwner.MAIN);
        final Client panel = new Client("Brave", SECOND);
        final ArrayDeque<Object[]> queue = new ArrayDeque<>();
        Client cur;
        int owner = GammaosImeOwner.NONE;
        int switches;
        int refused;

        Model(boolean oldRule) {
            this.oldRule = oldRule;
        }

        boolean passes(Client c) {
            if (oldRule) return true;
            return c.display == GammaosImeOwner.imeDisplay(owner, true, GammaosImeOwner.MAIN);
        }

        void start(Client c) {
            if (!passes(c)) {
                refused++;   // INVALID_DISPLAY_ID: the client does not retry
                return;
            }
            c.restartPending = false;
            if (cur == c) return;
            final Client old = cur;
            cur = c;
            switches++;
            if (old != null) {
                queue.add(new Object[] {old, DEACTIVATE});
                queue.add(new Object[] {old, UNBIND});
            }
            queue.add(new Object[] {c, ACTIVATE});
        }

        /** scheduleStartInputIfNecessary: setActive(false), then setActive(true). */
        void restartAgain(Client c) {
            if (c == cur) return;
            queue.add(new Object[] {c, DEACTIVATE});
            queue.add(new Object[] {c, ACTIVATE});
        }

        /** Delivers up to MAX messages; returns how many were left. */
        int run(int max) {
            for (int i = 0; i < max && !queue.isEmpty(); i++) {
                final Object[] m = queue.poll();
                final Client c = (Client) m[0];
                switch ((Integer) m[1]) {
                    case DEACTIVATE:
                        c.active = false;
                        c.restartPending = true;
                        start(c);   // its window kept focus: DEACTIVATED_BY_IMMS
                        break;
                    case ACTIVATE:
                        c.active = true;
                        if (c.restartPending) start(c);   // ACTIVATED_BY_IMMS
                        break;
                    case UNBIND:
                        if (c.active) start(c);   // UNBOUND_FROM_IMMS
                        break;
                }
            }
            return queue.size();
        }
    }

    public static void main(String[] args) {
        // Focus passes. Outside dual screen mode there is no owner.
        check("no second screen", GammaosImeOwner.afterFocusPass(SECOND, false, false, -1, true, false),
                GammaosImeOwner.NONE);
        check("focus on the second screen", GammaosImeOwner.afterFocusPass(
                GammaosImeOwner.NONE, true, false, SECOND, false, true), SECOND);
        check("focus on the main screen", GammaosImeOwner.afterFocusPass(
                SECOND, true, false, SECOND, true, false), GammaosImeOwner.MAIN);
        check("both in one pass: the main screen", GammaosImeOwner.afterFocusPass(
                SECOND, true, false, SECOND, true, true), GammaosImeOwner.MAIN);
        check("no focus change keeps the owner", GammaosImeOwner.afterFocusPass(
                SECOND, true, false, SECOND, false, false), SECOND);
        check("a new second screen starts from the main", GammaosImeOwner.afterFocusPass(
                SECOND, true, true, SECOND, false, false), GammaosImeOwner.NONE);
        check("a new second screen with a focus there", GammaosImeOwner.afterFocusPass(
                GammaosImeOwner.NONE, true, true, SECOND, false, true), SECOND);

        // A touch or Controller Focus: only onto the main or second screen, with a focused window.
        check("touch on the panel", GammaosImeOwner.afterUserAction(
                GammaosImeOwner.NONE, true, SECOND, true, true), SECOND);
        check("touch on the main screen", GammaosImeOwner.afterUserAction(
                SECOND, true, GammaosImeOwner.MAIN, true, true), GammaosImeOwner.MAIN);
        check("touch where nothing is focused", GammaosImeOwner.afterUserAction(
                GammaosImeOwner.MAIN, true, SECOND, true, false), GammaosImeOwner.MAIN);
        check("touch on another display", GammaosImeOwner.afterUserAction(
                GammaosImeOwner.MAIN, true, 5, false, true), GammaosImeOwner.MAIN);
        check("touch outside dual screen mode", GammaosImeOwner.afterUserAction(
                GammaosImeOwner.NONE, false, SECOND, true, true), GammaosImeOwner.NONE);
        check("touch matters on another screen", GammaosImeOwner.touchMatters(true, 0, SECOND), true);
        check("touch on the owner is skipped", GammaosImeOwner.touchMatters(true, SECOND, SECOND), false);
        check("touch outside dual screen mode is skipped",
                GammaosImeOwner.touchMatters(false, GammaosImeOwner.NONE, 0), false);

        // Controller Focus (sys.gammaos.display.controller).
        check("held on the second screen", GammaosImeOwner.controllerDisplay("3", SECOND), SECOND);
        check("main screen", GammaosImeOwner.controllerDisplay("-1", SECOND), GammaosImeOwner.MAIN);
        check("stale value", GammaosImeOwner.controllerDisplay("2", SECOND), GammaosImeOwner.MAIN);
        check("empty", GammaosImeOwner.controllerDisplay("", SECOND), GammaosImeOwner.MAIN);
        check("no second screen", GammaosImeOwner.controllerDisplay("3", -1), GammaosImeOwner.MAIN);

        // The display that may be the client.
        check("owner usable", GammaosImeOwner.imeDisplay(SECOND, true, 0), SECOND);
        check("owner gone", GammaosImeOwner.imeDisplay(SECOND, false, 0), 0);
        check("no owner", GammaosImeOwner.imeDisplay(GammaosImeOwner.NONE, true, 0), 0);

        // The model loops with the old rule: Brave gains focus while RetroArch has the keyboard.
        Model old = new Model(true);
        old.start(old.game);
        old.run(100);
        old.start(old.panel);
        check("old rule never settles", old.run(10000) > 0, true);
        check("old rule switches without end", old.switches > 1000, true);

        // The new rule settles at once, and a stale restart never moves the owner.
        Model m = new Model(false);
        m.start(m.game);
        check("game is the client", m.cur.name, "RetroArch");
        // Brave gains focus on the panel: the focus pass makes the panel the owner first.
        m.owner = GammaosImeOwner.afterFocusPass(m.owner, true, false, SECOND, false, true);
        m.start(m.panel);   // WINDOW_FOCUS_GAIN
        check("focus gain settles", m.run(10000), 0);
        check("focus gain: Brave is the client", m.cur.name, "Brave");
        check("focus gain: one switch to Brave", m.switches, 2);
        check("focus gain: RetroArch was refused", m.refused, 1);
        check("focus gain: the owner stays", m.owner, SECOND);

        // A tap on the main screen (a touch, or a mouse button): RetroArch gets the keyboard back.
        m.owner = GammaosImeOwner.afterUserAction(m.owner, true, GammaosImeOwner.MAIN, true, true);
        m.restartAgain(m.game);
        check("touch settles", m.run(10000), 0);
        check("touch: RetroArch is the client", m.cur.name, "RetroArch");
        check("touch: one more switch", m.switches, 3);
        check("touch: the owner stays", m.owner, GammaosImeOwner.MAIN);

        // A tap in Brave's text field that already has focus: the stock restart brings it in.
        m.owner = GammaosImeOwner.afterUserAction(m.owner, true, SECOND, true, true);
        m.restartAgain(m.panel);
        check("tap settles", m.run(10000), 0);
        check("tap: Brave is the client", m.cur.name, "Brave");

        // Controller Focus back to the main screen.
        m.owner = GammaosImeOwner.afterUserAction(m.owner, true,
                GammaosImeOwner.controllerDisplay("-1", SECOND), true, true);
        m.restartAgain(m.game);
        check("controller focus settles", m.run(10000), 0);
        check("controller focus: RetroArch is the client", m.cur.name, "RetroArch");

        // Restarts of the client that is not the owner, however many, change nothing.
        final int switches = m.switches;
        for (int i = 0; i < 100; i++) {
            m.queue.add(new Object[] {m.panel, DEACTIVATE});
            m.queue.add(new Object[] {m.panel, UNBIND});
        }
        check("stale restarts settle", m.run(10000), 0);
        check("stale restarts switch nothing", m.switches, switches);
        check("stale restarts: RetroArch keeps it", m.cur.name, "RetroArch");

        System.out.println(failures == 0 ? "all passed" : failures + " failed");
        System.exit(failures == 0 ? 0 : 1);
    }
}
"""


def method(text, signature):
    """The Java method in TEXT whose declaration starts with SIGNATURE (its indent included), up to
    its closing brace."""
    start = text.index(signature)
    end = "\n" + signature[:len(signature) - len(signature.lstrip())] + "}\n"
    return text[start:text.index(end, start) + len(end)]


class Decisions(util.TestCase):
    def test_owner_decisions_and_the_model(self):
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts")
        owner = arrangement.new_file(util.slurp(arrangement.PATCH, text=True), REL_OWNER)
        self.assertIsNotNone(owner, f"the patch doesn't create {REL_OWNER}")
        work = tempfile.mkdtemp(prefix="thimsy-imeowner-")
        try:
            sources = []
            for name, text in (("GammaosImeOwner.java", owner), ("ImeOwnerCheck.java", HARNESS)):
                sources.append(os.path.join(work, name))
                with open(sources[-1], "w", encoding="utf-8") as f:
                    f.write(text)
            classes = os.path.join(work, "classes")
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", classes] + sources,
                                   timeout=300))
            proc = self.assertOk(util.run([java, "-cp", classes, "com.android.server.wm.ImeOwnerCheck"]))
            self.assertIn("all passed", proc.stdout)
        finally:
            util.rmtree(work)


class Wiring(dual.Sections):
    def test_only_the_owner_screen_passes(self):
        wms = self.left(REL_WMS)
        # Both own-focus screens no longer pass: the owner's display replaces the top focused one.
        self.assertNotIn("&& target.getDisplayContent().hasOwnFocus()", wms)
        self.assertRegex(wms, r"if \(target == null\) \{\n\s*return ImeClientFocusResult\.NOT_IME_TARGET_WINDOW;"
                              r"\n\s*\}\n(?:\s*//[^\n]*\n){4}\s*displayContent = gammaosImeDisplayLocked\(\);\n"
                              r"\s*final int tokenDisplayId = target\.getDisplayContent\(\)\.getDisplayId\(\);")
        ime = method(wms, "    DisplayContent gammaosImeDisplayLocked() {")
        self.assertIn("if (!mGammaosImeDual) return top;", ime)
        self.assertIn("(dc.isDefaultDisplay || dc.isGammaosDualScreenSecondary())", ime)
        self.assertIn("GammaosImeOwner.imeDisplay(owner, usable, topId) == topId ? top : dc;", ime)

    def test_focus_passes_move_the_owner(self):
        rwc = self.left(REL_RWC)
        self.assertEqual(rwc.count("gammaosImeGains |= gammaosImeGain("), 2)
        self.assertEqual(rwc.count("final WindowState prevFocus = "), 2)
        self.assertRegex(rwc, r"mWmService\.gammaosImeFocusPassLocked\(gammaosSecond, \(gammaosImeGains & 1\) != 0,"
                              r"\n\s*\(gammaosImeGains & 2\) != 0\);\n\s*return changed;")
        wms = self.left(REL_WMS)
        fp = method(wms, "    void gammaosImeFocusPassLocked(")
        # The second screen's identity: a swap or a new screen starts from the main screen.
        self.assertIn('second.getDisplayInfo().uniqueId + "@" + second.getDisplayId()', fp)
        self.assertIn("GammaosImeOwner.afterFocusPass(", fp)
        # The focused app starts input itself: no restart from a focus pass.
        self.assertNotIn("gammaosStartInputAgain", fp)

    def test_a_touch_and_controller_focus_move_the_owner(self):
        dc = self.left(REL_DC)
        self.assertIn("if (event.getActionMasked() == MotionEvent.ACTION_DOWN) {\n"
                      "            mWmService.gammaosImeTouch(getDisplayId(), event.getX(), event.getY());", dc)
        self.assertIn("registerPointerEventListener(mGammaosImeTouchListener);", dc)
        wms = self.left(REL_WMS)
        touch = method(wms, "    void gammaosImeTouch(int displayId, float x, float y) {")
        self.assertIn("GammaosImeOwner.touchMatters(mGammaosImeDual, mGammaosImeOwner, displayId)", touch)
        self.assertIn('gammaosImeUserAction(displayId, "touch");', touch)
        # review44 round 1: a tap on the keys of an IME drawn there for the other screen's app (a
        # monitor app's keyboard on display 0, FALLBACK_DISPLAY) is typing, not a move.
        self.assertIn("final WindowState ime = dc != null ? dc.mInputMethodWindow : null;", touch)
        self.assertIn("ime.getTouchableRegion(touchable);", touch)
        self.assertIn("if (touchable.contains((int) x, (int) y)) return;", touch)
        self.assertLess(touch.index("if (touchable.contains"), touch.index("gammaosImeUserAction(displayId"))
        self.assertRegex(wms, r'final String cv = SystemProperties\.get\("sys\.gammaos\.display\.controller", ""\);\n'
                              r"\s*if \(!cv\.equals\(mLastGammaosController\)\) \{\n(?:\s*[^\n]*\n){3,8}"
                              r"\s*gammaosImeUserAction\(GammaosImeOwner\.controllerDisplay\(cv,\n"
                              r'\s*mGammaosImeSecondId\), "controller focus"\);')

    def test_the_new_owner_restarts_through_the_stock_path(self):
        wms = self.left(REL_WMS)
        act = method(wms, "    void gammaosImeUserAction(int displayId, String why) {")
        # IMMS is called after mGlobalLock is released (IMMS calls WindowManager under its own lock).
        self.assertRegex(act, r"synchronized \(mGlobalLock\) \{\n(?:[^\n]*\n)+?\s*pid = focus\.mSession\.mPid;\n"
                              r"\s*\}\n\s*InputMethodManagerInternal\.get\(\)\.gammaosStartInputAgain\("
                              r"displayId, uid, pid\);\n\s*\}\n$")
        immi = self.left(REL_IMMI)
        self.assertIn("public void gammaosStartInputAgain(int displayId, int uid, int pid) {\n    }", immi)
        imms = self.left(REL_IMMS)
        again = method(imms, "        public void gammaosStartInputAgain(")
        self.assertIn("c.mUid == uid && c.mPid == pid && c.mSelfReportedDisplayId == displayId", again)
        self.assertIn("if (cs == null || cs == mCurClient) {", again)
        # Not setActive(true) alone: it restarts no client that was never deactivated.
        self.assertIn("cs.mClient.scheduleStartInputIfNecessary(mInFullscreenMode);", again)
        self.assertNotIn("setActive(", again)
