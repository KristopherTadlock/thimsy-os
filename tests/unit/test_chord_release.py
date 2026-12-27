"""Every universal hotkey runs as its button is let go (the owner, 2026-12-27: "hotkeys are always on key
release"), and Start + Select + L1 + R1, RetroArch's own menu combo, runs none: PhoneWindowManager's own
text, cut out of the patch and run on the host with the keys a player presses. The rule itself is held to
Nano's and thimsy-padd's cases by test_device_keys; this is what PhoneWindowManager makes of it: which keys
the app gets, in which order, and when each action runs.
"""
import os
import tempfile

from tests import util
from tests.unit import test_screen_arrangement as arrangement

CHECK = os.path.join(util.TESTS, "fixtures/chord_release/ChordReleaseCheck.java")
POLICY = "frameworks/base/services/core/java/com/android/server/policy/"

KEYCODES = {"BUTTON_A": 96, "BUTTON_B": 97, "BUTTON_X": 99, "BUTTON_Y": 100, "BUTTON_L1": 102, "BUTTON_R1": 103,
            "BUTTON_L2": 104, "BUTTON_R2": 105, "BUTTON_THUMBL": 106, "BUTTON_THUMBR": 107, "BUTTON_START": 108,
            "BUTTON_SELECT": 109, "F10": 140, "DPAD_UP": 19, "DPAD_DOWN": 20, "DPAD_LEFT": 21, "DPAD_RIGHT": 22,
            "DPAD_CENTER": 23, "VOLUME_UP": 24, "VOLUME_DOWN": 25}
STUBS = {
    "com/android/server/policy/KeyEvent.java": """package com.android.server.policy;
public final class KeyEvent {
    public static final int ACTION_DOWN = 0, ACTION_UP = 1, KEYCODE_UNKNOWN = 0;
%s
    private final long down, time; private final int action, code, dev; private final boolean cancelled;
    KeyEvent(long down, long time, int action, int code, int dev, boolean cancelled) {
        this.down = down; this.time = time; this.action = action; this.code = code; this.dev = dev;
        this.cancelled = cancelled;
    }
    static KeyEvent obtain(KeyEvent e) { return new KeyEvent(e.down, e.time, e.action, e.code, e.dev, e.cancelled); }
    static KeyEvent changeTimeRepeat(KeyEvent e, long time, int repeat) {
        return new KeyEvent(e.down, time, e.action, e.code, e.dev, e.cancelled);
    }
    static boolean isGamepadButton(int code) { return code >= 96 && code <= 110; }
    static int keyCodeFromString(String s) {
        switch (s) {
%s
            default: return KEYCODE_UNKNOWN;
        }
    }
    public int getAction() { return action; }
    public int getKeyCode() { return code; }
    public int getDeviceId() { return dev; }
    public long getDownTime() { return down; }
    public long getEventTime() { return time; }
    public long getEventTimeNanos() { return time * 1000000L; }
    public boolean isCanceled() { return cancelled; }
}
""" % ("\n".join(f"    public static final int KEYCODE_{n} = {c};" for n, c in KEYCODES.items()),
       "\n".join(f'            case "{n}": return {c};' for n, c in KEYCODES.items())),
    "com/android/server/policy/Context.java":
        'package com.android.server.policy;\nfinal class Context { static final String INPUT_SERVICE = "input"; }\n',
    "android/util/SparseBooleanArray.java": """package android.util;
public final class SparseBooleanArray {
    private final java.util.Set<Integer> s = new java.util.HashSet<>();
    public boolean get(int k) { return s.contains(k); }
    public void put(int k, boolean v) { if (v) s.add(k); else s.remove(k); }
    public void delete(int k) { s.remove(k); }
    public void clear() { s.clear(); }
}
""",
    "android/os/ServiceManager.java": """package android.os;
public final class ServiceManager {
    public static Object getService(String n) {
        return n.equals("input") ? new com.android.server.input.InputManagerService() : null;
    }
}
""",
    "com/android/server/input/InputManagerService.java": """package com.android.server.input;
public final class InputManagerService {
    public void giveBackKey(com.android.server.policy.KeyEvent e) {
        com.android.server.policy.PhoneWindowManager.log.add(
                (e.getAction() == 0 ? "+" : "-") + com.android.server.policy.PhoneWindowManager.nameOf(e.getKeyCode())
                + " given from " + e.getDeviceId());
    }
}
""",
    # ThimsyDeviceKeys reads its table with org.json, which no key here asks for.
    "org/json/JSONException.java": "package org.json;\npublic class JSONException extends Exception { }\n",
    "org/json/JSONArray.java": """package org.json;
public class JSONArray {
    public int length() { return 0; }
    public JSONObject getJSONObject(int i) throws JSONException { throw new JSONException(); }
    public JSONObject optJSONObject(int i) { return null; }
    public String optString(int i) { return ""; }
    public Object opt(int i) { return null; }
    public String getString(int i) throws JSONException { throw new JSONException(); }
}
""",
    "org/json/JSONObject.java": """package org.json;
public class JSONObject {
    public JSONObject(String s) throws JSONException { throw new JSONException(); }
    public JSONObject getJSONObject(String k) throws JSONException { throw new JSONException(); }
    public JSONArray getJSONArray(String k) throws JSONException { throw new JSONException(); }
    public JSONObject optJSONObject(String k) { return null; }
    public JSONArray optJSONArray(String k) { return null; }
    public Object opt(String k) { return null; }
    public boolean has(String k) { return false; }
    public int length() { return 0; }
    public boolean isNull(String k) { return true; }
    public int getInt(String k) throws JSONException { throw new JSONException(); }
    public int optInt(String k, int d) { return d; }
    public boolean optBoolean(String k) { return false; }
    public boolean optBoolean(String k, boolean d) { return d; }
    public String getString(String k) throws JSONException { throw new JSONException(); }
    public String optString(String k) { return ""; }
    public String optString(String k, String d) { return d; }
    public java.util.Iterator<String> keys() { return new java.util.ArrayList<String>().iterator(); }
}
""",
}
METHODS = (
    "private boolean nanoPressChordMaySummon(KeyEvent event, boolean raisesMenu) {",
    "private static boolean nanoDropInput() {",
    "private static long nanoDropFenceNs() {",
    "private static boolean nanoMaybeComboKey(int keyCode) {",
    "private static boolean nanoIsDpadKey(int keyCode) {",
    "private static int nanoHotkeyButton(String action, int def) {",
    "private static int nanoHotkeyOf(int button, boolean disc) {",
    "private void nanoWaitsBegin() {",
    "private void nanoFnWait(KeyEvent event, int hotkey) {",
    "private void nanoStartQuitHold(int hotkey) {",
    "private void nanoChordKeyUp(KeyEvent event, int policyFlags, boolean nanoTrigger) {",
    "private void nanoRunHotkey(int hotkey, KeyEvent event, boolean nanoTrigger) {",
    "private void nanoPostAction(String action) {",
    "private void nanoGiveBack(ThimsyDeviceKeys.Waits.Wait kept, KeyEvent event) {",
)

# (what is pressed, what happens). The app's keys are +key and -key; the rest are the hotkeys.
COMBO = "+start | +select"
CASES = {
    "the function button's hotkeys, each at its own release": [
        ("+fn +r1 500 -r1 -fn", "save"),
        ("+fn +l1 -l1 -fn", "load"),
        ("+fn +r2 -r2 +l2 -l2 -fn", "ff | rewind"),
        ("+fn +x -x -fn", "disc"),
        ("+fn +r1 500", ""),   # nothing while it is held
    ],
    "the function button let go first": [
        ("+fn +r1 -fn 300 -r1", "save"),
        ("+fn +start -fn 300 -start", "applications"),
    ],
    "the function button's chords, each at the button's release": [
        ("+fn +start 500", ""),
        ("+fn +start -start -fn", "applications"),
        ("+fn +select -select -fn", "shader"),
        ("+fn +a -a -fn", "button map of 7"),
        ("+fn +y -y -fn", "screen_swap="),
        ("persist.gammaos.hotkeys.enable=0 +fn +start -start -fn", "applications"),
    ],
    "holds and lone taps are as they were": [
        ("+fn 100 -fn", "quick menu"),
        ("+fn 3100 -fn", "hold to quit"),
        ("+fn +r1 3100 -r1 -fn", "save"),   # a hotkey ends the hold
        (COMBO.replace(" | ", " ") + " 3100 -start -select", COMBO + " | hold to quit | -start | -select"),
    ],
    "the hotkey combo": [
        ("+start +select +r1 200", COMBO),
        ("+start +select +r1 -r1 -start -select", COMBO + " | save | -start | -select"),
        ("+start +select +r1 -start -select 300 -r1", COMBO + " | -start | -select | save"),
        ("+start +select +r2 -r2 -start -select", COMBO + " | ff | -start | -select"),
        ("+start +select +a -a -start -select", COMBO + " | +a | -a | -start | -select"),
    ],
    "Start + Select + L1 + R1 runs nothing and the app gets all four": [
        ("+start +select +l1 +r1 -r1 -l1 -select -start",
         COMBO + " | +l1 given from 7 | +r1 | -r1 | -l1 | -select | -start"),
        ("+start +select +r1 +l1 4000 -l1 -r1 -select -start",
         COMBO + " | +r1 given from 7 | +l1 | -l1 | -r1 | -select | -start"),   # the hold to quit does not run
        ("+l1 +r1 +start +select 4000 -select -start -l1 -r1",
         "+l1 | +r1 | +start | +select | -select | -start | -l1 | -r1"),
        # No hotkey until Start and Select are let go; the next chord has them again.
        ("+start +select +l1 +r1 -r1 -l1 +r1 -r1 +r2 -r2 -start -select +start +select +r1 -r1",
         COMBO + " | +l1 given from 7 | +r1 | -r1 | -l1 | +r1 | -r1 | -start | -select | " + COMBO + " | save"),
        # Start and Select let go while one shoulder button waits, then the other one: the app's, both.
        ("+start +select +l1 -start -select +r1 -r1 -l1",
         COMBO + " | -start | -select | +l1 given from 7 | +r1 | -r1 | -l1"),
        # A third button caught on the way runs nothing either, whichever came first.
        ("+start +select +l1 +l2 +r1 -r1 -l1 -l2 -start -select",
         COMBO + " | +l1 given from 7 | +r1 | -r1 | -l1 | -start | -select"),
        ("+start +select +r2 +l1 +r1 -r1 -l1 -r2", COMBO + " | +l1 given from 7 | +r1 | -r1 | -l1"),
        # Nor one that was pressed with the function button and is still held.
        ("+start +select +fn +r2 -fn +l1 +r1 -r1 -l1 -r2", COMBO + " | +l1 given from 7 | +r1 | -r1 | -l1"),
        # The two one after the other are two hotkeys.
        ("+start +select +l1 -l1 +r1 -r1", COMBO + " | load | save"),
    ],
    "another combo has no such rule": [
        ("combo=BUTTON_THUMBL+BUTTON_SELECT +l3 +select +l1 +r1 -l1 -r1", "+l3 | +select | load | save"),
    ],
    "the Quit Game Button": [
        ("persist.gammaos.hotkeys.quit=BUTTON_R1 +fn +r1 500 -r1 1000 -fn", ""),
        ("persist.gammaos.hotkeys.quit=BUTTON_R1 +fn +r1 1100 -r1 -fn", "quit"),
        ("persist.gammaos.hotkeys.quit=BUTTON_R1 persist.gammaos.hotkeys.quithold=0 +fn +r1 1100 -r1 -fn", "quit"),
        ("persist.gammaos.hotkeys.quit=BUTTON_R1 persist.gammaos.hotkeys.quithold=0 +fn +r1 1100", ""),
        ("persist.gammaos.hotkeys.quit=BUTTON_L1 +start +select +l1 500 +r1 2000 -r1 -l1",
         COMBO + " | +l1 given from 7 | +r1 | -r1 | -l1"),
        # On another button, held as the four are pressed.
        ("persist.gammaos.hotkeys.quit=BUTTON_R2 +start +select +r2 +l1 +r1 1500 -r1 -l1 -r2",
         COMBO + " | +l1 given from 7 | +r1 | -r1 | -l1"),
        # A button with another hotkey as well: the Quit Game Button counts, on Linux too (cases.json).
        ("persist.gammaos.hotkeys.quit=BUTTON_R2 +fn +r2 1100 -r2 -fn", "quit"),
    ],
    "what waited is forgotten, and no button is left stuck": [
        ("+fn +r1 menu -r1", ""),
        ("+start +select +r1 menu -r1", COMBO),
        ("+fn +r1 menu +r2 -r2 -r1", "ff"),
        ("+fn +r1 show_overlay=1 -r1", ""),
        ("+fn +r1 !-r1", ""),
        ("+fn +r1 persist.gammaos.hotkeys.enable=0 -r1", ""),
        # The release never came (Nano held the keys): the next press is its own.
        ("+start +select +r1 sys.gammaos.nano.drop_input=1 -r1 -start -select sys.gammaos.nano.drop_input=0 +r1 -r1",
         COMBO + " | +r1 | -r1"),
        ("+fn +r1 reset +r2", ""),
    ],
}


class ChordRelease(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.skip = None
        javac, cls.java = util.java_tools()
        if not (javac and cls.java):
            cls.skip = "no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts"
            return
        patch = util.thimsy_patch(text=True)
        pm = arrangement.section_post(patch, POLICY + "PhoneWindowManager.java")

        def method(signature):
            return arrangement.block(pm, "    " + signature, "\n    }\n") + "\n    }\n"

        cls.work = tempfile.mkdtemp(prefix="thimsy-chords-")
        with open(CHECK, encoding="utf-8") as f:
            text = f.read()
        for mark, part in {
            "@FIELDS@": arrangement.block(pm, "    private final android.util.SparseBooleanArray mNanoChordKeys =",
                                          "    private ThimsyHotkeyController mNanoHotkeys;"),
            "@METHODS@": "\n".join(method(s) for s in METHODS),
            "@RESET@": arrangement.block(pm, "        if (nanoChordKey && mNanoChordResetPending) {",
                                         "        // Thimsy: over a running app Back acts when it is let go."),
            "@CHORDS@": arrangement.block(pm, "        // Thimsy: the rest of a button used in an Anbernic chord",
                                          "        // A trigger policy key ends here"),
        }.items():
            assert text.count(mark) == 1, mark
            text = text.replace(mark, part)
        files = dict(STUBS)
        files["com/android/server/policy/PhoneWindowManager.java"] = text
        files["com/android/server/policy/ThimsyDeviceKeys.java"] = arrangement.new_file(
            patch, POLICY + "ThimsyDeviceKeys.java")
        sources = []
        for rel, body in files.items():
            sources.append(os.path.join(cls.work, "src", rel))
            os.makedirs(os.path.dirname(sources[-1]), exist_ok=True)
            with open(sources[-1], "w", encoding="utf-8") as f:
                f.write(body)
        cls.classes = os.path.join(cls.work, "classes")
        proc = util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", cls.classes, *sources], timeout=300)
        if proc.returncode:
            raise AssertionError("javac failed:\n" + proc.stdout + proc.stderr)

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "work", None):
            util.rmtree(cls.work)

    def setUp(self):
        super().setUp()
        if self.skip:
            self.skipTest(self.skip)

    def test_cases(self):
        path = os.path.join(self.work, "cases.txt")
        cases = [(name, keys, want) for name, group in CASES.items() for keys, want in group]
        with open(path, "w", encoding="utf-8") as f:
            f.write("".join(keys + "\n" for _, keys, _ in cases))
        proc = self.assertOk(util.run([self.java, "-cp", self.classes,
                                       "com.android.server.policy.PhoneWindowManager", path]))
        got = proc.stdout.split("\n")
        self.assertEqual(len(got), len(cases) + 1)
        for (name, keys, want), line in zip(cases, got):
            with self.subTest(name, keys=keys):
                self.assertEqual(line, want)
