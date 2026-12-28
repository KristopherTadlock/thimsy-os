"""Every universal hotkey runs as its button is let go (the owner, 2026-12-27: "hotkeys are always on key
release"), and Start + Select + L1 + R1 runs none but opens the emulator's own menu: PhoneWindowManager's own
text, cut out of the patch and run on the host with the keys a player presses. Back's 3 s hold, which another
key pressed with it ends, is run the same way. The rule itself is held to
Nano's and thimsy-padd's cases by test_device_keys; this is what PhoneWindowManager makes of it: which keys
the app gets, in which order, and when each action runs.
"""
import itertools
import os
import tempfile

from tests import util
from tests.unit import test_screen_arrangement as arrangement

CHECK = os.path.join(util.TESTS, "fixtures/chord_release/ChordReleaseCheck.java")
POLICY = "frameworks/base/services/core/java/com/android/server/policy/"

KEYCODES = {"BUTTON_A": 96, "BUTTON_B": 97, "BUTTON_X": 99, "BUTTON_Y": 100, "BUTTON_L1": 102, "BUTTON_R1": 103,
            "BUTTON_L2": 104, "BUTTON_R2": 105, "BUTTON_THUMBL": 106, "BUTTON_THUMBR": 107, "BUTTON_START": 108,
            "BUTTON_SELECT": 109, "F10": 140, "DPAD_UP": 19, "DPAD_DOWN": 20, "DPAD_LEFT": 21, "DPAD_RIGHT": 22,
            "DPAD_CENTER": 23, "VOLUME_UP": 24, "VOLUME_DOWN": 25, "BACK": 4, "BUTTON_MODE": 110, "HOME": 3}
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
    static KeyEvent changeAction(KeyEvent e, int action) {
        return new KeyEvent(e.down, e.time, action, e.code, e.dev, e.cancelled);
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
    public int getRepeatCount() { return 0; }
    // The one key with no keycode here: the second code a TrimUI Brick's Menu button may send.
    public int getScanCode() { return code == KEYCODE_UNKNOWN ? 0x100 : 0; }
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
    public int size() { return s.size(); }
    public int keyAt(int i) { return new java.util.ArrayList<>(s).get(i); }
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
        com.android.server.policy.PhoneWindowManager.toApp(e, " given from " + e.getDeviceId());
    }
}
""",
    # As PhoneWindowManager's Back hold names them.
    "android/os/SystemProperties.java": """package android.os;
public final class SystemProperties {
    public static boolean getBoolean(String k, boolean d) { return k.equals("sys.gammaos.minimal_boot") || d; }
}
""",
    "android/os/SystemClock.java":
        "package android.os;\npublic final class SystemClock { public static long uptimeMillis() { return 0; } }\n",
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
    "private ThimsyDeviceKeys.PlayerOneSnapshot nanoPlayerOneSnapshot() {",
    "private ThimsyDeviceKeys.PlayerOneSnapshot nanoBuildPlayerOneSnapshot(long now) {",
    "private ThimsyDeviceKeys.Device nanoKeyDevice(boolean gammapadRunning, InputDevice dev) {",
    "private boolean nanoPlayerOneKey(KeyEvent event) {",
    "private boolean nanoPlayerOnePress(KeyEvent event, int policyFlags) {",
    "private boolean nanoGuestKey(KeyEvent event, int policyFlags) {",
    "private boolean nanoHeldOnPlayerOne(int keyCode) {",
    "private boolean nanoPressChordMaySummon(KeyEvent event, boolean raisesMenu) {",
    "private static String nanoLaunchId() {",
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
    "private void nanoComboKeyUp(ThimsyDeviceKeys.ComboState s, int[] combo, KeyEvent event, boolean mayRun,",
    "private boolean nanoPassesCombo(KeyEvent event) {",
    "private boolean nanoOtherController(int deviceId, int chordDevice) {",
    "private boolean nanoHeldOnController(int keyCode, int chordDevice) {",
    "private boolean nanoOtherPadButtonHeld(int[] combo, int deviceId) {",
    "private boolean nanoComboButtonHeld(int keyCode, int deviceId) {",
    "private boolean nanoComboKey(ThimsyDeviceKeys.ComboState s, int[] combo, KeyEvent event, int policyFlags) {",
    "private void nanoRunHotkey(int hotkey, KeyEvent event, boolean nanoTrigger) {",
    "private void nanoPostAction(String action) {",
    "private void nanoLetGo(KeyEvent event) {",
    "private void nanoGiveBack(ThimsyDeviceKeys.Waits.Wait kept, KeyEvent event) {",
    "private static void nanoSendKey(KeyEvent key, KeyEvent event) {",
)

# (what is pressed, what happens). The app's keys are +key and -key; the rest are the hotkeys.
COMBO = "+start | +select"
SHARED = "shared_back=1 "   # Back doubles as the function button (TrimUI Brick, RG405M, Retroid Pocket Classic)
# Keeping L1 or R1 lets go of Start and Select in the app (the dispatcher cancels them), so they are given back first.
AGAIN = COMBO + " | +start given from 7 | +select given from 7"
MENU = "app=emulator_with_a_menu "   # an app whose hotkey profile has a "menu" action
ON_SELECT = "app=emulator_with_a_menu_on_select "   # and one that opens it at Select's press too (Flycast)
# The app lets go of the ones it has as the last of the four is pressed.
GONE = COMBO + " | -start given from 7 | -select given from 7"
L1_GONE = COMBO + " | +l1 | -start given from 7 | -select given from 7 | -l1 given from 7"
FOUR = ("start", "select", "l1", "r1")
OFF = "gammapad=0 "   # Controller Enable off
TWO = OFF + "handheld=1 "   # and a handheld with two controllers: its own pad, the merged one, and player 2's ("@2")
UNMERGED = "persist.gammaos.gamepad.merge_external=0 "
# (settings, pressed, let go under Nano's menu, the launch after it): the game ended by itself meanwhile.
ENDED = ("%s sys.gammaos.nano.launch_time=1 %s 300 sys.gammaos.nano.drop_input=1 %s "
         "sys.gammaos.nano.launch_time=%d sys.gammaos.nano.drop_input=0")


def orders(app):
    """L1, R1, Start and Select pressed in each of the 24 orders, then let go in the same one."""
    for keys in itertools.permutations(FOUR):
        first, last = keys[:3], keys[3]
        # L1 or R1 on Start + Select waits for its own hotkey, and lets go of the two in the app.
        kept = {keys[2]} if set(keys[:2]) == {"start", "select"} else set()
        want = [f"+{k}" for k in first if k not in kept]
        if app:   # the last one stays from the app, which lets go of the others
            want += [f"-{k} given from 7" for k in FOUR if k in first and k not in kept]
            if app == MENU or last == "select":
                want.append("menu")
        else:
            want += [f"+{k} given from 7" for k in FOUR if k in first] if kept else []
            want += [f"+{last}"] + [f"-{k}" for k in keys]
        yield (app + " ".join(f"+{k}" for k in keys) + " " + " ".join(f"-{k}" for k in keys), " | ".join(want))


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
        ("+fn 3100 -fn", "quit"),
        ("+fn +r1 3100 -r1 -fn", "save"),   # a hotkey ends the hold
        (COMBO.replace(" | ", " ") + " 3100 -start -select", COMBO + " | quit | -start | -select"),
    ],
    "the hotkey combo": [
        ("+start +select +r1 200", COMBO),
        ("+start +select +r1 -r1 -start -select", COMBO + " | save | -start | -select"),
        ("+start +select +r1 -start -select 300 -r1", COMBO + " | -start | -select | save"),
        ("+start +select +r2 -r2 -start -select", COMBO + " | ff | -start | -select"),
        ("+start +select +a -a -start -select", COMBO + " | +a | -a | -start | -select"),
    ],
    "over an emulator with a menu Start + Select + L1 + R1 opens it, once, in every order": list(orders(MENU)),
    "one that opens its menu at Select's press gets the key only when Select stays from it": list(orders(ON_SELECT)),
    "over an emulator with a menu": [
        (MENU + "+start +select +l1 +r1 -r1 -l1 -select -start", GONE + " | menu"),
        (MENU + "+start +select +r1 +l1 4000 -r1 -l1", GONE + " | menu"),   # no hold to quit
        (MENU + "+start +select +l1 +r1 500", GONE),                        # nothing before a release
        # No hotkey until Start and Select are let go; the next chord has them again.
        (MENU + "+start +select +l1 +r1 -r1 -l1 +r1 -r1 -start -select +start +select +r1 -r1",
         GONE + " | menu | +r1 | -r1 | " + COMBO + " | save"),
        # A third button that waited runs nothing, nor the Quit Game Button's hold.
        (MENU + "+start +select +l2 +l1 +r1 -l2 -r1 -l1", GONE + " | menu"),
        (MENU + "persist.gammaos.hotkeys.quit=BUTTON_R1 +start +select +l1 +r1 2000 -r1 -l1", GONE + " | menu"),
        # Start or Select slips and is pressed again last: still the four, and the app never has them all.
        (MENU + "+start +select +l1 -start +r1 +start -l1 -r1 -start -select",
         COMBO + " | -start | +select given from 7 | +l1 given from 7 | +r1 | -select given from 7 | "
         "-l1 given from 7 | -r1 given from 7 | menu"),
        (MENU + "+start +select +r1 -select +l1 +select -r1 -l1 -start -select",
         COMBO + " | -select | +start given from 7 | +r1 given from 7 | +l1 | -start given from 7 | "
         "-l1 given from 7 | -r1 given from 7 | menu"),
        # The Quit Game Button's hold ends there too.
        (MENU + "persist.gammaos.hotkeys.quit=BUTTON_L1 +start +select +l1 -start +r1 2000",
         COMBO + " | -start | +select given from 7 | +l1 given from 7 | +r1"),
        # After the menu, one after another: the last is kept from the app again, and nothing opens.
        (MENU + "+start +select +l1 +r1 -l1 -r1 -select +select +l1 +r1 -r1 -l1 -select -start",
         GONE + " | menu | +select | +l1 | -select given from 7 | -l1 given from 7"),
        # One after the other they are two hotkeys, and one with no hotkey of its own is the app's.
        (MENU + "+start +select +l1 -l1 +r1 -r1", COMBO + " | load | save"),
        (MENU + "persist.gammaos.hotkeys.load=NONE +start +select +l1 -l1", COMBO + " | +l1 | -l1"),
        (MENU + "persist.gammaos.hotkeys.load=NONE persist.gammaos.hotkeys.save=NONE +start +select +l1 +r1 -l1 -r1",
         L1_GONE + " | menu"),
    ],
    "the menu opens whatever the hotkey combo is, and Start + Select does nothing else then": [
        (MENU + "combo=" + other + " +start +select 4000 +r2 -r2 +l1 +r1 -r1 -l1 -select -start",
         L1_GONE + " | menu") for other in ("BUTTON_THUMBL+BUTTON_THUMBR", "NONE")
    ] + [
        # Another combo's hotkey that waited runs nothing with it.
        (MENU + "combo=BUTTON_THUMBL+BUTTON_THUMBR +l3 +r3 +l1 +start +select +r1 -r1 -l1",
         "+l3 | +r3 | +start | +select | -start given from 7 | -select given from 7 | menu"),
        (MENU + "combo=NONE +start +select +l1 -l1", COMBO + " | +l1 | -l1"),
        (MENU + "combo=NONE +start +select +l1 +r1 menu -r1 -l1", L1_GONE),
        ("combo=NONE +start +select +l1 +r1 -r1 -l1", COMBO + " | +l1 | +r1 | -r1 | -l1"),
    ],
    "no menu with Universal Hotkeys or Controller Bindings off, and none left over": [
        (MENU + "persist.gammaos.hotkeys.enable=0 +start +select +l1 +r1 -r1 -l1", COMBO + " | +l1 | +r1 | -r1 | -l1"),
        (MENU + "sys.gammaos.bindings.enabled=0 +start +select +l1 +r1 -r1 -l1", COMBO + " | +l1 | +r1 | -r1 | -l1"),
        (MENU + "+start +select +l1 +r1 menu -r1 -l1", GONE),
        (MENU + "+start +select +l1 +r1 show_overlay=1 -r1 -l1", GONE),
        (MENU + "+start +select +l1 +r1 !-r1 -l1", GONE),
        # Let go while Nano held the keys: the next press is its own, and gives nothing back.
        (MENU + "+start +select +l1 +r1 sys.gammaos.nano.drop_input=1 -start -select -l1 -r1 "
         "sys.gammaos.nano.drop_input=0 +l1 -l1", GONE + " | +l1 | -l1"),
        (MENU + "+start +select +l1 +r1 sys.gammaos.nano.drop_input=1 -start -select -l1 "
         "sys.gammaos.nano.drop_input=0 +l1 -l1 -r1", GONE + " | +l1 | -l1"),
        ("+start +select +r1 sys.gammaos.nano.drop_input=1 -start -select -r1 sys.gammaos.nano.drop_input=0 menu +l1 -l1",
         COMBO + " | +l1 | -l1"),
        ("+start +select +r1 sys.gammaos.nano.drop_input=1 -r1 sys.gammaos.nano.drop_input=0 +l1 -l1",
         COMBO + " | +l1 | -l1"),
    ],
    "with no menu to open the app gets all four in every order": list(orders("")),
    "with no menu to open Start + Select + L1 + R1 runs nothing": [
        ("persist.gammaos.hotkeys.load=NONE +start +select +l1 +r1 -r1 -l1", COMBO + " | +l1 | +r1 | -r1 | -l1"),
        ("+start +select +l1 +r1 -r1 -l1 -select -start",
         AGAIN + " | +l1 given from 7 | +r1 | -r1 | -l1 | -select | -start"),
        ("+start +select +r1 +l1 4000 -l1 -r1 -select -start",
         AGAIN + " | +r1 given from 7 | +l1 | -l1 | -r1 | -select | -start"),   # the hold to quit does not run
        ("+l1 +r1 +start +select 4000 -select -start -l1 -r1",
         "+l1 | +r1 | +start | +select | -select | -start | -l1 | -r1"),
        # No hotkey until Start and Select are let go; the next chord has them again.
        ("+start +select +l1 +r1 -r1 -l1 +r1 -r1 +r2 -r2 -start -select +start +select +r1 -r1",
         AGAIN + " | +l1 given from 7 | +r1 | -r1 | -l1 | +r1 | -r1 | -start | -select | " + COMBO + " | save"),
        # Start and Select let go while one shoulder button waits, then the other one: the app's, both.
        ("+start +select +l1 -start +r1 -r1 -l1",
         COMBO + " | -start | +select given from 7 | +l1 given from 7 | +r1 | -r1 | -l1"),
        ("+start +select +l1 -start -select +r1 -r1 -l1",
         COMBO + " | -start | -select | +l1 given from 7 | +r1 | -r1 | -l1"),
        # Start pressed again then makes it the four: no hotkey until Start and Select are let go.
        ("+start +select +l1 -start +r1 +start -l1 -r1 +r2 -r2 -start -select",
         COMBO + " | -start | +select given from 7 | +l1 given from 7 | +r1 | +start | -l1 | -r1 | "
         "-start | -select"),
        ("+l1 +r1 +start +select -l1 -r1 -start +start 4000 +r1 -r1 -start -select",
         "+l1 | +r1 | +start | +select | -l1 | -r1 | -start | +start | +r1 | -r1 | -start | -select"),
        # A third button caught on the way runs nothing either, whichever came first.
        ("+start +select +l1 +l2 +r1 -r1 -l1 -l2 -start -select",
         AGAIN + " | +l1 given from 7 | +r1 | -r1 | -l1 | -start | -select"),
        ("+start +select +r2 +l1 +r1 -r1 -l1 -r2", AGAIN + " | +l1 given from 7 | +r1 | -r1 | -l1"),
        # Nor one that was pressed with the function button and is still held.
        ("+start +select +fn +r2 -fn +l1 +r1 -r1 -l1 -r2", AGAIN + " | +l1 given from 7 | +r1 | -r1 | -l1"),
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
         AGAIN + " | +l1 given from 7 | +r1 | -r1 | -l1"),
        # On another button, held as the four are pressed.
        ("persist.gammaos.hotkeys.quit=BUTTON_R2 +start +select +r2 +l1 +r1 1500 -r1 -l1 -r2",
         AGAIN + " | +l1 given from 7 | +r1 | -r1 | -l1"),
        # A button with another hotkey as well: the Quit Game Button counts, on Linux too (cases.json).
        ("persist.gammaos.hotkeys.quit=BUTTON_R2 +fn +r2 1100 -r2 -fn", "quit"),
    ],
    # OFF: Controller Enable off, here with no built-in pad to tell player 1 by, so both controllers have the hotkeys
    # (ThimsyDeviceKeys.playerOneDevices), as player 1's handheld and merged pad do. "@2" is the other one.
    "another controller's buttons pass the hotkey combo by, press and release": [
        (OFF + "+start +select +l1@2 -l1@2 -start -select", COMBO + " | +l1@2 | -l1@2 | -start | -select"),
        # The hold to quit goes on, whatever the other player presses, Start and Select too.
        (OFF + "+start +select +a@2 2000 -a@2 1100", COMBO + " | +a@2 | -a@2 | quit"),
        (OFF + "+start +select +start@2 -start@2 +select@2 -select@2 3100",
         COMBO + " | +start@2 | -start@2 | +select@2 | -select@2 | quit"),
        (OFF + "+start@2 +start +select -start@2 3100", "+start@2 | " + COMBO + " | -start@2 | quit"),   # held before
        # A button the other player held before is no part of it either: the combo is one.
        (OFF + "+a@2 +start +select 3100 -a@2", "+a@2 | " + COMBO + " | quit | -a@2"),
        (OFF + "+l1@2 +start +select +r1 -r1 -l1@2", "+l1@2 | " + COMBO + " | save | -l1@2"),
        (OFF + "pad1=built_in +a@2 +start +select 3100", "+a@2 | " + COMBO + " | quit"),
        (OFF + "pad1=built_in +start +select +l1@2 -l1@2 3100", COMBO + " | +l1@2 | -l1@2 | quit"),
        (OFF + "pad2=same_model +start +select +l1@2 -l1@2 3100", COMBO + " | +l1@2 | -l1@2 | quit"),
        # Let go after the combo ended.
        (OFF + "+start +select +l1@2 -start -select -l1@2", COMBO + " | +l1@2 | -start | -select | -l1@2"),
        # The combo's own hotkey runs, with the same button or the other shoulder button down on the other controller.
        (OFF + "+start +select +l1 +l1@2 -l1@2 -l1", COMBO + " | +l1@2 | -l1@2 | load"),
        (OFF + "+start +select +r1 +l1@2 -r1 -l1@2", COMBO + " | +l1@2 | save | -l1@2"),
        (OFF + "+start +select +l1 -start -select +r1@2 -r1@2 -l1", COMBO + " | -start | -select | +r1@2 | -r1@2 | load"),
        # The emulator's menu opens, with the hotkey combo off too.
        (OFF + MENU + "+start +select +l1 +l1@2 +r1 -l1@2 -r1 -l1",
         COMBO + " | +l1@2 | -start given from 7 | -select given from 7 | -l1@2 | menu"),
        (OFF + MENU + "combo=NONE +start +select +start@2 -start@2 +l1 +r1 -r1 -l1",
         COMBO + " | +start@2 | -start@2 | +l1 | -start given from 7 | -select given from 7 | -l1 given from 7 | menu"),
    ],
    "another controller's button does not stand in for one let go": [
        # Start is up: L1 is the game's, as with one controller, whether the other's Start went down before or after.
        (OFF + "+start@2 +start +select -start +l1 -l1", "+start@2 | " + COMBO + " | -start | +l1 | -l1"),
        (OFF + "+start +select -start +start@2 +r1 -r1", COMBO + " | -start | +start@2 | +r1 | -r1"),
        # Nor is Start given back to the game then: no release of it would follow, and it would stay pressed.
        (OFF + "+start +select +l1 -start +start@2 +r1 -r1 -l1",
         COMBO + " | -start | +start@2 | +select given from 7 | +l1 given from 7 | +r1 | -r1 | -l1"),
        # The second player's L1, let go during the first one's combo, is not down in his own.
        (OFF + "+l1@2 +start +select -l1@2 -start -select +start@2 +select@2 +l1 +r1@2 -r1@2",
         "+l1@2 | " + COMBO + " | -l1@2 | -start | -select | +start@2 | +select@2 | +l1 | save"),
        (OFF + MENU + "+l1@2 +start +select -l1@2 -start -select +start@2 +select@2 +l1 +r1@2 -r1@2",
         "+l1@2 | " + COMBO + " | -l1@2 | -start | -select | +start@2 | +select@2 | +l1 | save"),
    ],
    "every controller still has the hotkeys with Controller Enable off": [
        (OFF + "+start@2 +select@2 +l1@2 -l1@2", "+start@2 | +select@2 | load"),
        # After the first player's combo, one whose controller went away and one let go under Nano's menu included.
        (OFF + "+start +select +l1 -l1 -start -select +start@2 +select@2 +r1@2 -r1@2",
         COMBO + " | load | -start | -select | +start@2 | +select@2 | save"),
        (OFF + "+start +select gone +start@2 +select@2 +l1@2 -l1@2", COMBO + " | +start@2 | +select@2 | load"),
        (OFF + "+start +select +l1 gone +start@2 +select@2 +l1@2 -l1@2", COMBO + " | +start@2 | +select@2 | load"),
        (OFF + "+start +select sys.gammaos.nano.drop_input=1 -start -select sys.gammaos.nano.drop_input=0 "
         "+start@2 +select@2 +r1@2 -r1@2", COMBO + " | +start@2 | +select@2 | save"),
        # The other player holds Start and Select already as Nano's menu goes: the press and its release are both the
        # combo's.
        (OFF + "+start +select sys.gammaos.nano.drop_input=1 -start -select +start@2 +select@2 "
         "sys.gammaos.nano.drop_input=0 +l1@2 -l1@2", COMBO + " | load"),
        # And it is that player's combo from then on: the first player's buttons pass it by.
        (OFF + "+start +select sys.gammaos.nano.drop_input=1 -start -select +start@2 +select@2 "
         "sys.gammaos.nano.drop_input=0 +l1@2 -l1@2 +a -a +r1@2 -r1@2", COMBO + " | load | +a | -a | save"),
        # A Start the other player holds, in a game's own use, keeps nobody from the combo.
        (OFF + "+start +start@2 +select@2 +l1@2 -l1@2", "+start | +start@2 | +select@2 | load"),
        # The function button takes the other one's button too, as before.
        (OFF + "+fn +l1@2 -l1@2 -fn", "load"),
    ],
    "one controller of several devices, and a keyboard, count with the combo": [
        (OFF + "pad2=node_of_1 +start +select +l1@2 -l1@2", COMBO + " | load"),
        (OFF + "pad1=built_in pad2=built_in +start +select@2 +l1 -l1", "+start | +select@2 | load"),
        (OFF + "pad1=built_in pad2=built_in +start +select@2 +l1@2 -start -select@2 -l1@2",
         "+start | +select@2 | -start | -select@2 | load"),
        # A button of its own held before still makes the combo part of a game's own combination.
        (OFF + "+a +start +select 3100", "+a | " + COMBO),
        (OFF + "pad2=node_of_1 +a@2 +start +select 3100", "+a@2 | " + COMBO),
        (OFF + "pad1=built_in pad2=built_in +a@2 +start +select 3100", "+a@2 | " + COMBO),
        (OFF + "pad2=keyboard +start +select +vol@2 3100 -vol@2", COMBO + " | +vol@2 | -vol@2"),   # it ends the hold
    ],
    "with Controller Enable off player 2 has no hotkey and no hold": [
        (TWO + "+start@2 +select@2 3100 +r1@2 -r1@2 -start@2 -select@2",
         "+start@2 | +select@2 | +r1@2 | -r1@2 | -start@2 | -select@2"),
        (TWO + "+fn@2 100 -fn@2 +fn@2 +r1@2 -r1@2 3100 -fn@2", "+fn@2 | -fn@2 | +fn@2 | +r1@2 | -r1@2 | -fn@2"),
        (TWO + "+back@2 3100 -back@2", "back"),   # the game's Back, once, as it is let go
        (TWO + SHARED + "+back@2 4700 -back@2", "back"),
        (TWO + "+back@2 !-back@2", ""),
        (TWO + "show_overlay=1 +back@2 -back@2", "+back@2 | -back@2"),   # Nano's menus read it as before
        (TWO + "+home@2 -home@2", ""),   # it would close the game
    ],
    "nor a part in player 1's": [
        (TWO + "+start +select +l1@2 -l1@2 3100", COMBO + " | +l1@2 | -l1@2 | quit"),
        (TWO + "+a@2 +start +select 3100", "+a@2 | " + COMBO + " | quit"),
        (TWO + "+start +select@2 3100", "+start | +select@2"),
        (TWO + "+fn +l1@2 -l1@2 -fn", "+l1@2 | -l1@2 | quick menu"),
        (TWO + "+fn +fn@2 -fn@2 3100 -fn", "+fn@2 | -fn@2 | quit"),
        (TWO + "+back +r1@2 -r1@2 3100 -back", "+r1@2 | -r1@2 | home"),
        (TWO + "+back +back@2 -back@2 3100 -back", "back | home"),
    ],
    "the merged controller is player 1's, and only while Merge Controllers is on": [
        (TWO + "+fn +r1 -r1 -fn", "save"),
        (TWO + "+start +select 3100", COMBO + " | quit"),
        (TWO + "+back 3100 -back", "home"),
        (TWO + UNMERGED + "+fn +r1 -r1 -fn", "+fn | +r1 | -r1 | -fn"),
        (TWO + "persist.gammaos.gamepad.merge=0 +fn +r1 -r1 -fn", "+fn | +r1 | -r1 | -fn"),   # stored by an older build
        (OFF + UNMERGED + "pad1=built_in +fn +r1 -r1 -fn +fn@2 -fn@2", "save | +fn@2 | -fn@2"),
        (TWO + "pad2=keyboard +back +vol@2 -vol@2 3100 -back", "+vol@2 | -vol@2"),   # a keyboard's keys are player 1's
    ],
    "a hold stays whose it was as gammapad or Merge Controllers changes under it": [
        ("handheld=1 " + UNMERGED + "+back gammapad=0 3100 -back +back -back", "home | back"),
        ("handheld=1 " + UNMERGED + "+fn gammapad=0 1100 -fn", "quick menu"),
        (TWO + "+back@2 gammapad=1 1100 -back@2", "back"),
        (TWO + "+start +select " + UNMERGED + "3100 -start -select", COMBO + " | quit | -start | -select"),
        (TWO + UNMERGED + "+fn persist.gammaos.gamepad.merge_external=1 3100 -fn", "+fn | -fn"),
    ],
    "with Controller Enable on player 2 has no part in it": [
        ("+start +select +l1@2 -l1@2 3100", COMBO + " | +l1@2 | -l1@2 | quit"),
        ("+start +select +l1 +l1@2 -l1 -l1@2", COMBO + " | +l1@2 | load | -l1@2"),
        ("+a@2 +start +select 3100", "+a@2 | " + COMBO + " | quit"),
        ("+a +start +select 3100", "+a | " + COMBO),
    ],
    # The game ends by itself during the hold, and the button is let go under Nano's menu, which no one here sees.
    "a hold to quit leaves a game started meanwhile alone": [
        (ENDED % ("", "+fn", "-fn", 2) + " 3000", ""),
        (ENDED % ("", "+start +select", "-start -select", 2) + " 3000", COMBO),
        (ENDED % ("persist.gammaos.hotkeys.quit=BUTTON_R1", "+fn +r1", "-r1 -fn", 2) + " 3000", ""),
        # The next hold, over the new game, is its own.
        (ENDED % ("", "+fn", "-fn", 2) + " +fn 3100 -fn", "quit"),
        # The same game still runs: quit as before, for an app with a launch and for one without.
        ("sys.gammaos.nano.launch_time=1 +fn 3100 -fn", "quit"),
        ("sys.gammaos.nano.launch_time=1 +start +select 3100", COMBO + " | quit"),
        ("sys.gammaos.nano.launch_time=1 persist.gammaos.hotkeys.quit=BUTTON_R1 +fn +r1 1100", "quit"),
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


CASES.update({
    # "home": Nano comes to the front and the game is closed.
    "Back held alone always ends in Nano": [
        ("+back 3100 -back", "home"),
        (SHARED + "+back 4700 -back", "quit | home"),   # 1.5 s after its hold to quit
        (SHARED + "show_overlay=1 +back 4700 -back", "+back | home | -back"),   # in Nano's menus too
        ("+r2 +back 3100 -back -r2", "home"),   # a button held since before is not pressed with it
        # Menu's own second code, on the handhelds whose Menu is Back.
        (SHARED + "+back +menu2 4700 -menu2 -back", "+menu2 | home | -menu2"),
    ],
    "another key pressed while Back is held ends its hold": [
        ("+back +vol -vol 3100 -back", "+vol | -vol"),
        (SHARED + "+back +vol -vol +vol -vol 4700 -back", "+vol | -vol | +vol | -vol"),   # brightness
        (SHARED + "+back +r1 4700 -r1 -back", "save"),
        (SHARED + "+back 2000 +r1 -r1 4700 -back", "save"),
        (SHARED + "show_overlay=1 +back +vol -vol 4700 -back", "+back | +vol | -vol | -back"),
        # The next press is a hold of its own.
        (SHARED + "+back +vol -vol -back +back 4700 -back", "+vol | -vol | quit | home"),
    ],
    "Back that doubles as the function button, let go in time": [
        (SHARED + "+back 300 -back", "back"),
        (SHARED + "+back 1500 -back", "quick menu"),
    ],
})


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
            "@HOLDS@": arrangement.block(pm, "    // The launch each of the two holds to quit, below, began over.",
                                         "    // The launch running now: another one is another game"),
            "@METHODS@": "\n".join(method(s) for s in METHODS),
            "@BACKHOLD@": method("private void nanoBackHoldKey(boolean down, boolean sharedBack, boolean firstDown) {")
            + method("private void nanoBackHoldCancel() {")
            + arrangement.block(pm, "    private final Runnable mNanoBackHoldRunnable = () -> {", "\n    };\n")
            + "\n    };\n",
            "@PLAYER@": arrangement.block(pm, "        final boolean nanoPlayerOne = nanoPlayerOnePress(event, policyFlags);",
                                          "        if (nanoChordKey\n                && (keyCode == KeyEvent.KEYCODE_BACK\n"),
            "@HOLD@": arrangement.block(pm, "        if (nanoChordKey\n                && (keyCode == KeyEvent.KEYCODE_BACK\n",
                                        "        // Thimsy: the Anbernic button, the device's function button"),
            "@RESET@": arrangement.block(pm, "        if (nanoChordKey && mNanoChordResetPending) {",
                                         "        // Thimsy: the rest of a button used in an Anbernic chord"),
            "@CHORDS@": arrangement.block(pm, "        // Thimsy: the rest of a button used in an Anbernic chord",
                                          "        // A trigger policy key ends here"),
        }.items():
            assert text.count(mark) == 1, mark
            text = text.replace(mark, part)
        files = dict(STUBS)
        files["com/android/server/policy/PhoneWindowManager.java"] = text
        for name in ("ThimsyDeviceKeys.java", "ThimsyBackHold.java"):
            files["com/android/server/policy/" + name] = arrangement.new_file(patch, POLICY + name)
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
