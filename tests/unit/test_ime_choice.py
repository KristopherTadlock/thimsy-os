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
        choice = arrangement.new_file(util.slurp(arrangement.PATCH, text=True), REL)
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
        patch = util.slurp(arrangement.PATCH, text=True)
        service = arrangement.new_file(patch, "packages/apps/ShaderControl/java/com/gammaos/shadercontrol/NanoImeService.java")
        self.assertIsNotNone(service)
        self.assertIn("NanoImeChoice.retryStart(false, mStartTries)", service)
        self.assertIn("mMain.postDelayed(mStartAgain, NanoImeChoice.START_RETRY_MS);", service)
        self.assertEqual(3, service.count("mMain.removeCallbacks(mStartAgain);"))   # destroy, new input, field gone
        start = service[service.index("private void startWithNano("):]
        self.assertLess(start.index("getCurrentInputConnection()"), start.index("retryStart"))
        self.assertNotIn('Log.w(TAG, "no input connection"); return; }', service)
