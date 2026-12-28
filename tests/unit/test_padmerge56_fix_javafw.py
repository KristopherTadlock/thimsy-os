"""padmerge56 review fixes, Java framework cluster (PhoneWindowManager, ThimsyDeviceKeys,
the settings apps, mods/device-keys.json).

Findings JB1, JB2, JM1, JM2, JM3, JM4, Jm1, Jm2, Jm3, Nm5 of the review (see FINDINGS.md).
What can run on the host runs: ThimsyDeviceKeys' player-1 decision (test_padmerge56_phase4 compiles and
runs it), the shared Controller Enable / Merge rule of the two settings pages (compiled from the patch and
held to Nano's C++ rule on the same table), and the device table. The wiring in the AOSP files that have
no host build (PhoneWindowManager, the fragments, the Toolbox) is checked as patch text.
"""
import json
import os
import pathlib
import re
import shutil
import subprocess
import tempfile
import unittest

from tests import util
from tests.unit import test_screen_arrangement as arrangement
from tests.unit.padmerge56_tier import slow_tier

ROOT = pathlib.Path(__file__).resolve().parents[2]
LP = "packages/apps/LineageParts/src/org/lineageos/lineageparts/input/"
TV = "packages/apps/TvSettings/Settings/src/com/android/tv/settings/gammaos/"
HELPER_LP = LP + "GamepadTriggerTargets.java"
SETTINGS = LP + "GamepadSettings.java"
TV_SETTINGS = TV + "GamepadSettingsFragment.java"
TOOLBOX = "packages/apps/Settings/src/com/android/settings/handheld/GammaOSToolboxFragment.java"
TOOLBOX_XML = "packages/apps/Settings/res/xml/gammaos_toolbox.xml"
PWM = "frameworks/base/services/core/java/com/android/server/policy/PhoneWindowManager.java"
NANO_SLOTS = "frameworks/base/cmds/gammaos-nano/NanoSlots.h"

# (stored new key, stored old key) -> Merge on. One table for Java and C++.
MERGE_CASES = [
    ("", "", True),            # fresh install: on (owner requirement 1)
    ("1", "", True),
    ("0", "", False),
    ("", "0", False),          # a stored Off from an older build carries over (section 14)
    ("", "false", False),
    ("", "off", False),
    ("", "1", True),
    ("1", "0", True),          # the new key wins once stored
    ("0", "1", False),
    ("garbage", "0", True),    # a stored but unknown new value wins, and unknown reads as the default
    ("", "garbage", True),
    ("true", "", True),
    ("no", "", False),
]
# stored Controller Enable -> on. Anything stored other than "1" is Off (Q2); nothing stored is on (Q1).
ENABLE_CASES = [("", True), ("1", True), ("0", False), ("false", False), ("true", False), ("2", False),
                ("on", False)]


def j(s):
    return '"' + s + '"'


JAVA_HARNESS = """
package org.lineageos.lineageparts.input;
public class MergeEnableCheck {
    public static void main(String[] a) {
        StringBuilder out = new StringBuilder();
%s
        System.out.print(out);
    }
}
""" % "\n".join(
    [f'        out.append("merge {n}|{o}|").append(GamepadTriggerTargets.mergeOn({j(n)}, {j(o)}) ? 1 : 0).append("\\n");'
     for n, o, _ in MERGE_CASES]
    + [f'        out.append("enable {v}|").append(GamepadTriggerTargets.controllerEnableOn({j(v)}) ? 1 : 0).append("\\n");'
       for v, _ in ENABLE_CASES]
    + ['        out.append("enable null|").append(GamepadTriggerTargets.controllerEnableOn(null) ? 1 : 0).append("\\n");',
       '        out.append("merge null|").append(GamepadTriggerTargets.mergeOn(null, null) ? 1 : 0).append("\\n");'])

CPP_HARNESS = """
#include <cstdio>
#include "NanoSlots.h"
int main() {
%s
    return 0;
}
""" % "\n".join(
    [f'    std::printf("merge {n}|{o}|%d\\n", android::nanoslots::mergeOn({j(n)}, {j(o)}) ? 1 : 0);'
     for n, o, _ in MERGE_CASES]
    + [f'    std::printf("enable {v}|%d\\n", android::nanoslots::enableOn({j(v)}) ? 1 : 0);'
       for v, _ in ENABLE_CASES])


def expected_lines(with_null):
    lines = [f"merge {n}|{o}|{int(w)}" for n, o, w in MERGE_CASES]
    lines += [f"enable {v}|{int(w)}" for v, w in ENABLE_CASES]
    if with_null:
        lines += ["enable null|1", "merge null|1"]
    return lines


@slow_tier
class SharedRule(util.TestCase):
    """The Controller Enable and Merge rules of LineageParts and TvSettings, and Nano's, agree (Jm2, JM1)."""

    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)

    def test_java_rule(self):
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac/java (set JAVA_HOME)")
        helper = arrangement.new_file(self.patch, HELPER_LP)
        self.assertIsNotNone(helper, f"the patch doesn't create {HELPER_LP}")
        work = pathlib.Path(tempfile.mkdtemp(prefix="pad56-fw-"))
        try:
            (work / "GamepadTriggerTargets.java").write_text(helper)
            (work / "MergeEnableCheck.java").write_text(JAVA_HARNESS)
            classes = work / "classes"
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", str(classes),
                                    str(work / "GamepadTriggerTargets.java"),
                                    str(work / "MergeEnableCheck.java")], timeout=300))
            proc = self.assertOk(util.run([java, "-cp", str(classes),
                                           "org.lineageos.lineageparts.input.MergeEnableCheck"]))
            self.assertEqual(proc.stdout.split("\n")[:-1], expected_lines(True))
        finally:
            util.rmtree(str(work))

    def test_nano_rule_is_the_same_table(self):
        """NanoSlots.h's mergeOn / enableOn give the same answers on the same cases (one rule, both builds)."""
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
        header = arrangement.new_file(self.patch, NANO_SLOTS)
        self.assertIsNotNone(header)
        work = pathlib.Path(tempfile.mkdtemp(prefix="pad56-fw-"))
        try:
            (work / "NanoSlots.h").write_text(header)
            (work / "h.cpp").write_text(CPP_HARNESS)
            built = subprocess.run(["g++", "-std=c++17", "-I", str(work), str(work / "h.cpp"),
                                    "-o", str(work / "h")], capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
            ran = subprocess.run([str(work / "h")], capture_output=True, text=True)
            self.assertEqual(ran.stdout.split("\n")[:-1], expected_lines(False))
        finally:
            util.rmtree(str(work))


class SettingsPages(util.TestCase):
    """Wiring in the fragments, as patch text: a file the patch changes shows only its hunks here (the
    AOSP tree at BASE is not needed, nor available), so each check names text a fix put in a hunk."""

    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)

    def post(self, rel):
        text = arrangement.section_post(self.patch, rel)
        self.assertIsNotNone(text, rel)
        return text

    def has(self, text, needle, where=""):
        """assertIn without dumping the whole file when it fails."""
        self.assertTrue(needle in text, f"{where}: missing {needle!r}")

    def lacks(self, text, needle, where=""):
        self.assertFalse(needle in text, f"{where}: still has {needle!r}")

    def test_pages_read_through_the_shared_rule(self):
        """Jm2: Controller Enable defaults on where unset, Merge reads the shared key with the old-key fallback."""
        for rel in (SETTINGS, TV_SETTINGS):
            s = self.post(rel)
            self.lacks(s, "getInt(PROP_ENABLE", rel)
            self.lacks(s, "getInt(PROP_MERGE", rel)
            self.has(s, 'PROP_MERGE = "persist.gammaos.gamepad.merge_external";', rel)
            self.has(s, 'PROP_MERGE_OLD = "persist.gammaos.gamepad.merge";', rel)
            self.has(s, 'GamepadTriggerTargets.controllerEnableOn(SystemProperties.get(PROP_ENABLE, ""))', rel)
            self.has(s, 'GamepadTriggerTargets.mergeOn(SystemProperties.get(PROP_MERGE, ""),\n'
                        '                SystemProperties.get(PROP_MERGE_OLD, ""))', rel)
            # every read of Controller Enable in the page (load, refresh, the hide-source test) goes through it
            self.assertGreaterEqual(s.count("controllerEnableOn()"), 4, rel)
            self.assertGreaterEqual(s.count("mergeOn()"), 3, rel)
            # Nano's External Controllers screen toggles Merge too: the page re-reads it when it comes back
            self.has(s, "mMergePref.setChecked(mergeOn());   // Nano's External Controllers screen sets it too", rel)

    def test_merge_description_is_no_longer_false(self):
        """Jm2: 'Combine all controllers into one virtual gamepad' is not what Merge does any more. The text is
        a string resource now (test_padmerge56_fix_outside.Resources, translated); no Java copy of it is left."""
        for rel in (SETTINGS, TV_SETTINGS, TOOLBOX):
            s = self.post(rel)
            self.lacks(s, "On: the first controller you connect plays as player 1", rel)
            self.lacks(s, "MERGE_SUMMARY", rel)

    def test_identity_rows_are_gone(self):
        """Jm2 / Q3: no name, VID/PID or preset to edit; nothing writes the retired identity properties."""
        for rel in (SETTINGS, TV_SETTINGS):
            s = self.post(rel)
            for gone in ("showCustomDeviceIdentityDialog", "applyDevicePreset", "DEVICE_PRESETS",
                         "PROP_DEVICE_NAME", "PROP_DEVICE_VID", "PROP_DEVICE_PID", "case KEY_DEVICE_PRESET"):
                self.lacks(s, gone, rel)
            # the identity category is out of the XML (test_padmerge56_fix_outside), so nothing hides it in Java
            self.lacks(s, "mDevicePresetPref", rel)
            # padTriggerKeys() passes no identity: the fixed 045e:0b13 is all there is
            self.has(s, '                "", "");', rel)
        s = self.post(TOOLBOX)
        self.lacks(s, "deviceName.setVisible(false);")   # its XML row is gone
        self.lacks(s, 'DEFAULTS.put("persist.gammaos.gamepad.device_name"')

    def test_vibration_test_uses_player_one(self):
        """Jm3: the gammapad node the pages use is slot 1's (phys :p1) or the plain pre-slots pad, never slot N."""
        for rel in (SETTINGS, TV_SETTINGS):
            s = self.post(rel)
            i = s.index("private String getGammaPadVirtualName(")
            body = s[i:s.index("\n    }\n", i)]
            self.has(body, '"gammapad-virtual:p1".equals(phys)', rel)
            self.has(body, '"gammapad-virtual".equals(phys)', rel)
            self.lacks(body, 'phys.contains("gammapad-virtual")', rel)
            self.has(s, '|| "Thimsy Player 1".equals(name)', rel)

    def test_toolbox_merge_switch_shows_and_writes_the_real_key(self):
        """JM1: the XML switch's key is the old one; it shows On on a fresh install and writes the shared key."""
        s = self.post(TOOLBOX)
        self.lacks(s, 'DEFAULTS.put("persist.gammaos.gamepad.merge",')
        self.has(s, 'DEFAULTS.put("persist.gammaos.gamepad.enable", "1");')
        self.has(s, "if (MERGE_XML_KEY.equals(key) && pref instanceof SwitchPreference) {\n"
                    "                bindMergeSwitch((SwitchPreference) pref);\n"
                    "                continue;")
        i = s.index("private void bindMergeSwitch(")
        body = s[i:s.index("\n    }\n", i)]
        self.has(body, 'SystemProperties.get(MERGE_KEY, "")')
        self.has(body, 'SystemProperties.get(MERGE_XML_KEY, "")')
        self.has(body, "default:\n                on = true;")   # nothing stored: on
        self.has(body, 'SystemProperties.set(MERGE_KEY, (Boolean) newValue ? "1" : "0");')
        self.lacks(s, "SystemProperties.set(MERGE_XML_KEY")
        self.has(s, 'MERGE_XML_KEY = "persist.gammaos.gamepad.merge";')
        self.has(s, 'MERGE_KEY = "persist.gammaos.gamepad.merge_external";')

    def test_toolbox_alias_names_a_real_switch(self):
        """JM1: the preference the Toolbox rebinds is in the XML with that key (the alias would otherwise do nothing)."""
        xml = arrangement.shipped_text(self.patch, TOOLBOX_XML)
        if xml is None:
            self.skipTest(f"no AOSP tree at {util.AOSP}")
        self.assertRegex(xml, r'<SwitchPreference\s+android:key="persist\.gammaos\.gamepad\.merge"')


class DeviceTable(util.TestCase):
    def test_null_phys_is_only_for_usb_pads_and_the_decision_is_recorded(self):
        """Nm5: phys_contains null stays where an external pad can share the identity (USB), and says why."""
        table = json.loads((ROOT / "mods/device-keys.json").read_text(encoding="utf-8"))
        nulls = []
        for dev in table["devices"]:
            pad = dev.get("built_in_pad")
            if pad and "phys_contains" in pad and pad["phys_contains"] is None:
                nulls.append(dev["id"])
                self.assertEqual(pad.get("bus"), "usb", dev["id"])
                self.assertIn("phys_contains unverified", dev["verified"], dev["id"])
        self.assertEqual(sorted(nulls), ["ayaneo-pocketmicro", "gamemt-e6max"])
        note = table["note"]
        self.assertIn("Decision (padmerge56 review): null stays", note)
        self.assertIn("never reads built_in_pad", note)
        self.assertIn("locks them out of every menu", note)

    def test_java_does_not_read_built_in_pad(self):
        """Nm5: the decision above holds only while ThimsyDeviceKeys ignores built_in_pad."""
        keys = arrangement.new_file(util.thimsy_patch(text=True),
                                    "frameworks/base/services/core/java/com/android/server/policy/ThimsyDeviceKeys.java")
        self.assertIsNotNone(keys)
        self.assertNotIn("built_in_pad", keys)


HELD_HARNESS = r"""
package com.android.server.policy;
import java.util.*;
public class HeldCheck {
    static int fails = 0;
    static void check(boolean cond, String what) {
        if (!cond) { System.out.println("FAIL " + what); fails++; }
    }
    // A fake InputReader: held.get(device) = the keycodes down on it; a negative device id is the
    // any-device query, exactly as getKeyCodeState(-1, ...) answers.
    static final class Fake implements ThimsyDeviceKeys.KeyStateQuery {
        final Map<Integer, Set<Integer>> held = new HashMap<>();
        final List<Integer> asked = new ArrayList<>();
        void down(int device, int key) { held.computeIfAbsent(device, d -> new HashSet<>()).add(key); }
        public int state(int deviceId, int keyCode) {
            asked.add(deviceId);
            if (deviceId < 0) {
                for (Set<Integer> keys : held.values()) if (keys.contains(keyCode)) return 1;
                return 0;
            }
            Set<Integer> keys = held.get(deviceId);
            return keys != null && keys.contains(keyCode) ? 1 : 0;
        }
    }
    static final int A = 96;
    public static void main(String[] args) {
        // devices: -1 the virtual keyboard (answers player 1), 1 Thimsy Player 1, 2 Thimsy Player 2, 5 the
        // built-in function-button node
        final ThimsyDeviceKeys.PlayerOneSnapshot snap = new ThimsyDeviceKeys.PlayerOneSnapshot(true, 0,
                new int[] {-1, 1, 2, 5}, new boolean[] {true, true, false, true});
        final int[] supplied = {0};
        java.util.function.Supplier<ThimsyDeviceKeys.PlayerOneSnapshot> sup = () -> { supplied[0]++; return snap; };

        Fake f = new Fake();
        check(!ThimsyDeviceKeys.heldOnPlayerOne(f, sup, A) && supplied[0] == 0 && f.asked.size() == 1,
                "nothing held: one any-device query, the snapshot is not even read");
        f.down(2, A);
        f.asked.clear();
        check(!ThimsyDeviceKeys.heldOnPlayerOne(f, sup, A),
                "JF1: player 2 holding A does not count as player 1 holding it (id -1 is any device)");
        check(f.asked.size() > 1 && f.asked.get(0) == -1 && !f.asked.subList(1, f.asked.size()).contains(-1),
                "JF1: one any-device query, then the walk asks real devices only: " + f.asked);
        f.down(1, A);
        check(ThimsyDeviceKeys.heldOnPlayerOne(f, sup, A), "player 1 holding A counts");
        f = new Fake();
        f.down(5, A);
        check(ThimsyDeviceKeys.heldOnPlayerOne(f, sup, A), "the built-in function node counts");
        // gammapad off (Controller Enable off): player 1's devices only, there too
        final ThimsyDeviceKeys.PlayerOneSnapshot off = new ThimsyDeviceKeys.PlayerOneSnapshot(false, 0,
                new int[] {1, 2}, new boolean[] {true, false});
        f = new Fake();
        f.down(2, A);
        check(!ThimsyDeviceKeys.heldOnPlayerOne(f, () -> off, A), "gammapad off: another player's key does not count");
        f.down(1, A);
        check(ThimsyDeviceKeys.heldOnPlayerOne(f, () -> off, A), "gammapad off: player 1's does");

        // A key goes by its press until it is let go, whatever its device is by then.
        ThimsyDeviceKeys.Presses presses = new ThimsyDeviceKeys.Presses();
        final int none = ThimsyDeviceKeys.Presses.UNKNOWN;
        check(presses.answer(1, A, true) == none, "a release whose press was not seen");
        presses.press(1, A, true);
        presses.press(2, A, false);
        check(presses.answer(1, A, false) == 1 && presses.answer(2, A, false) == 0, "each device's own press");
        check(presses.answer(1, A + 1, false) == none, "another key");
        check(presses.held(f, A) && !presses.held(f, A + 1), "player 1's press, still down");
        check(presses.answer(1, A, true) == 1 && presses.answer(1, A, true) == none, "forgotten once let go");
        check(!presses.held(f, A), "player 2's press is not player 1's hold");
        presses.press(2, A, true);
        check(presses.answer(2, A, false) == 1, "a new press has its own answer");
        for (int i = 0; i < 40; i++) presses.press(3, 200 + i, true);   // releases that never came
        check(presses.answer(2, A, false) == none && presses.answer(3, 239, false) == 1, "the oldest goes");

        // JF3: an unseen id rebuilds the snapshot, at most every 100 ms; an id no device has is no player 1's
        check(!ThimsyDeviceKeys.unknownIdRebuilds(1099, 1000) && ThimsyDeviceKeys.unknownIdRebuilds(1100, 1000),
                "JF3: rebuild at most every 100 ms");
        check(ThimsyDeviceKeys.unseenDeviceIsPlayerOne(7, true, true), "known device: its own answer (yes)");
        check(!ThimsyDeviceKeys.unseenDeviceIsPlayerOne(7, true, false), "known device: its own answer (no)");
        check(!ThimsyDeviceKeys.unseenDeviceIsPlayerOne(7, false, true),
                "JF3: a device Android does not list yet is not player 1");
        check(ThimsyDeviceKeys.unseenDeviceIsPlayerOne(0, false, false),
                "JF3: id 0 is no device (an injected key): as before");
        System.out.println(fails == 0 ? "0 failed" : fails + " failed");
        if (fails != 0) System.exit(1);
    }
}
"""


@slow_tier
class PlayerOneHeldWalk(util.TestCase):
    """JF1 / JF3: the held-button walk, run against a fake InputReader on the host."""

    def test_held_walk_and_unknown_ids(self):
        from tests.unit.test_padmerge56_phase4 import ORG_JSON_STUBS
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac/java (set JAVA_HOME)")
        keys = arrangement.new_file(util.thimsy_patch(text=True), PWM.rsplit("/", 1)[0] + "/ThimsyDeviceKeys.java")
        self.assertIsNotNone(keys)
        work = pathlib.Path(tempfile.mkdtemp(prefix="pad56-held-"))
        try:
            src = work / "src"
            for rel, text in ORG_JSON_STUBS.items():
                path = src / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(text)
            policy = src / "com/android/server/policy"
            policy.mkdir(parents=True)
            (policy / "ThimsyDeviceKeys.java").write_text(keys)
            (policy / "HeldCheck.java").write_text(HELD_HARNESS)
            classes = work / "classes"
            classes.mkdir()
            self.assertOk(util.run([javac, "-nowarn", "-d", str(classes)] + [str(p) for p in src.rglob("*.java")],
                                   timeout=300))
            proc = self.assertOk(util.run([java, "-cp", str(classes), "com.android.server.policy.HeldCheck"]))
            self.assertIn("0 failed", proc.stdout)
        finally:
            util.rmtree(str(work))

    def test_pwm_wiring(self):
        """The wiring (no host build of PhoneWindowManager): the walk and the unknown-id rebuild are used."""
        patch = util.thimsy_patch(text=True)
        pm = arrangement.section_post(patch, PWM)
        self.assertIsNotNone(pm)
        key = pm[pm.index("private boolean nanoPlayerOneKey(KeyEvent event) {"):]
        key = key[:key.index("\n    }\n")]
        self.assertIn("ThimsyDeviceKeys.unknownIdRebuilds(now, s.builtMs)", key)
        self.assertIn("nanoBuildPlayerOneSnapshot(now).lookup(deviceId)", key)
        self.assertIn("ThimsyDeviceKeys.unseenDeviceIsPlayerOne(deviceId,", key)
        self.assertNotIn("SystemProperties", key)
        # JF8 (a lost bit logs a slot's warning twice: benign, so no behavioural test; the update is atomic)
        self.assertNotIn("mNanoSlotWarned |=", pm)
        self.assertIn("mNanoSlotWarned.getAndUpdate(bits -> bits | (1 << slot))", pm)


class PlayerStrings(util.TestCase):
    """JF4: the ABXY Swap rows say "player 1 only", and nothing still says one merged/single virtual pad,
    in the three default files and in every locale that translated them (an English copy of the old text
    in a locale would shadow the new default, so those are removed, as for the Merge text)."""

    @classmethod
    def setUpClass(cls):
        from tests.unit import test_padmerge56_fix_outside as outside
        cls.o = outside
        patch = util.thimsy_patch(text=True)
        cls.lp = outside.sections(patch, ("packages/apps/LineageParts/res/values",))
        cls.st = outside.sections(patch, ("packages/apps/Settings/res/values",))
        cls.tv = outside.sections(patch, ("packages/apps/TvSettings/Settings/res/values",))

    def test_defaults(self):
        o = self.o
        lp = self.lp["packages/apps/LineageParts/res/values/gamepad_strings.xml"]
        st = self.st["packages/apps/Settings/res/values/strings.xml"]
        tv = self.tv["packages/apps/TvSettings/Settings/res/values/strings.xml"]
        for name, (_, added) in (("gamepad_abxy_swap_summary", lp), ("gammaos_toolbox_gamepad_abxy_swap_summary", st),
                                 ("gamepad_abxy_swap_summary", tv), ("gammaos_toolbox_gamepad_abxy_swap_summary", tv)):
            text = o.string_of(added, name)
            self.assertIsNotNone(text, name)
            self.assertIn("player 1 only", text, name)
            self.assertIn("by position", text, name)
        for added in (lp[1], tv[1]):
            self.assertNotIn("single virtual", o.string_of(added, "gamepad_enable_summary"))
        for added in (st[1], tv[1]):
            text = o.string_of(added, "gammaos_toolbox_category_gamepad_description")
            self.assertNotIn("single virtual", text)
            self.assertNotIn("merges them", text)
            self.assertIn("each player", text)

    def test_settings_locales_translate_both_rows(self):
        o = self.o
        n = 0
        for rel, (removed, added) in self.st.items():
            if not rel.endswith("/gammaos_toolbox_strings.xml") or o.locale_of(rel) is None:
                continue
            loc = o.locale_of(rel)
            old = o.string_of(removed, "gammaos_toolbox_gamepad_abxy_swap_summary")
            if old is None:
                continue
            n += 1
            new = o.string_of(added, "gammaos_toolbox_gamepad_abxy_swap_summary")
            unesc = lambda x: re.sub(r"\\u([0-9a-fA-F]{4})", lambda m: chr(int(m.group(1), 16)), x)
            self.assertTrue(new and unesc(new) != unesc(old) and len(unesc(new)) > len(unesc(old)), loc)
            # the first sentence is the translation it had, and the new one is not the English
            self.assertTrue(unesc(new).startswith(unesc(old)[:-1]), loc)
            self.assertNotIn("player 1 only", new, loc)
            oldc = o.string_of(removed, "gammaos_toolbox_category_gamepad_description")
            newc = o.string_of(added, "gammaos_toolbox_category_gamepad_description")
            self.assertTrue(newc and newc != oldc, loc)
            self.assertNotIn("single virtual", newc, loc)
        self.assertEqual(n, 58)

    def test_lineageparts_locales(self):
        o = self.o
        translated = set()
        copies = 0
        for rel, (removed, added) in self.lp.items():
            if not rel.endswith("/gamepad_strings.xml") or o.locale_of(rel) is None:
                continue
            loc = o.locale_of(rel)
            for name in ("gamepad_abxy_swap_summary", "gamepad_enable_summary"):
                old = o.string_of(removed, name)
                new = o.string_of(added, name)
                self.assertIsNotNone(old, f"{loc} {name}: no line replaced or removed")
                if "\\u2194B and X" in old or old == "Grab physical controllers and expose a single virtual gamepad":
                    self.assertIsNone(new, f"{loc} {name}: an English copy of the old text must go, not stay")
                    copies += 1
                else:
                    self.assertTrue(new and new != old, f"{loc} {name}")
                    self.assertNotIn("single virtual", new)
                    translated.add((loc, name))
        self.assertEqual({l for l, n in translated if n == "gamepad_abxy_swap_summary"},
                         {"ar", "de", "es", "fr", "it", "ja", "ko", "ru", "zh-rCN", "zh-rTW"})
        self.assertEqual({l for l, n in translated if n == "gamepad_enable_summary"}, o.LP_TRANSLATED)
        self.assertEqual(copies, (65 - 10) + (65 - 16))

    def test_added_lines_are_valid_android_xml(self):
        import xml.etree.ElementTree as ET
        names = ("gamepad_abxy_swap_summary", "gamepad_enable_summary", "gammaos_toolbox_gamepad_abxy_swap_summary",
                 "gammaos_toolbox_category_gamepad_description")
        n = 0
        for table in (self.lp, self.st, self.tv):
            for rel, (removed, added) in table.items():
                for line in added:
                    if not any(f'name="{x}"' in line for x in names):
                        continue
                    n += 1
                    node = ET.fromstring(f"<resources>{line}</resources>")[0]
                    body = node.text or ""
                    self.assertTrue(body.strip(), rel)
                    self.assertIsNone(re.search(r"(?<!\\)'", body), f"{rel}: unescaped apostrophe")
        # LP: 3 defaults? no: the default gets abxy + enable; 10 + 16 translated. Settings: default 2 + 58 * 2.
        # TvSettings: abxy x2, enable, category.
        self.assertEqual(n, (2 + 10 + 16) + (2 + 58 * 2) + 4)



if __name__ == "__main__":
    unittest.main()
