"""padmerge56 phase 4 (player_slots_plan.md sections 8, 9.1, 11; T-P1..T-P6, T-N1,
T-N20..T-N22, T-N35, T-R1, T-D1): player-1 filters for Thimsy's menus and hotkeys.

The pure decisions are compiled and run on the host from the files
the Thimsy patch (patches/thimsy/) ships: NanoAbxy.h's slot phys / raw-pad class /
menu allowance (Nano, nano-rescue) and ThimsyDeviceKeys'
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
from tests.unit.padmerge56_tier import slow_tier

ROOT = pathlib.Path(__file__).resolve().parents[2]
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
    // Section 8.2: a raw pad needs an axis AND a pad key. A key-only node (BTN_SELECT, BTN_START
    // and BTN_MODE sit inside BTN_JOYSTICK..BTN_THUMBR: gpio-keys, a companion node) is not one.
    CHECK(classifyPlayer("usb-x/input3", false, true) == 0);        // pad keys, no axes
    CHECK(classifyPlayer("gpio-keys/input0", false, true) == 0);    // BTN_START on a gpio device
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
    static boolean one(String name, int vendor, int product, int sources, boolean external) {
        return ThimsyDeviceKeys.playerOneDevice(
                new ThimsyDeviceKeys.Device(name, vendor, product, sources, external, 1));
    }
    public static void main(String[] args) {
        final int GP = ThimsyDeviceKeys.SOURCE_GAMEPAD;
        final int JS = ThimsyDeviceKeys.SOURCE_JOYSTICK;
        final int KB = ThimsyDeviceKeys.SOURCE_KEYBOARD;
        // T-P3, section 11's order. The last argument is InputDevice.isExternal().
        // Without gammapad: ThimsyDeviceKeys.playerOneDevices (test_device_keys, player_one.json).
        check(one("Thimsy Player 1", 0x045e, 0x0b13, GP, false), "slot 1");
        check(!one("Thimsy Player 2", 0x045e, 0x0b13, GP, false), "slot 2");
        check(!one("Thimsy Player 16", 0x045e, 0x0b13, GP, false), "slot 16");
        check(one("Thimsy Trigger Keys", 0x045e, 0x0f02, KB, false),
                "trigger keys (keyboard-only, before the source check)");
        // Review JM4: the built-in controller is always player 1 (owner requirement 14), also when
        // gammapad has not grabbed it (start-up window, grab failure, no profile): the handheld's own
        // pad is not external, so its Back hold and chords keep working.
        check(one("retrogame_joypad", 0x484b, 0x1101, GP | JS, false),
                "JM4: the built-in pad, not grabbed, is player 1");
        check(one("gkd_atom_joypad", 0x0001, 0x2103, GP, false),
                "JM4: any internal gamepad node is player 1");
        check(one("retrogame_joypad", 0x484b, 0x1101, GP, true),
                "JM4: the built-in pad's identity wins even if Android flags it external");
        check(!one("Xbox Wireless Controller", 0x045e, 0x0b13, GP, true),
                "an external raw pad gammapad does not grab");
        check(!one("Microsoft X-Box 360 pad", 0x045e, 0x028e, GP | JS, true),
                "a wired pad that is not grabbed is not player 1");
        check(!one("Some Joystick", 0x1234, 0x5678, JS, true),
                "joystick source only");
        check(one("gpio-keys", 0, 0, KB, false), "gpio-keys");
        check(one("Bluetooth Keyboard", 0x1234, 0x5678, KB, true),
                "bluetooth keyboard");
        check(one("Xbox Wireless Controller Consumer Control",
                0x045e, 0x0b13, KB, true), "slot 1 member's companion node (keyboard source)");
        check(!one("Thimsy Player 1", 0x1234, 0x5678, GP, true),
                "slot name with wrong vid:pid is a raw external pad");
        // Review JM3 / Jm1: the answers are one immutable snapshot, so the reader, dispatcher and handler
        // threads share it with no lock, and a held-button poll asks player 1's devices only.
        ThimsyDeviceKeys.PlayerOneSnapshot snap = new ThimsyDeviceKeys.PlayerOneSnapshot(true, 5000,
                new int[] {12, 3, -1, 7, 40}, new boolean[] {false, true, true, false, true});
        check(snap.lookup(3) == 1 && snap.lookup(-1) == 1 && snap.lookup(40) == 1, "snapshot: player 1 ids");
        check(snap.lookup(12) == 0 && snap.lookup(7) == 0, "snapshot: other players' ids");
        check(snap.lookup(8) == ThimsyDeviceKeys.PlayerOneSnapshot.UNKNOWN, "snapshot: an id not seen yet");
        // JF1: id -1 (the virtual keyboard) answers as player 1 but is never polled: getKeyCodeState(-1) is "any device".
        check(java.util.Arrays.equals(snap.playerOneIds(), new int[] {3, 40}), "snapshot: ids to poll, sorted, none below 0");
        check(snap.gammapadRunning, "snapshot: running flag");
        check(snap.fresh(5999, 1000) && !snap.fresh(6000, 1000), "snapshot: one second old is stale");
        ThimsyDeviceKeys.PlayerOneSnapshot off = new ThimsyDeviceKeys.PlayerOneSnapshot(false, 0,
                new int[0], new boolean[0]);
        check(off.lookup(3) == ThimsyDeviceKeys.PlayerOneSnapshot.UNKNOWN && off.playerOneIds().length == 0,
                "snapshot: empty");
        // A reader thread keeps reading while another publishes a new snapshot: no exception, and every
        // answer is one of the two snapshots' (what the volatile field in PhoneWindowManager gives).
        final ThimsyDeviceKeys.PlayerOneSnapshot a = new ThimsyDeviceKeys.PlayerOneSnapshot(true, 1,
                new int[] {1, 2, 3, 4}, new boolean[] {true, false, false, false});
        final ThimsyDeviceKeys.PlayerOneSnapshot b = new ThimsyDeviceKeys.PlayerOneSnapshot(true, 2,
                new int[] {1, 2, 3, 4, 5, 6}, new boolean[] {false, true, true, true, true, true});
        final java.util.concurrent.atomic.AtomicReference<ThimsyDeviceKeys.PlayerOneSnapshot> shared =
                new java.util.concurrent.atomic.AtomicReference<>(a);
        final java.util.concurrent.atomic.AtomicInteger bad = new java.util.concurrent.atomic.AtomicInteger();
        Thread writer = new Thread(() -> {
            for (int i = 0; i < 200000; i++) shared.set((i & 1) == 0 ? b : a);
        });
        Thread reader = new Thread(() -> {
            for (int i = 0; i < 200000; i++) {
                ThimsyDeviceKeys.PlayerOneSnapshot s = shared.get();
                int one1 = s.lookup(1);
                int ids = s.playerOneIds().length;
                if (!((s == a && one1 == 1 && ids == 1) || (s == b && one1 == 0 && ids == 5))) bad.incrementAndGet();
            }
        });
        writer.start();
        reader.start();
        try { writer.join(); reader.join(); } catch (InterruptedException e) { bad.incrementAndGet(); }
        check(bad.get() == 0, "snapshot: concurrent publish and read");
        // Review JM2: "3 s Back always returns to Nano". The hold starts and ends only on a key that
        // counts (not injected, player 1's): a release from another player's device, a waiting pad or an
        // injected Back must not cancel it. The same decision gates the chords.
        boolean armed = false;
        if (ThimsyDeviceKeys.chordKeyCounts(false, true)) armed = true;    // player 1's Back goes down
        if (ThimsyDeviceKeys.chordKeyCounts(false, false)) armed = false;  // player 2's Back/B comes up
        check(armed, "JM2: a release from another device does not cancel player 1's hold");
        if (ThimsyDeviceKeys.chordKeyCounts(true, true)) armed = false;    // an injected Back up
        check(armed, "JM2: an injected key does not cancel it either");
        if (ThimsyDeviceKeys.chordKeyCounts(false, true)) armed = false;   // player 1's own release
        check(!armed, "JM2: player 1's release ends it");
        check(!ThimsyDeviceKeys.chordKeyCounts(false, false) && !ThimsyDeviceKeys.chordKeyCounts(true, false),
                "JM2: a key that is not player 1's never counts");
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


@slow_tier
class Phase4(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.live = live_patch(cls.patch)

    def test_nanoabxy_host(self):
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
        work = pathlib.Path(tempfile.mkdtemp(prefix="pad56-p4-"))
        # NanoAbxy.h with the shared headers it reads the pads' code families from.
        for name in ("NanoAbxy.h", "NanoPadStandard.h", "NanoButtonMap.h", "NanoBrowserPad.h", "NanoDpadAxis.h",
                     "NanoHotkeyCombo.h", "NanoSlots.h"):
            header = new_file(self.patch, f"{NANO}/{name}")
            self.assertIsNotNone(header, name)
            (work / name).write_text(header, encoding="utf-8")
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
        self.assertIn("if (menuFd < 0) menuFd = fdMenuAllowed(fd) ? 1 : 0;", patch)   # once per fd and pass (NM-6)
        self.assertIn("return nanoabxy::menuEventAllowed(fdPlayer(fd), anySlotFd());", patch)
        # The hotkeys Nano takes itself: player 1's, with Controller Enable off too (NanoFirstPad.h).
        down = patch[patch.index("bool NanoMenu::anbernicPhysicallyDown(int* fdOut) {"):]
        self.assertIn("if (!fdHotkeys(fd)) continue;", down[:down.index("\n}\n")])
        self.assertIn("&& !mGpTestActive && !mGpCalibActive && !fdHotkeys(fd)) continue;", patch)
        self.assertIn("if (e.type == EV_KEY) devices.settleGuests();", patch)
        # ABXY Swap player 1 only (T-N22): the swap question of the one unswap every platform shares.
        self.assertIn("unswapWith(fd, ev, isGammapadPad, [fd] { return swapOn() && slotOf(fd) <= 1; }, codesOf);",
                      patch)
        # PhoneWindowManager: chord gate, held helpers, pad device by name, fallback (T-P1..T-P6).
        self.assertIn("final boolean nanoPlayerOne = nanoPlayerOnePress(event, policyFlags);", patch)
        self.assertIn("final boolean nanoChordKey = ThimsyDeviceKeys.chordKeyCounts(", patch)
        self.assertIn("private boolean nanoPlayerOneKey(KeyEvent event)", patch)
        self.assertIn("nanoHeldOnPlayerOne(keyCode)", patch)
        self.assertIn('"Thimsy Player 1".equals(dev.getName())', patch)
        # The block now sits inside BASE's own fallback code, in a real `git diff` hunk (review JB1: the
        # old hand-written hunk named a WindowState signature that does not exist, was rejected, and
        # left the fallback block out of the build), so the signature is no longer part of the patch.
        self.assertNotIn("dispatchUnhandledKey(WindowState", patch)
        # T-P4/T-P5: the Back/emergency holds and the function-hold
        # ownership run only for player 1's key, so a slot 2 Back neither
        # starts nor cancels slot 1's hold and a slot 2 key during P1's
        # Anbernic hold neither completes nor cancels it. Order matters:
        # the gate is in the condition, before the hold calls.
        hold = patch.index("nanoEmergencyHoldKey(down);")
        cond = patch.rindex("        if (nanoChordKey\n", 0, hold)
        self.assertLess(hold - cond, 300, "the hold's condition is the chord gate")
        self.assertLess(patch.rindex("final boolean nanoChordKey = ThimsyDeviceKeys.chordKeyCounts(", 0, cond), cond)
        self.assertIn("nanoBackHoldKey(down, nanoKeys.sharedBack", patch[hold:hold + 400])
        self.assertIn("if (nanoReadKey && anbernicKey && nanoPlayerOne) {", patch)
        # T-P2 wiring: held state is polled on player 1's devices only.
        self.assertIn("for (int k : ThimsyDeviceKeys.comboOtherButtons(combo)) {\n"
                      "            if (nanoHeldOnPlayerOne(k)) return true;", patch)
        self.assertIn("for (int k : ThimsyDeviceKeys.TRIGGER_HELD_KEYCODES) {\n"
                      "            if (nanoHeldOnPlayerOne(k)) return true;", patch)
        self.assertIn("return mInputManagerInternal == null || nanoHeldOnPlayerOne(keyCode);",
                      patch)
        # The BACK/HOME/MENU fallback block sits where the fallback action is chosen, for every action,
        # so a blocked key-up neither sends a stray BACK up nor drops a player 1 press's entry.
        self.assertIn("ThimsyDeviceKeys.fallbackBlocked(fallbackAction.keyCode,\n"
                      "                            !nanoPlayerOneSnapshot().gammapadRunning || nanoPlayerOneKey(event))", patch)
        self.assertIn("if (initialDown) fallbackAction.recycle();", patch)
        # Review Jm1/JM3: no property read per key, no mutable shared cache.
        body = patch[patch.index("private boolean nanoPlayerOneKey(KeyEvent event) {"):]
        body = body[:body.index("\n    }\n")]
        self.assertNotIn("SystemProperties", body)
        self.assertNotIn("mNanoPlayerOneCache", patch)
        self.assertNotIn("mNanoPlayerOneGen", patch)
        self.assertIn("private volatile ThimsyDeviceKeys.PlayerOneSnapshot mNanoPlayerOne;", patch)
        snap = patch[patch.index("private ThimsyDeviceKeys.PlayerOneSnapshot nanoPlayerOneSnapshot() {"):]
        snap = snap[:snap.index("\n    }\n")]
        self.assertIn("s.fresh(now,", snap)
        self.assertNotIn("SystemProperties", snap)   # the property read is in the rebuild only
        build = patch[patch.index("private ThimsyDeviceKeys.PlayerOneSnapshot nanoBuildPlayerOneSnapshot(long now) {"):]
        build = build[:build.index("\n    }\n")]
        self.assertIn('SystemProperties.get("init.svc.gammapad"', build)
        held = patch[patch.index("private boolean nanoHeldOnPlayerOne(int keyCode) {"):]
        held = held[:held.index("\n    }\n")]
        self.assertNotIn("SystemProperties", held)
        # JF1: the walk is ThimsyDeviceKeys.heldOnPlayerOne (host-run in test_padmerge56_fix_javafw);
        # a not-held key costs the one any-device query it always did, before any per-device walk
        self.assertIn("ThimsyDeviceKeys.heldOnPlayerOne(mNanoKeyState, mNanoPlayerOneSupplier, keyCode)", held)
        walk = patch[patch.index("static boolean heldOnPlayerOne("):]
        walk = walk[:walk.index("\n    }\n")]
        self.assertLess(walk.index("query.state(-1,"), walk.index("playerOneIds()"))
        # nano-rescue's filter (T-R1).
        self.assertIn("if (!devices.menuAllowed(fd)) continue;", patch)
        # No identity property reads left in the player-1 paths.
        self.assertNotIn('nanoIntProp("persist.gammaos.gamepad.device_vid"', patch)


if __name__ == "__main__":
    unittest.main()
