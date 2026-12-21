"""padmerge56 phase 4 (player_slots_plan.md sections 8, 9.1, 11; T-P1..T-P6, T-N1,
T-N20..T-N22, T-N35, T-R1, T-D1): player-1 filters for Thimsy's menus and hotkeys.

The pure decisions are compiled and run on the host from the files
patches/thimsy/0001-thimsy.patch ships: NanoAbxy.h's slot phys / raw-pad class /
menu allowance (Nano, nano-rescue, drastic-nano) and ThimsyDeviceKeys'
playerOneDevice / fallbackBlocked (PhoneWindowManager). The wiring in the
modified AOSP files (pollInput, the chord gate, dispatchUnhandledKey) is checked
as patch text; no AOSP build is verified here.
"""
import os
import pathlib
import shutil
import subprocess
import tempfile
import unittest

from tests import util
from tests.unit.test_screen_arrangement import new_file
from tests.unit.test_padmerge56 import live_patch

ROOT = pathlib.Path(__file__).resolve().parents[2]
PATCH = ROOT / "patches/thimsy/0001-thimsy.patch"
NANO = "frameworks/base/cmds/gammaos-nano"
POLICY = "frameworks/base/services/core/java/com/android/server/policy"

CPP_HARNESS = r"""
#include <cstdio>
#include <cstring>
#include "NanoAbxy.h"
static int fails = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); fails++; } } while (0)
int main() {
    using namespace nanoabxy;
    // T-N1: slotOf from :pN (slotFromPhys), prefix match for the pad.
    CHECK(slotFromPhys("gammapad-virtual:p1") == 1);
    CHECK(slotFromPhys("gammapad-virtual:p16") == 16);
    CHECK(slotFromPhys("gammapad-virtual:p17") == 0);
    CHECK(slotFromPhys("gammapad-virtual:p01") == 0);
    CHECK(slotFromPhys("gammapad-virtual:p0") == 0);
    CHECK(slotFromPhys("gammapad-virtual") == 0);
    CHECK(slotFromPhys("gammapad-virtual:p2x") == 0);
    CHECK(slotFromPhys("") == 0);
    CHECK(slotFromPhys(nullptr) == 0);
    CHECK(isGammapadPadPhys("gammapad-virtual"));
    CHECK(isGammapadPadPhys("gammapad-virtual:p3"));
    CHECK(!isGammapadPadPhys("gammapad-triggers"));
    CHECK(!isGammapadPadPhys("usb-0000:00:14.0-1/input0"));
    // T-N20: the raw-pad class (-1) and the other classes.
    CHECK(classifyPlayer("gammapad-virtual:p1", true, true) == 1);
    CHECK(classifyPlayer("gammapad-virtual:p2", true, true) == 2);
    CHECK(classifyPlayer("gammapad-virtual:p16", true, true) == 16);
    CHECK(classifyPlayer("usb-x/input0", true, true) == -1);        // EV_ABS + BTN_GAMEPAD
    CHECK(classifyPlayer("usb-x/input0", true, true) == -1);        // BTN_JOYSTICK only: same bits
    CHECK(classifyPlayer("gammapad-triggers", false, false) == 0);   // Trigger Keys
    CHECK(classifyPlayer("gammapad-keyboard", false, false) == 0);   // companion keyboard
    CHECK(classifyPlayer("gpio-keys/input0", false, false) == 0);   // power/volume/gpio
    CHECK(classifyPlayer("usb-x/input1", false, false) == 0);       // a keyboard
    CHECK(classifyPlayer("usb-x/input2", true, false) == 0);        // touch: axes, no pad key
    CHECK(classifyPlayer("usb-x/input3", false, true) == -1);       // digital-only pad: pad keys, no axes
    // Menu allowance: slot >= 2 never; raw pad only with no slot (Q18/T-N35).
    CHECK(menuEventAllowed(1, true));
    CHECK(menuEventAllowed(0, true));
    CHECK(!menuEventAllowed(2, true));
    CHECK(!menuEventAllowed(16, true));
    CHECK(!menuEventAllowed(-1, true));
    CHECK(menuEventAllowed(-1, false));   // Controller Enable off: every controller
    CHECK(menuEventAllowed(1, false));
    CHECK(menuEventAllowed(0, false));
    std::printf(fails ? "%d failed\n" : "0 failed\n", fails);
    return fails ? 1 : 0;
}
"""

JAVA_CHECK = r"""
package com.android.server.policy;
public class PlayerOneCheck {
    static int fails = 0;
    static void check(boolean cond, String what) {
        if (!cond) { System.out.println("FAIL " + what); fails++; }
    }
    public static void main(String[] args) {
        final int GP = ThimsyDeviceKeys.SOURCE_GAMEPAD;
        final int JS = ThimsyDeviceKeys.SOURCE_JOYSTICK;
        final int KB = ThimsyDeviceKeys.SOURCE_KEYBOARD;
        // T-P3, section 11's order.
        check(ThimsyDeviceKeys.playerOneDevice(false, "Xbox Wireless Controller", 0x045e, 0x0b13, GP),
                "gammapad off: raw pad is player 1 (Q18)");
        check(ThimsyDeviceKeys.playerOneDevice(false, "Thimsy Player 2", 0x045e, 0x0b13, GP),
                "gammapad off: even a slot name passes");
        check(ThimsyDeviceKeys.playerOneDevice(true, "Thimsy Player 1", 0x045e, 0x0b13, GP), "slot 1");
        check(!ThimsyDeviceKeys.playerOneDevice(true, "Thimsy Player 2", 0x045e, 0x0b13, GP), "slot 2");
        check(!ThimsyDeviceKeys.playerOneDevice(true, "Thimsy Player 16", 0x045e, 0x0b13, GP), "slot 16");
        check(ThimsyDeviceKeys.playerOneDevice(true, "Thimsy Trigger Keys", 0x045e, 0x0f02, KB),
                "trigger keys (keyboard-only, before the source check)");
        check(!ThimsyDeviceKeys.playerOneDevice(true, "Xbox Wireless Controller", 0x045e, 0x0b13, GP),
                "raw ungrabbed pad");
        check(!ThimsyDeviceKeys.playerOneDevice(true, "Some Joystick", 0x1234, 0x5678, JS),
                "joystick source only");
        check(ThimsyDeviceKeys.playerOneDevice(true, "gpio-keys", 0, 0, KB), "gpio-keys");
        check(ThimsyDeviceKeys.playerOneDevice(true, "Bluetooth Keyboard", 0x1234, 0x5678, KB),
                "bluetooth keyboard");
        check(ThimsyDeviceKeys.playerOneDevice(true, "Xbox Wireless Controller Consumer Control",
                0x045e, 0x0b13, KB), "slot 1 member's companion node (keyboard source)");
        check(!ThimsyDeviceKeys.playerOneDevice(true, "Thimsy Player 1", 0x1234, 0x5678, GP),
                "slot name with wrong vid:pid is a raw pad");
        check(ThimsyDeviceKeys.slotFromName("Thimsy Player 1") == 1, "slotFromName 1");
        check(ThimsyDeviceKeys.slotFromName("Thimsy Player 16") == 16, "slotFromName 16");
        check(ThimsyDeviceKeys.slotFromName("Thimsy Player 17") == 0, "slotFromName 17");
        check(ThimsyDeviceKeys.slotFromName("Thimsy Player 01") == 0, "slotFromName 01");
        check(ThimsyDeviceKeys.slotFromName(null) == 0, "slotFromName null");
        // T-P2: the combo's other buttons and the trigger held keys are the
        // sets nanoOtherPadButtonHeld/nanoKeyPhysicallyHeld poll on player 1
        // only (wiring below); P1's own trigger still blocks P1's combo.
        int[] combo = {0, 1};   // Start + Select
        boolean hasA = false, hasStart = false, hasSelect = false;
        for (int k : ThimsyDeviceKeys.comboOtherButtons(combo)) {
            if (k == 96) hasA = true;          // BUTTON_A
            if (k == 108) hasStart = true;     // BUTTON_START, the combo's own
            if (k == 109) hasSelect = true;    // BUTTON_SELECT, the combo's own
        }
        check(hasA && !hasStart && !hasSelect, "comboOtherButtons excludes the combo");
        check(ThimsyDeviceKeys.TRIGGER_HELD_KEYCODES.length == 2
                && ThimsyDeviceKeys.TRIGGER_HELD_KEYCODES[0] == ThimsyDeviceKeys.KEYCODE_MACRO_1
                && ThimsyDeviceKeys.TRIGGER_HELD_KEYCODES[1] == ThimsyDeviceKeys.KEYCODE_MACRO_2,
                "trigger held keycodes");
        check(ThimsyDeviceKeys.triggerPadButton(ThimsyDeviceKeys.KEYCODE_MACRO_1,
                ThimsyDeviceKeys.TRIGGER_KEYS_VENDOR, ThimsyDeviceKeys.TRIGGER_KEYS_PRODUCT,
                false) != 0, "trigger keys device maps to a pad button");
        check(ThimsyDeviceKeys.triggerPadButton(ThimsyDeviceKeys.KEYCODE_MACRO_1,
                0x1234, 0x5678, false) == 0, "a real macro keyboard does not");
        // T-P6: fallback keys.
        check(ThimsyDeviceKeys.fallbackBlocked(4, false), "slot 2 BUTTON_B: no BACK fallback");
        check(ThimsyDeviceKeys.fallbackBlocked(3, false), "no HOME fallback");
        check(ThimsyDeviceKeys.fallbackBlocked(82, false), "no MENU fallback");
        check(!ThimsyDeviceKeys.fallbackBlocked(23, false), "DPAD_CENTER fallback as today");
        check(!ThimsyDeviceKeys.fallbackBlocked(4, true), "player 1 BACK fallback as today");
        System.out.println(fails == 0 ? "0 failed" : fails + " failed");
        if (fails != 0) System.exit(1);
    }
}
"""

ORG_JSON_STUBS = {
    "org/json/JSONException.java":
        "package org.json;\npublic class JSONException extends Exception {\n"
        "  public JSONException(String m) { super(m); }\n}\n",
    "org/json/JSONObject.java":
        "package org.json;\nimport java.util.*;\npublic class JSONObject {\n"
        "  public JSONObject(String s) throws JSONException { throw new JSONException(\"stub\"); }\n"
        "  public JSONObject optJSONObject(String k) { return null; }\n"
        "  public JSONArray optJSONArray(String k) { return null; }\n"
        "  public Object opt(String k) { return null; }\n"
        "  public String optString(String k) { return \"\"; }\n"
        "  public String optString(String k, String d) { return d; }\n"
        "  public boolean optBoolean(String k) { return false; }\n"
        "  public boolean has(String k) { return false; }\n"
        "  public int length() { return 0; }\n"
        "  public Iterator<String> keys() { return Collections.emptyIterator(); }\n}\n",
    "org/json/JSONArray.java":
        "package org.json;\npublic class JSONArray {\n"
        "  public int length() { return 0; }\n"
        "  public JSONObject optJSONObject(int i) { return null; }\n"
        "  public Object opt(int i) { return null; }\n}\n",
}


class Phase4(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = PATCH.read_text(errors="replace")
        cls.live = live_patch(cls.patch)

    def test_nanoabxy_host(self):
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
        abxy = new_file(self.patch, f"{NANO}/NanoAbxy.h")
        self.assertIsNotNone(abxy)
        work = pathlib.Path(tempfile.mkdtemp(prefix="pad56-p4-"))
        (work / "NanoAbxy.h").write_text(abxy)
        stub = work / "cutils"
        stub.mkdir()
        (stub / "properties.h").write_text(
            "#pragma once\n#include <stdint.h>\n"
            "static inline int32_t property_get_int32(const char*, int32_t d) { return d; }\n")
        (work / "harness.cpp").write_text(CPP_HARNESS)
        exe = work / "harness"
        built = subprocess.run(
            ["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(work),
             str(work / "harness.cpp"), "-o", str(exe)],
            capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        ran = subprocess.run([str(exe)], capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        self.assertIn("0 failed", ran.stdout)

    def test_player_one_java_host(self):
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac/java (set JAVA_HOME)")
        keys = new_file(self.patch, f"{POLICY}/ThimsyDeviceKeys.java")
        self.assertIsNotNone(keys)
        work = pathlib.Path(tempfile.mkdtemp(prefix="pad56-p4j-"))
        src = work / "src"
        for rel, text in ORG_JSON_STUBS.items():
            path = src / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
        policy = src / "com/android/server/policy"
        policy.mkdir(parents=True)
        (policy / "ThimsyDeviceKeys.java").write_text(keys)
        (policy / "PlayerOneCheck.java").write_text(JAVA_CHECK)
        classes = work / "classes"
        classes.mkdir()
        sources = [str(p) for p in src.rglob("*.java")]
        built = subprocess.run([javac, "-nowarn", "-d", str(classes), *sources],
                               capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        ran = subprocess.run([java, "-cp", str(classes),
                              "com.android.server.policy.PlayerOneCheck"],
                             capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        self.assertIn("0 failed", ran.stdout)

    def test_wiring_in_patch(self):
        patch = self.live  # postimage: removed lines must not pass
        # Nano: mFdPlayer filter in pollInput + anbernicPhysicallyDown (T-N20/T-N21).
        self.assertIn("std::map<int, int> mFdPlayer;", patch)
        self.assertIn("if (!mKeyReplaying && !fdMenuAllowed(fd)) continue;", patch)
        self.assertIn("nanoabxy::menuEventAllowed(fdPlayer(fd), anySlot)", patch)
        # ABXY Swap player 1 only (T-N22).
        self.assertIn("gameSwap = swapOn() && (slot == 0 || slot == 1);", patch)
        # PhoneWindowManager: chord gate, held helpers, pad device by name, fallback (T-P1..T-P6).
        self.assertIn("&& nanoPlayerOneKey(event);", patch)
        self.assertIn("private boolean nanoPlayerOneKey(KeyEvent event)", patch)
        self.assertIn("nanoHeldOnPlayerOne(keyCode)", patch)
        self.assertIn('"Thimsy Player 1".equals(dev.getName())', patch)
        # BASE's signature (IBinder focusedToken, review thread 9): the
        # WindowState form does not exist in this tree and its hunk was
        # rejected, leaving the fallback block out of the build.
        self.assertIn("public KeyEvent dispatchUnhandledKey(IBinder focusedToken, KeyEvent event, int policyFlags)",
                      patch)
        self.assertNotIn("dispatchUnhandledKey(WindowState", patch)
        # T-P4/T-P5: the Back/emergency holds and the function-hold
        # ownership run only for player 1's key, so a slot 2 Back neither
        # starts nor cancels slot 1's hold and a slot 2 key during P1's
        # Anbernic hold neither completes nor cancels it. Order matters:
        # the gate is in the condition, before the hold calls.
        hold = patch.index("nanoEmergencyHoldKey(down);")
        gate = patch.rindex("nanoPlayerOneKey(event)", 0, hold)
        self.assertLess(gate, hold)
        self.assertIn("nanoBackHoldKey(down, nanoKeys.sharedBack", patch[hold:hold + 400])
        self.assertIn("if (nanoReadKey && anbernicKey && nanoPlayerOneKey(event))", patch)
        # T-P2 wiring: held state is polled on player 1's devices only.
        self.assertIn("for (int k : ThimsyDeviceKeys.comboOtherButtons(combo)) {\n"
                      "            if (nanoHeldOnPlayerOne(k)) return true;", patch)
        self.assertIn("for (int k : ThimsyDeviceKeys.TRIGGER_HELD_KEYCODES) {\n"
                      "            if (nanoHeldOnPlayerOne(k)) return true;", patch)
        self.assertIn("return mInputManagerInternal == null || nanoHeldOnPlayerOne(keyCode);",
                      patch)
        self.assertIn("ThimsyDeviceKeys.fallbackBlocked(nanoFallback.keyCode, false)", patch)
        # nano-rescue and drastic-nano filters (T-R1/T-D1).
        self.assertIn("if (!devices.menuAllowed(fd)) continue;", patch)
        self.assertIn("if (!playerOne) continue;   // drained and dropped", patch)
        # No identity property reads left in the player-1 paths.
        self.assertNotIn('nanoIntProp("persist.gammaos.gamepad.device_vid"', patch)


if __name__ == "__main__":
    unittest.main()
