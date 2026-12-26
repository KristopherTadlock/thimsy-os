"""The Settings gamepad pages once gammapad's virtual pad has analog triggers only (xboxpad52, plan step 10).

The pad is an Xbox Wireless Controller with ABS_BRAKE/ABS_GAS and no BTN_TL2/BTN_TR2 keys (unless the hidden
persist.gammaos.gamepad.digital_triggers is 1). So the LineageParts and TvSettings remap pages capture a trigger
by its pull (50%) as the physical source 312/313, offer 'LT (axis)' / 'RT (axis)' as btn_axis targets (btn:10 /
btn:9) instead of the 312/313 keys, write a btn_axis rule without 'keep the button' where the kept key reaches
nothing, and never offer 312/313 as a target (axis_btn, combos, per-app remaps, custom actions). On that pad
gammapad drops the built-in pad's BTN_TL2/BTN_TR2 before btn_axis, actions, combos and mouse mode (step 2t), so
312/313 are no source there either, except for a key remap. 'Analog-only' is read from the live virtual pad's
key bits, as gammapad decided it (the switch and the identity's layout). The rules are
plain Java (GamepadTriggerTargets.java, one copy per app) and run here; the wiring is pinned from the patch.
"""
import os
import re
import tempfile

from tests import util
from tests.unit import test_screen_arrangement as arrangement

LP = "packages/apps/LineageParts/src/org/lineageos/lineageparts/input/"
TV = "packages/apps/TvSettings/Settings/src/com/android/tv/settings/gammaos/"
HELPER_LP = LP + "GamepadTriggerTargets.java"
HELPER_TV = TV + "GamepadTriggerTargets.java"
REMAP = LP + "GamepadRemapDialogFragment.java"
SETTINGS = LP + "GamepadSettings.java"
TEST_PAGE = LP + "GamepadTestFragment.java"
TV_SETTINGS = TV + "GamepadSettingsFragment.java"
TOOLBOX = "packages/apps/Settings/src/com/android/settings/handheld/GammaOSToolboxFragment.java"
TRIGGER_THRESHOLD = "frameworks/native/services/gammapad/TriggerThreshold.h"

HARNESS = """
package org.lineageos.lineageparts.input;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

public class TriggerTargetsCheck {
    static int failures = 0;

    static void check(String name, Object got, Object want) {
        if (!String.valueOf(got).equals(String.valueOf(want))) {
            failures++;
            System.out.println("FAIL " + name + ": got " + got + ", want " + want);
        }
    }

    static String rules(List<int[]> l) {
        StringBuilder sb = new StringBuilder();
        for (int[] r : l) sb.append(r[0]).append("->").append(r[1]).append(";");
        return sb.toString();
    }

    // A fake /sys/class/input/eventN/device with phys and capabilities/key.
    static void node(File root, String ev, String phys, String keyCaps) throws Exception {
        File dev = new File(root, ev + "/device/capabilities");
        dev.mkdirs();
        Files.write(new File(root, ev + "/device/phys").toPath(), (phys + "\\n").getBytes(StandardCharsets.UTF_8));
        Files.write(new File(dev, "key").toPath(), (keyCaps + "\\n").getBytes(StandardCharsets.UTF_8));
    }

    public static void main(String[] a) throws Exception {
        // Capture: a pull to 50% is the physical trigger source; the left one first.
        check("LT 0.6", GamepadTriggerTargets.captureSource(0.6f, 0f, 0f, 0f), 312);
        check("BRAKE 0.6", GamepadTriggerTargets.captureSource(0f, 0.6f, 0f, 0f), 312);
        check("RT 0.6", GamepadTriggerTargets.captureSource(0f, 0f, 0.6f, 0f), 313);
        check("GAS at 50%", GamepadTriggerTargets.captureSource(0f, 0f, 0f, 0.5f), 313);
        check("LT at 50%", GamepadTriggerTargets.captureSource(0.5f, 0f, 0f, 0f), 312);
        check("under 50%", GamepadTriggerTargets.captureSource(0.49f, 0.49f, 0.49f, 0.49f), -1);
        check("both: left", GamepadTriggerTargets.captureSource(0.7f, 0f, 0.9f, 0f), 312);
        check("rest", GamepadTriggerTargets.captureSource(0f, 0f, 0f, 0f), -1);

        // The shared threshold: down at 50%, up below 37.5%.
        check("up 0.49", GamepadTriggerTargets.pressed(false, 0.49f), false);
        check("up 0.5", GamepadTriggerTargets.pressed(false, 0.5f), true);
        check("down 0.375", GamepadTriggerTargets.pressed(true, 0.375f), true);
        check("down 0.374", GamepadTriggerTargets.pressed(true, 0.374f), false);
        check("down 0.45", GamepadTriggerTargets.pressed(true, 0.45f), true);
        check("press = 16384/32768", GamepadTriggerTargets.PRESS * 32768f, 16384.0);
        check("release = 12288/32768", GamepadTriggerTargets.RELEASE * 32768f, 12288.0);

        // Targets: 'LT (axis)' is btn_axis X:10, 'RT (axis)' X:9.
        check("LT axis", GamepadTriggerTargets.axisForTriggerKey(312), 10);
        check("RT axis", GamepadTriggerTargets.axisForTriggerKey(313), 9);
        check("A no axis", GamepadTriggerTargets.axisForTriggerKey(304), -1);
        check("LT label", GamepadTriggerTargets.axisTargetLabel(10), "LT (axis)");
        check("RT label", GamepadTriggerTargets.axisTargetLabel(9), "RT (axis)");
        check("Z no label", GamepadTriggerTargets.axisTargetLabel(2), null);
        check("A -> LT (axis)", GamepadTriggerTargets.btnAxisForTarget("", 304, 10), "304:10:32767");
        check("A -> RT (axis), none", GamepadTriggerTargets.btnAxisForTarget("none", 304, 9), "304:9:32767");
        check("replaces the source's rule", GamepadTriggerTargets.btnAxisForTarget(
                "304:9:32767:1,305:10:32767", 304, 10), "305:10:32767,304:10:32767");
        check("other rules kept", GamepadTriggerTargets.btnAxisForTarget("310:2:32767", 304, 10),
                "310:2:32767,304:10:32767");
        check("key remap dropped", GamepadTriggerTargets.remapForAxisTarget("304:305,306:307", 304), "306:307");
        check("only remap dropped", GamepadTriggerTargets.remapForAxisTarget("304:305", 304), "");
        check("none remap", GamepadTriggerTargets.remapForAxisTarget("none", 304), "");
        check("key target drops btn_axis", GamepadTriggerTargets.btnAxisForKeyTarget(
                "304:10:32767,305:9", 304), "305:9");
        check("key target, no rule", GamepadTriggerTargets.btnAxisForKeyTarget("", 304), "");
        check("withRule replaces", GamepadTriggerTargets.withRule("304:305,306:307", 304, "304:308"),
                "306:307,304:308");
        check("withoutKey not a prefix match", GamepadTriggerTargets.withoutKey("3040:305,304:306", 304),
                "3040:305");
        check("withoutKey null", GamepadTriggerTargets.withoutKey(null, 304), "");
        check("rule keep", GamepadTriggerTargets.buttonAxisRule(310, 10, true), "310:10:32767:1");
        check("rule", GamepadTriggerTargets.buttonAxisRule(310, 10, false), "310:10:32767");

        // No 312/313 key target on the analog-only pad; all of them with the switch.
        List<Integer> codes = Arrays.asList(304, 312, 313, 314);
        check("analog targets", GamepadTriggerTargets.keyTargets(codes, false), "[304, 314]");
        check("digital targets", GamepadTriggerTargets.keyTargets(codes, true), "[304, 312, 313, 314]");
        check("key targets offered", GamepadTriggerTargets.triggerKeyTargets(false), false);
        check("is trigger 312", GamepadTriggerTargets.isTriggerKey(312), true);
        check("is trigger 0x139", GamepadTriggerTargets.isTriggerKey(0x139), true);
        check("is trigger 311", GamepadTriggerTargets.isTriggerKey(311), false);

        // btn_axis 'keep the button' only where the kept key reaches the pad.
        check("keep L2 analog", GamepadTriggerTargets.keepButtonUseful(312, false), false);
        check("keep R2 analog", GamepadTriggerTargets.keepButtonUseful(313, false), false);
        check("keep LB analog", GamepadTriggerTargets.keepButtonUseful(310, false), true);
        check("keep L2 digital", GamepadTriggerTargets.keepButtonUseful(312, true), true);

        // The trigger axis rules a remap page lists, and what it writes back.
        check("axis rules", rules(GamepadTriggerTargets.triggerAxisRules(
                "304:10:32767,305:2,306:9:100:1,none,x:y,307")), "304->10;306->9;");
        check("axis rules none", rules(GamepadTriggerTargets.triggerAxisRules("none")), "");
        check("axis rules null", rules(GamepadTriggerTargets.triggerAxisRules(null)), "");
        check("nothing to nothing", GamepadTriggerTargets.btnAxisValue("", ""), null);
        check("cleared", GamepadTriggerTargets.btnAxisValue("", "304:10:32767"), "none");
        check("already none", GamepadTriggerTargets.btnAxisValue("", "none"), null);
        check("back from none", GamepadTriggerTargets.btnAxisValue("304:10:32767", "none"), "304:10:32767");
        check("unchanged", GamepadTriggerTargets.btnAxisValue("304:10:32767", "304:10:32767"), null);
        check("normalized none", GamepadTriggerTargets.normalized(" none "), "");
        check("normalized null", GamepadTriggerTargets.normalized(null), "");
        check("normalized", GamepadTriggerTargets.normalized("304:10"), "304:10");

        // The live pad's key bits (sysfs: 64-bit words, the most significant first). The Xbox pad's word 4
        // without TL2/TR2 (bits 56/57) is 0x7cdb..., with them 0x7fdb...
        String noTrig = "7cdb000000000000 0 0 0 0";
        String withTrig = "7fdb000000000000 0 0 0 0";
        check("bit A", GamepadTriggerTargets.hasKeyBit(noTrig, 0x130), true);
        check("bit TR", GamepadTriggerTargets.hasKeyBit(noTrig, 0x137), true);
        check("bit TL2 absent", GamepadTriggerTargets.hasKeyBit(noTrig, 0x138), false);
        check("bit TR2 absent", GamepadTriggerTargets.hasKeyBit(noTrig, 0x139), false);
        check("bit TL2", GamepadTriggerTargets.hasKeyBit(withTrig, 0x138), true);
        check("bit TR2", GamepadTriggerTargets.hasKeyBit(withTrig, 0x139), true);
        check("bit past the words", GamepadTriggerTargets.hasKeyBit("ff", 0x138), false);
        check("bit low word", GamepadTriggerTargets.hasKeyBit("1 2", 1), true);
        check("bit 64", GamepadTriggerTargets.hasKeyBit("1 2", 64), true);
        check("bit empty", GamepadTriggerTargets.hasKeyBit("", 1), false);
        check("bit null", GamepadTriggerTargets.hasKeyBit(null, 1), false);
        check("bit junk", GamepadTriggerTargets.hasKeyBit("zz", 1), false);
        check("id 0x", GamepadTriggerTargets.parseId("0x045e", 0), 0x045e);
        check("id bare", GamepadTriggerTargets.parseId("0b13", 0), 0x0b13);
        check("id empty", GamepadTriggerTargets.parseId("", 7), 7);
        check("id junk", GamepadTriggerTargets.parseId("0xq", 7), 7);

        // padTriggerKeys: the live pad wins over the switch and the identity (gammapad decided).
        File root = Files.createTempDirectory("sysinput").toFile();
        node(root, "event3", "gammapad-triggers", "3 0 0 0 0 0 0 0 0 0 0");   // Trigger Keys: not the pad
        check("no pad, defaults", GamepadTriggerTargets.padTriggerKeys(root, false, "", ""), false);
        check("no pad, 0x defaults", GamepadTriggerTargets.padTriggerKeys(root, false, "0x045e", "0x0b13"), false);
        check("no pad, switch", GamepadTriggerTargets.padTriggerKeys(root, true, "", ""), true);
        check("no pad, DS4 identity ignored (padmerge56 Q3)", GamepadTriggerTargets.padTriggerKeys(root, false, "0x054c", "0x09cc"), false);
        check("no pad, 360 identity ignored (padmerge56 Q3)", GamepadTriggerTargets.padTriggerKeys(root, false, "0x045e", "0x02fd"), false);
        node(root, "event7", "gammapad-virtual", noTrig);
        check("analog pad", GamepadTriggerTargets.padTriggerKeys(root, false, "", ""), false);
        check("analog pad, switch just set", GamepadTriggerTargets.padTriggerKeys(root, true, "", ""), false);
        check("analog pad, other identity set", GamepadTriggerTargets.padTriggerKeys(root, false, "0x054c", "0x09cc"), false);
        check("pad caps", GamepadTriggerTargets.readPadKeyCaps(root), noTrig);
        node(root, "event7", "gammapad-virtual", withTrig);
        check("pad with keys", GamepadTriggerTargets.padTriggerKeys(root, false, "", ""), true);
        // Two players (padmerge56): player 1's pad is the one read, though event10 sorts before event2; with
        // player 1's gone, another player's.
        File two = Files.createTempDirectory("sysinput").toFile();
        node(two, "event10", "gammapad-virtual:p2", withTrig);
        check("only player 2's pad", GamepadTriggerTargets.padTriggerKeys(two, false, "", ""), true);
        node(two, "event2", "gammapad-virtual:p1", noTrig);
        check("player 1's pad of two", GamepadTriggerTargets.padTriggerKeys(two, false, "", ""), false);
        check("no sysfs", GamepadTriggerTargets.padTriggerKeys(new File(root, "missing"), false, "", ""), false);
        check("null sysfs", GamepadTriggerTargets.readPadKeyCaps(null), null);

        // Sources: no 312/313 for btn_axis, combos, actions, mouse buttons on the analog-only pad.
        List<Integer> src = Arrays.asList(0x138, 0x139, 0x136, 0x130);
        check("sources analog", GamepadTriggerTargets.ruleSources(src, false), "[310, 304]");
        check("sources keys", GamepadTriggerTargets.ruleSources(src, true), "[312, 313, 310, 304]");
        check("source L2 analog", GamepadTriggerTargets.ruleSourceOk(312, false), false);
        check("source L2 keys", GamepadTriggerTargets.ruleSourceOk(312, true), true);
        check("source A analog", GamepadTriggerTargets.ruleSourceOk(304, false), true);
        // Axis targets: only on the analog-only pad, never for a trigger source.
        check("axis targets A analog", GamepadTriggerTargets.axisTargetsFor(304, false), true);
        check("axis targets L2 analog", GamepadTriggerTargets.axisTargetsFor(312, false), false);
        check("axis targets R2 analog", GamepadTriggerTargets.axisTargetsFor(313, false), false);
        check("axis targets A keys", GamepadTriggerTargets.axisTargetsFor(304, true), false);

        // A btn_axis rule also catches buttons remapped onto its source.
        Map<Integer, Integer> remaps = new LinkedHashMap<>();
        remaps.put(305, 304);   // B -> A
        remaps.put(304, 304);   // A itself (not "onto")
        remaps.put(307, 308);
        check("onto A", GamepadTriggerTargets.remappedOnto(remaps, 304), "[305]");
        check("onto X", GamepadTriggerTargets.remappedOnto(remaps, 307), "[]");
        check("onto A string", GamepadTriggerTargets.remappedOnto("305:304,306:304,307:308,x:304", 304), "[305, 306]");
        check("onto none", GamepadTriggerTargets.remappedOnto("none", 304), "[]");
        check("onto null", GamepadTriggerTargets.remappedOnto((String) null, 304), "[]");
        check("axis of A", GamepadTriggerTargets.triggerAxisOf("304:9:32767,305:2", 304), 9);
        check("axis of B (not a trigger)", GamepadTriggerTargets.triggerAxisOf("304:9:32767,305:2", 305), -1);
        check("suffix", GamepadTriggerTargets.remapAxisSuffix("304:9:32767", 304), " = RT (axis)");
        check("suffix LT", GamepadTriggerTargets.remapAxisSuffix("304:10:32767", 304), " = LT (axis)");
        check("no suffix", GamepadTriggerTargets.remapAxisSuffix("304:9:32767", 305), "");
        check("no suffix none", GamepadTriggerTargets.remapAxisSuffix("none", 304), "");

        // The switch as gammapad reads it (GetIntProperty(..., 0) != 0), as Nano's DigitalTriggersProperty.
        for (String on : new String[] {"1", "2", "-1", "0x1", "0X1f", "010", " 1", "+1", "-2147483648", "2147483647"}) {
            check("digital on '" + on + "'", GamepadTriggerTargets.digitalTriggers(on), true);
        }
        for (String off : new String[] {"0", "", "0x0", "00", "true", "yes", "on", "y", "1x", " ", "0x", "08",
                "1 ", "-", "+", "2147483648", "-2147483649", "99999999999"}) {
            check("digital off '" + off + "'", GamepadTriggerTargets.digitalTriggers(off), false);
        }
        check("digital null", GamepadTriggerTargets.digitalTriggers(null), false);

        // The remap dialog's onStop: never while the fragment is removed for its own manage dialog closing
        // ('Add new remap...' just showed the capture dialog), else when a capture or a set-aside is on.
        check("stop: removing for the manage dialog, capture up",
                GamepadTriggerTargets.restoreOnStop(true, true, true, true, true), false);
        check("stop: removing, nothing on", GamepadTriggerTargets.restoreOnStop(true, false, false, false, false), false);
        check("stop: left mid-capture", GamepadTriggerTargets.restoreOnStop(false, true, true, false, false), true);
        check("stop: listening, dialog hidden", GamepadTriggerTargets.restoreOnStop(false, true, false, false, false), false);
        check("stop: target list, remaps aside", GamepadTriggerTargets.restoreOnStop(false, false, false, true, false), true);
        check("stop: target list, btn_axis aside", GamepadTriggerTargets.restoreOnStop(false, false, false, false, true), true);
        check("stop: nothing on", GamepadTriggerTargets.restoreOnStop(false, false, false, false, false), false);

        System.out.println(failures == 0 ? "all passed" : failures + " failed");
        System.exit(failures == 0 ? 0 : 1);
    }
}
"""


def text(patch, rel):
    """REL as the patch leaves it: the file it creates, else its sections' post-image."""
    return arrangement.new_file(patch, rel) or arrangement.section_post(patch, rel)


class Rules(util.TestCase):
    def test_the_trigger_rules(self):
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts")
        helper = arrangement.new_file(util.thimsy_patch(text=True), HELPER_LP)
        self.assertIsNotNone(helper, f"the patch doesn't create {HELPER_LP}")
        work = tempfile.mkdtemp(prefix="thimsy-trigtargets-")
        try:
            sources = []
            for name, body in (("GamepadTriggerTargets.java", helper), ("TriggerTargetsCheck.java", HARNESS)):
                sources.append(os.path.join(work, name))
                with open(sources[-1], "w", encoding="utf-8") as f:
                    f.write(body)
            classes = os.path.join(work, "classes")
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", classes] + sources, timeout=300))
            proc = self.assertOk(util.run([java, "-cp", classes, "org.lineageos.lineageparts.input.TriggerTargetsCheck"]))
            self.assertIn("all passed", proc.stdout)
        finally:
            util.rmtree(work)

    def test_one_helper_for_both_apps(self):
        """TvSettings carries the same rules: the file differs only in its package line."""
        patch = util.thimsy_patch(text=True)
        lp, tv = arrangement.new_file(patch, HELPER_LP), arrangement.new_file(patch, HELPER_TV)
        self.assertIsNotNone(lp)
        self.assertIsNotNone(tv)
        self.assertIn("package org.lineageos.lineageparts.input;", lp)
        self.assertEqual(lp.replace("package org.lineageos.lineageparts.input;",
                                    "package com.android.tv.settings.gammaos;"), tv)
        for line in ('PROP_DIGITAL_TRIGGERS = "persist.gammaos.gamepad.digital_triggers"',
                     "PRESS = 0.5f", "RELEASE = 0.375f", "ABS_BRAKE = 0x0a", "ABS_GAS = 0x09"):
            self.assertIn(line, lp)

    def test_threshold_matches_gammapad(self):
        """The pages' 50% / 37.5% are gammapad's shared 16384 / 12288 of 32767 (TriggerThreshold.h)."""
        gate = arrangement.new_file(util.thimsy_patch(text=True), TRIGGER_THRESHOLD)
        self.assertIsNotNone(gate, f"the patch doesn't create {TRIGGER_THRESHOLD}")
        self.assertRegex(gate, r"kTriggerPress\s*=\s*16384")
        self.assertRegex(gate, r"kTriggerRelease\s*=\s*12288")
        self.assertRegex(gate, r"kTriggerPressFrac\s*=\s*0\.5f")
        self.assertRegex(gate, r"kTriggerReleaseFrac\s*=\s*0\.375f")


class Wiring(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)

    def test_remap_capture_takes_a_trigger_pull(self):
        s = text(self.patch, REMAP)
        self.assertIsNotNone(s)
        self.assertIn(".setOnGenericMotionListener((v, event) -> {", s)
        self.assertIn("GamepadTriggerTargets.captureSource(", s)
        for axis in ("AXIS_LTRIGGER", "AXIS_BRAKE", "AXIS_RTRIGGER", "AXIS_GAS"):
            self.assertIn(f"event.getAxisValue(MotionEvent.{axis})", s)
        self.assertIn("finishCapture(dialog, context, fm, evdevCode, 0, 0);", s)
        # btn_axis rules are set aside while capturing (a button driving a trigger is captured as itself)
        self.assertIn('SystemProperties.set(PROP_BTN_AXIS, "none");', s)
        self.assertIn("if (mRemapsDisabled || mBtnAxisDisabled) {", s)
        self.assertIn("if (dialog == mInitialCapture && mListening) {", s)

    def test_remap_targets_are_trigger_axes(self):
        s = text(self.patch, REMAP)
        self.assertIn("names.add(GamepadTriggerTargets.LEFT_AXIS_LABEL);", s)
        self.assertIn("codes.add(-GamepadTriggerTargets.ABS_BRAKE);", s)
        self.assertIn("codes.add(-GamepadTriggerTargets.ABS_GAS);", s)
        self.assertIn("GamepadTriggerTargets.keyTargets(", s)
        self.assertIn("GamepadTriggerTargets.btnAxisForTarget(mBtnAxis, source, -target)", s)
        self.assertIn("!mAxisMode && !digital && GamepadTriggerTargets.isTriggerKey(entry.getKey())", s)
        # no axis target for a trigger source (step 2t drops it before btn_axis) nor off the analog pad
        self.assertIn("triggerTargets(mCapturedEvdevCode, names, codes);", s)
        self.assertIn("final boolean axisTargets = GamepadTriggerTargets.axisTargetsFor(source, keys);", s)
        self.assertIn("if (axisTargets && e.getValue() == 0x137) {", s)
        # every target goes through setTarget, never straight into the remaps
        self.assertNotIn("mRemaps.put(mCapturedEvdevCode", s)

    def test_settings_pages_offer_no_trigger_key_target(self):
        for rel in (SETTINGS, TV_SETTINGS):
            s = text(self.patch, rel)
            self.assertIsNotNone(s, rel)
            self.assertNotIn('"L2 (312)", "R2 (313)"', s, rel)
            self.assertIn("304, 305, 307, 308, 310, 311, 312, 313, 314, 315, 316, 317, 318), padTriggerKeys());", s, rel)
            self.assertEqual(2, s.count("final List<Integer> emitCodes = GamepadTriggerTargets.keyTargets(btnCodes, padTriggerKeys());"), rel)
            self.assertIn("final List<Integer> toCodes = GamepadTriggerTargets.keyTargets(btnCodes, padTriggerKeys());", s, rel)
            self.assertNotIn("digitalTriggers()", s, rel)

    def test_analog_only_is_read_from_the_live_pad(self):
        """The pages decide 'analog-only' as gammapad did (the live pad's keys), not from the switch alone."""
        for rel in (SETTINGS, TV_SETTINGS, REMAP):
            s = text(self.patch, rel)
            self.assertIn('return GamepadTriggerTargets.padTriggerKeys(new File("/sys/class/input"),', s, rel)
            # the switch read as gammapad reads it (an int, non-zero), not getBoolean ("2" on, "true" off)
            self.assertIn("GamepadTriggerTargets.digitalTriggers(SystemProperties.get(GamepadTriggerTargets.PROP_DIGITAL_TRIGGERS, \"\")),", s, rel)
            self.assertNotIn("getBoolean(GamepadTriggerTargets.PROP_DIGITAL_TRIGGERS", s, rel)

    def test_no_trigger_source_where_gammapad_drops_it(self):
        """On the analog-only pad L2/R2 are no source for btn_axis, combos, actions or mouse buttons (step 2t)."""
        src = "final List<Integer> btnCodes = GamepadTriggerTargets.ruleSources(sortedBtnCodes(), padTriggerKeys());"
        for rel in (SETTINGS, TV_SETTINGS):
            s = text(self.patch, rel)
            # global combo, per-app combo, mouse combo, mouse buttons
            self.assertEqual(4, s.count(src), rel)
        s = text(self.patch, SETTINGS)
        self.assertIn("final List<Integer> btnCodes = GamepadTriggerTargets.ruleSources(java.util.Arrays.asList(\n"
                      "                0x138, 0x139, 0x136, 0x137, 0x130, 0x131, 0x133, 0x134), padTriggerKeys());", s)
        self.assertIn("final List<Integer> codes = GamepadTriggerTargets.ruleSources(\n"
                      "                new ArrayList<>(ACT_BTN_NAMES.keySet()), padTriggerKeys());", s)
        tv = text(self.patch, TV_SETTINGS)
        self.assertIn("final List<Integer> codes = GamepadTriggerTargets.ruleSources(sortedBtnCodes(), padTriggerKeys());", tv)
        self.assertIn("if (GamepadTriggerTargets.axisTargetsFor(fromCode, keys)) {", tv)

    def test_remapped_onto_an_axis_source_is_shown(self):
        """A btn_axis rule also catches buttons remapped onto its source: the lists and a toast say so."""
        s = text(self.patch, REMAP)
        self.assertIn("GamepadTriggerTargets.remapAxisSuffix(mBtnAxis, entry.getValue())", s)
        self.assertIn("warnRemappedOnto(context, mCapturedEvdevCode, targetCode);", s)
        self.assertIn("GamepadTriggerTargets.remappedOnto(mRemaps, source)", s)
        tv = text(self.patch, TV_SETTINGS)
        self.assertIn("GamepadTriggerTargets.remapAxisSuffix(\n", tv)
        self.assertIn("GamepadTriggerTargets.remappedOnto(newVal, fromCode);", tv)

    def test_capture_puts_rules_back_on_stop(self):
        """Leaving Settings mid-capture (3 s Back to Nano) puts the remaps and btn_axis rules back."""
        s = text(self.patch, REMAP)
        i = s.index("public void onStop() {")
        body = s[i:s.index("\n    }\n", i)]
        self.assertLess(body.index("mCaptureDialog.isShowing()"), body.index("super.onStop();"))
        self.assertIn("GamepadTriggerTargets.restoreOnStop(isRemoving(), mListening,", body)
        self.assertIn("putBackOnLeave();", body)
        i = s.index("private void putBackOnLeave() {")
        body = s[i:s.index("\n    }\n", i)]
        self.assertIn("stopCaptureMode();", body)
        self.assertIn("restoreRemaps();", body)
        self.assertIn("} else if (mBtnAxisDisabled && writeBtnAxis()) {", body)
        self.assertIn("if (wasListening) mCaptureDialog.dismiss();", body)
        self.assertIn("mCaptureDialog = dialog;", s)
        # mRemapsDisabled stays set from the capture until the target is saved or cancelled
        self.assertIn("mRemapsDisabled stays\n        // set until the target is saved or cancelled", s)
        self.assertNotIn("        mRemapsDisabled = false;\n        stopCaptureMode();\n        dialog.setOnDismissListener(null);", s)

    def test_manage_path_capture_survives_the_fragment(self):
        """'Add new remap...': the manage dialog closing removes the fragment; its onStop must not end the
        capture just shown. Leaving Settings from there is caught by the activity's stop until the rules are
        saved, put back or the capture dialog is cancelled."""
        s = text(self.patch, REMAP)
        self.assertIn("        mCapturedEvdevCode = -1;\n"
                      "        // Called from the manage dialog, which closes and removes this fragment right after.\n"
                      "        watchActivity();\n", s)
        self.assertIn("                restoreRemaps();\n            }\n            unwatchActivity();\n        });", s)
        self.assertIn("@Override public void onActivityStopped(@NonNull Activity a) { putBackOnLeave(); }", s)
        self.assertIn("a.registerActivityLifecycleCallbacks(mLeaveWatch);", s)
        self.assertIn("mWatchedActivity.unregisterActivityLifecycleCallbacks(mLeaveWatch);", s)
        # restoreRemaps and saveRemaps both end the watch
        self.assertEqual(2, s.count("        mRemapsDisabled = false;\n        unwatchActivity();\n"))

    def test_btn_axis_keep_only_where_it_reaches(self):
        s = text(self.patch, SETTINGS)
        self.assertIn("if (!GamepadTriggerTargets.keepButtonUseful(btn, padTriggerKeys())) {\n"
                      "                                    applyButtonAxisRule(context, btn, axis, false);", s)
        self.assertIn("GamepadTriggerTargets.buttonAxisRule(btn, axis, keepButton)", s)

    def test_tv_remap_writes_axis_targets(self):
        s = text(self.patch, TV_SETTINGS)
        self.assertIn("codes.add(-GamepadTriggerTargets.ABS_BRAKE);", s)
        self.assertIn("setBtnAxis(GamepadTriggerTargets.btnAxisForTarget(btnAxis, fromCode, -toCode));", s)
        self.assertIn("newVal = GamepadTriggerTargets.remapForAxisTarget(current, fromCode);", s)

    def test_test_pages_light_the_triggers_from_the_pull(self):
        s = text(self.patch, TEST_PAGE)
        self.assertIn("GamepadTriggerTargets.pressed(mLtAxisDown, lt)", s)
        self.assertIn("updateDpadFromHat(KeyEvent.KEYCODE_BUTTON_R2, rtDown);", s)
        self.assertIn("event.getAxisValue(MotionEvent.AXIS_BRAKE));", s)
        tv = text(self.patch, TV_SETTINGS)
        self.assertIn("GamepadTriggerTargets.pressed(trigDown[t], pulls[t])", tv)

    def test_controller_lists_skip_gammapads_own_devices(self):
        """The Trigger Keys device (phys gammapad-triggers) is never offered as a controller to pick."""
        for rel in (SETTINGS, TV_SETTINGS):
            s = text(self.patch, rel)
            self.assertIn('if (ownPhys != null && ownPhys.startsWith("gammapad-")) continue;', s, rel)
            self.assertIn('if ("Thimsy Trigger Keys".equals(deviceName)) continue;', s, rel)

    def test_toolbox_leaves_the_switch_and_marker(self):
        """Toolbox's gamepad defaults never name the hidden switch or the migration marker."""
        s = arrangement.shipped_text(self.patch, TOOLBOX) or text(self.patch, TOOLBOX)
        if s is None:
            self.skipTest("Toolbox is not in the patch nor the AOSP tree")
        self.assertNotIn("digital_triggers", s)
        self.assertIsNone(re.search(r"gamepad\.triggers_v\d", s))
