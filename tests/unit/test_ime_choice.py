"""The keyboard Nano's input method hands a second-screen field to (build 50, item imefix, found live on the
Cube 2026-12-09): the enabled list in the service's context came back without LatinIME, so the service switched
nowhere and Nano's invisible keyboard stayed current under Brave's address bar. The choice is plain Java
(NanoImeChoice.java, created by the patch) and runs on the host; the wiring around it (installed list as the
second source, a second try, the property Nano acts on) is pinned from the patch's sections, and Nano's own
fallback (the pick from "ime list -s", the rate limit) is pinned in test_dual_focus.py.
"""
import os
import tempfile

from tests import util
from tests.unit import test_screen_arrangement as arrangement

REL = "packages/apps/ShaderControl/java/com/gammaos/shadercontrol/NanoImeChoice.java"

HARNESS = """
package com.gammaos.shadercontrol;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

public class ImeChoiceCheck {
    static int failures = 0;

    static void check(String name, Object got, Object want) {
        if (!String.valueOf(got).equals(String.valueOf(want))) {
            failures++;
            System.out.println("FAIL " + name + ": got " + got + ", want " + want);
        }
    }

    static NanoImeChoice.Candidate c(String id, boolean system, boolean keyboard) {
        return new NanoImeChoice.Candidate(id, id.substring(0, id.indexOf('/')), system, keyboard);
    }

    static String pick(List<NanoImeChoice.Candidate> l) {
        NanoImeChoice.Candidate r = NanoImeChoice.choose("com.gammaos.shadercontrol", l);
        return r == null ? "none" : r.id;
    }

    public static void main(String[] a) {
        String own = "com.gammaos.shadercontrol/.NanoImeService";
        String latin = "com.android.inputmethod.latin/.LatinIME";
        check("empty", pick(new ArrayList<>()), "none");
        check("null", NanoImeChoice.choose("x", null), "null");
        // The live case: the enabled list held only Nano's own keyboard.
        check("only ours", pick(Arrays.asList(c(own, true, true))), "none");
        check("latin", pick(Arrays.asList(c(own, true, true), c(latin, true, true))), latin);
        check("not a keyboard", pick(Arrays.asList(c(own, true, true), c("com.google.voice/.Voice", true, false))), "none");
        check("voice skipped for a keyboard", pick(Arrays.asList(
                c("com.google.voice/.Voice", true, false), c("com.other/.Kb", false, true))), "com.other/.Kb");
        check("latin beats other system", pick(Arrays.asList(
                c("com.vendor/.Kb", true, true), c(latin, true, true))), latin);
        check("system beats installed", pick(Arrays.asList(
                c("com.user/.Kb", false, true), c("com.vendor/.Kb", true, true))), "com.vendor/.Kb");
        check("first of equals", pick(Arrays.asList(
                c("com.a/.Kb", false, true), c("com.b/.Kb", false, true))), "com.a/.Kb");
        check("empty id skipped", pick(Arrays.asList(new NanoImeChoice.Candidate("", "p", true, true))), "none");

        // romlib52: a field whose input connection is not bound yet is looked at again, 10 times, then given up.
        check("retry at once", NanoImeChoice.retryStart(false, 0), "true");
        check("retry the last", NanoImeChoice.retryStart(false, NanoImeChoice.START_RETRIES - 1), "true");
        check("given up", NanoImeChoice.retryStart(false, NanoImeChoice.START_RETRIES), "false");
        check("bound: no retry", NanoImeChoice.retryStart(true, 0), "false");
        check("a second in all", NanoImeChoice.START_RETRIES * NanoImeChoice.START_RETRY_MS, "1000");

        // Review 780: Next left the player in the same field; (configuration change, idle, with Nano, a field).
        check("a tap on the field Next stayed in", NanoImeChoice.askAgain(false, true, false, true), "true");
        check("a rotation is no tap", NanoImeChoice.askAgain(true, true, false, true), "false");
        check("an ordinary show request", NanoImeChoice.askAgain(false, false, false, true), "false");
        check("Nano has the field already", NanoImeChoice.askAgain(false, true, true, true), "false");
        check("the field is gone", NanoImeChoice.askAgain(false, true, false, false), "false");

        // imefix52: the input view is as tall as Nano's touch keyboard panel (with its prompt line), not 1 px.
        check("the Cube's panel", NanoImeChoice.coverHeight(720, 720), "436");
        check("a 1080p monitor", NanoImeChoice.coverHeight(1920, 1080), "707");
        check("a 1440p monitor", NanoImeChoice.coverHeight(2560, 1440), "943");
        check("4:3", NanoImeChoice.coverHeight(640, 480), "306");
        check("portrait", NanoImeChoice.coverHeight(480, 854), "347");
        check("no size", NanoImeChoice.coverHeight(0, 720), "1");
        check("no height", NanoImeChoice.coverHeight(720, -1), "1");
        check("never past the screen", NanoImeChoice.coverHeight(4000, 40) <= 40, "true");
        System.out.println(failures == 0 ? "all passed" : failures + " failed");
        System.exit(failures == 0 ? 0 : 1);
    }
}
"""


class Choice(util.TestCase):
    def test_the_choice_of_the_other_keyboard(self):
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts")
        choice = arrangement.new_file(util.thimsy_patch(text=True), REL)
        self.assertIsNotNone(choice, f"the patch doesn't create {REL}")
        work = tempfile.mkdtemp(prefix="thimsy-imechoice-")
        try:
            sources = []
            for name, text in (("NanoImeChoice.java", choice), ("ImeChoiceCheck.java", HARNESS)):
                sources.append(os.path.join(work, name))
                with open(sources[-1], "w", encoding="utf-8") as f:
                    f.write(text)
            classes = os.path.join(work, "classes")
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", classes] + sources, timeout=300))
            proc = self.assertOk(util.run([java, "-cp", classes, "com.gammaos.shadercontrol.ImeChoiceCheck"]))
            self.assertIn("all passed", proc.stdout)
        finally:
            util.rmtree(work)


class ServiceRetriesAField(util.TestCase):
    def test_a_field_without_a_connection_is_looked_at_again(self):
        """romlib52 (M64Plus FZ's game search never showed Nano's keyboard): onStartInputView used to log "no
        input connection" and stop, so a SearchView that asks for the keyboard as it takes focus got none until it
        was touched again. The service now looks again (NanoImeChoice.retryStart), and every path that leaves the
        field stops the look."""
        patch = util.thimsy_patch(text=True)
        service = arrangement.new_file(patch, "packages/apps/ShaderControl/java/com/gammaos/shadercontrol/NanoImeService.java")
        self.assertIsNotNone(service)
        self.assertIn("NanoImeChoice.retryStart(false, mStartTries)", service)
        self.assertIn("mMain.postDelayed(mStartAgain, NanoImeChoice.START_RETRY_MS);", service)
        self.assertEqual(3, service.count("mMain.removeCallbacks(mStartAgain);"))   # destroy, new input, field gone
        start = service[service.index("private void startWithNano("):]
        self.assertLess(start.index("getCurrentInputConnection()"), start.index("retryStart"))
        self.assertNotIn('Log.w(TAG, "no input connection"); return; }', service)


class KeyboardOfARealSize(util.TestCase):
    """imefix52 (M64Plus FZ's game search, build 51): with Nano's keyboard the app itself hid the keyboard one
    frame after it came up (its SearchView's clearFocus, in the layout that applied the 1 px input view's
    insets), every time; with the stock keyboard (real insets) it stayed. The input view is now as tall as the
    area Nano's keyboard covers, see-through and untouchable, while a field is with Nano; 1 px as before on the
    paths that hand the field to another keyboard."""

    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.service = arrangement.new_file(
            cls.patch, "packages/apps/ShaderControl/java/com/gammaos/shadercontrol/NanoImeService.java")
        cls.choice = arrangement.new_file(cls.patch, REL)

    def test_the_view_takes_nanos_keyboard_area_only_for_nano(self):
        s = self.service
        self.assertIsNotNone(s)
        self.assertIn("new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, mCoverPx)", s)
        self.assertIn("px = NanoImeChoice.coverHeight(w, h);", s)
        self.assertIn("getCurrentWindowMetrics().getBounds()", s)
        view = arrangement.block(s, "public void onStartInputView(", "private void startWithNano(")
        # Not in Nano mode, and the second screen's field: 1 px, before the switch, as before imefix52.
        self.assertEqual(2, view.count("setCover(false);\n            switchAway();"))
        self.assertLess(view.index("setCover(true);"), view.index("startWithNano(info);"))
        self.assertLess(view.rindex("switchAway();"), view.index("setCover(true);"))

    def test_no_nano_keyboard_leaves_no_empty_area(self):
        """imefix52 round 1: the area is set before Nano is asked, so every exit where no Nano keyboard comes up
        (retries used up, the field text not written, Nano never took or never answered) shrinks it back to 1 px
        and hides; the app is not left above an empty band. The area height is logged for every field."""
        s = self.service
        give = arrangement.block(s, "private void giveUp() {", "\n    }\n")
        self.assertIn("setCover(false);", give)
        self.assertLess(give.index("setCover(false);"), give.index("requestHideSelf(0);"))
        start = arrangement.block(s, "private void startWithNano(", "public void onFinishInputView(")
        self.assertIn('Log.w(TAG, "no input connection");\n                giveUp();', start)
        self.assertIn('Log.w(TAG, "can\'t write nano_osk_in.txt");\n            giveUp();\n            return;', start)
        poll = arrangement.block(s, "private void poll() {", "private static String fieldText(")
        self.assertIn("mReq = null;\n                giveUp();\n                return;", poll)
        cover = arrangement.block(s, "private void setCover(boolean nano) {", "public void onStartInputView(")
        self.assertIn('Log.i(TAG, "keyboard area " + px + " px of "', cover)
        self.assertNotIn("if (px != mCoverPx) Log", cover)

    def test_the_window_takes_no_touch(self):
        """Nano's layer (0x7FFFFFF0) is above every window and Nano reads the touch screen itself (the app's
        input is dropped while its keyboard is up): the see-through window must not swallow a tap meant for
        the app before Nano is up."""
        s = self.service
        insets = arrangement.block(s, "public void onComputeInsets(Insets outInsets) {", "\n    }\n")
        self.assertIn("super.onComputeInsets(outInsets);", insets)
        self.assertIn("outInsets.touchableInsets = Insets.TOUCHABLE_INSETS_REGION;", insets)
        self.assertIn("outInsets.touchableRegion.setEmpty();", insets)
        self.assertNotIn("onEvaluateFullscreenMode() {\n        return true", s)
        self.assertNotIn("setBackground", s)   # draws nothing: the panel theme's window is transparent

    def test_the_height_mirrors_nanos_touch_keyboard(self):
        """coverHeight copies oskComputeTouchBox's numbers: a change to Nano's keyboard panel fails here, so the
        two are changed together."""
        rel = "frameworks/base/cmds/gammaos-nano/NanoOsk.cpp"
        # The touch keyboard is the patch's own (its hunks); the font cell is the base tree's.
        osk = arrangement.shipped_text(self.patch, rel) or arrangement.section_post(self.patch, rel)
        shaders = arrangement.shipped_text(self.patch, "frameworks/base/cmds/gammaos-nano/NanoMenuShaders.h")
        if osk is None:
            self.skipTest("Nano's keyboard source is not in the patch nor the AOSP tree")
        box = arrangement.block(osk, "static OskBox oskComputeTouchBox(", "\n}\n")
        for line in ("const float margin = 6.0f * sf, rowGap = 8.0f * sf, panelPad = 10.0f * sf",
                     "promptLine ? (FONT_CHAR_H * 1.5f * sf + 6.0f * sf)",
                     "FONT_CHAR_H * 2.0f * sf + 10.0f * sf + promptH",
                     "b.tbH = fmaxf((float)H * 0.065f, 28.0f * sf);",
                     "b.kbW = (float)W - 2.0f * margin;",
                     "b.kbH = fminf((float)H * (b.portrait ? 0.38f : 0.44f), b.kbW * 0.5f);",
                     "float innerH = previewH + rowGap + b.tbH + rowGap + b.kbH;",
                     "const float budget = 0.9f * (float)H - 2.0f * panelPad;",
                     "b.panelH = innerH + 2.0f * panelPad;",
                     "b.panelY = fmaxf(0.0f, (float)H - b.panelH);"):
            self.assertIn(line, box)
        self.assertIn("float sf = fminf((float)W / 1080.0f, (float)H / 720.0f);\n    if (sf < 0.5f) sf = 0.5f;", osk)
        if shaders is not None:   # a base-tree file: read from the AOSP tree when there is one
            self.assertIn("static const int FONT_CHAR_H = 16;", shaders)
        c = self.choice
        for line in ("Math.max(0.5f, Math.min(w / 1080.0f, h / 720.0f))",
                     "final float panelPad = 10.0f * sf, rowGap = 8.0f * sf, margin = 6.0f * sf;",
                     "final float promptH = FONT_CHAR_H * 1.5f * sf + 6.0f * sf;",
                     "final float previewH = FONT_CHAR_H * 2.0f * sf + 10.0f * sf + promptH;",
                     "final float tbH = Math.max(h * 0.065f, 28.0f * sf);",
                     "final float kbH = Math.min(h * (portrait ? 0.38f : 0.44f), kbW * 0.5f);",
                     "final float budget = 0.9f * h - 2.0f * panelPad;",
                     "static final int FONT_CHAR_H = 16;"):
            self.assertIn(line, c)

    def test_a_next_that_starts_no_field_gives_the_area_up(self):
        """Review 52: Next / Previous on the last field (or to a button) starts no input view, so nothing would
        shrink the keyboard area: unless a field starts within MOVE_CHECK_MS, it is given up. The check is
        declared after mReq, which it reads (an earlier lambda reading a later field did not compile)."""
        s = self.service
        self.assertLess(s.index("private String mReq;"), s.index("private final Runnable mMoveCheck = () -> {"))
        check = arrangement.block(s, "private final Runnable mMoveCheck = () -> {", "\n    };\n")
        self.assertIn("if (mReq == null && mStartSeq == mMoveSeq) {", check)
        self.assertIn("setCover(false);", check)   # 1 px, not hidden: a late focus move still starts its field
        self.assertNotIn("requestHideSelf", check)
        view = arrangement.block(s, "public void onStartInputView(", "private void startWithNano(")
        self.assertIn("mStartSeq++;\n        mMain.removeCallbacks(mMoveCheck);", view)
        poll = arrangement.block(s, "private void poll() {", "private static String fieldText(")
        self.assertIn("mMoveSeq = mStartSeq;", poll)
        self.assertIn("mMain.postDelayed(mMoveCheck, MOVE_CHECK_MS);", poll)
        self.assertIn("mMain.removeCallbacks(mMoveCheck);\n        super.onDestroy();", s)

    def test_a_tap_on_the_field_next_stayed_in_asks_nano_again(self):
        """Review 780: a login form shows an error and keeps the focus after Next. The input method is still
        shown, so Android starts no input view for a tap on that field and Nano was never asked again. The show
        request asks now (NanoImeChoice.askAgain, run above), by the same way as a field that starts."""
        s = self.service
        check = arrangement.block(s, "private final Runnable mMoveCheck = () -> {", "\n    };\n")
        self.assertIn("mMoveIdle = true;", check)
        self.assertEqual(1, s.count("mMoveIdle = true;"))   # only Next / Previous that moved nowhere
        self.assertNotIn("startField(", check)               # never by itself
        show = arrangement.block(s, "public boolean onShowInputRequested(", "\n    }\n")
        self.assertIn("if (NanoImeChoice.askAgain(configChange, mMoveIdle, mReq != null, mInfo != null)) "
                      "mMain.post(mAskAgain);", show)
        again = arrangement.block(s, "private final Runnable mAskAgain = () -> {", "\n    };\n")
        self.assertIn("mMoveIdle, mReq != null, mInfo != null)) startField(mInfo);", again)
        # Nano mode and the second screen are looked at again, and a late move of the focus asks only once.
        field = arrangement.block(s, "private void startField(EditorInfo info) {", "private void startWithNano(")
        self.assertLess(field.index("mMoveIdle = false;"), field.index("sys.gammaos.minimal_boot"))
        self.assertLess(field.index("fieldOnSecondScreen(info)"), field.index("startWithNano(info);"))
        gone = arrangement.block(s, "public void onFinishInputView(", "\n    }\n")
        self.assertIn("mMoveIdle = false;\n        mInfo = null;", gone)
        self.assertIn("mMain.removeCallbacks(mAskAgain);", arrangement.block(s, "public void onDestroy() {", "\n    }\n"))
