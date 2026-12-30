"""The trigger policy keys (xbox_triggers_plan.md, hotkey path design B): with the virtual pad's
triggers analog only, gammapad's "Thimsy Trigger Keys" device (phys gammapad-triggers, 045e:0f02)
presses KEY_MACRO1/KEY_MACRO2 when a trigger crosses half its travel and lets go below 37.5%.
PhoneWindowManager takes them as BUTTON_L2/R2 for the Anbernic and hotkey-combo chords and never
passes them on.

ThimsyDeviceKeys.triggerPadButton runs on the host in test_device_keys; these are the source pins no
host run reaches: the public interceptKeyBeforeQueueing is a wrapper that returns 0 for a trigger key,
the translated key stops before the stock tail, a held trigger keeps the combo from chording, the
button map names the pad, the stock MACRO_1..4 drop stays, and the numbers agree across gammapad's
TriggerGate.h (thresholds in TriggerThreshold.h), ThimsyDeviceKeys and Generic.kl. With the
RetroArch Back override on, a trigger pulled while Back is held still puts Select down (the key is
never dispatched, so interceptKeyBeforeDispatching's override cannot see it).
"""
import re

from tests import util
from tests.unit import test_screen_arrangement as arrangement

POLICY_REL = "frameworks/base/services/core/java/com/android/server/policy/"
PM_REL = POLICY_REL + "PhoneWindowManager.java"
KEYS_REL = POLICY_REL + "ThimsyDeviceKeys.java"
GATE_REL = "frameworks/native/services/gammapad/TriggerGate.h"
THRESHOLD_REL = "frameworks/native/services/gammapad/TriggerThreshold.h"
GENERIC_KL_REL = "frameworks/base/data/keyboards/Generic.kl"
KEYEVENT_REL = "frameworks/base/core/java/android/view/KeyEvent.java"


def removed_lines(patch, rel):
    """The lines REL's section of PATCH takes out (without their '-')."""
    out, inside = [], False
    for line in patch.split("\n"):
        if line.startswith("diff --git "):
            if inside:
                break
            inside = line == f"diff --git a/{rel} b/{rel}"
        elif inside and line.startswith("-") and not line.startswith("---"):
            out.append(line[1:])
    return out


def method(text, signature):
    """The body of the method whose declaration line contains SIGNATURE, by brace count."""
    at = text.index(signature)
    start = text.index("{", at)
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    raise AssertionError(f"no end to {signature}")


def int_const(text, name):
    m = re.search(r"\b" + re.escape(name) + r"\s*=\s*(0x[0-9a-fA-F]+|\d+)", text)
    return int(m.group(1), 0) if m else None


class PolicySide(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.pm = arrangement.section_post(cls.patch, PM_REL)
        cls.keys = arrangement.new_file(cls.patch, KEYS_REL)

    def test_sources_shipped(self):
        self.assertIsNotNone(self.pm, "the patch has no PhoneWindowManager section")
        self.assertIsNotNone(self.keys, "the patch does not create ThimsyDeviceKeys.java")

    def test_public_method_is_the_wrapper(self):
        body = method(self.pm, "public int interceptKeyBeforeQueueing(KeyEvent event, int policyFlags)")
        self.assertIn("final int pad = nanoTriggerPadButton(event, policyFlags);", body)
        # The translated key goes through the Impl, and 0 is returned whatever it says: never queued.
        self.assertRegex(body, r"interceptKeyBeforeQueueingImpl\(padEvent, policyFlags, true\);\s*return 0;")
        self.assertIn("return interceptKeyBeforeQueueingImpl(event, policyFlags, false);", body)
        # BUTTON_L2/R2 as a gamepad key with the trigger key's times (freshDown holds on the press).
        self.assertRegex(body, r"KeyEvent\.obtain\(event\.getDownTime\(\), event\.getEventTime\(\),\s*"
                               r"event\.getAction\(\), pad, 0, 0, event\.getDeviceId\(\), 0, event\.getFlags\(\),\s*"
                               r"InputDevice\.SOURCE_GAMEPAD, event\.getDisplayId\(\), null\)")
        # A parameter, not a field: injected keys come in on other threads.
        self.assertNotRegex(self.pm, r"private\s+(volatile\s+)?boolean\s+mNanoTrigger")

    def test_trigger_key_gate(self):
        body = method(self.pm, "private int nanoTriggerPadButton(KeyEvent event, int policyFlags)")
        self.assertRegex(body, r"keyCode != KeyEvent\.KEYCODE_MACRO_1 && keyCode != KeyEvent\.KEYCODE_MACRO_2\s*"
                               r"&& keyCode != KeyEvent\.KEYCODE_MACRO_3\) \{\s*return 0;")
        self.assertIn("ThimsyDeviceKeys.triggerPadButton(keyCode, dev.getVendorId(), dev.getProductId(),", body)
        self.assertIn("(policyFlags & WindowManagerPolicy.FLAG_INJECTED) != 0", body)
        # The cheap keycode test comes before the device lookup.
        self.assertLess(body.index("KEYCODE_MACRO_3) {"), body.index("getInputDevice("))

    def test_impl_stops_before_the_stock_tail(self):
        self.assertIn("private int interceptKeyBeforeQueueingImpl(KeyEvent event, int policyFlags, boolean nanoTrigger)",
                      self.pm)
        self.assertRegex(self.pm, r"if \(nanoTrigger\) \{\n(\s*//.*\n)*"
                                  r"\s*if \(keyCode != KeyEvent\.KEYCODE_DPAD_CENTER\) gammaTriggerBackSelect\(event\);\n"
                                  r"\s*return 0;\n\s*\}\n"
                                  r"\s*boolean isWakeKey = \(policyFlags & WindowManagerPolicy\.FLAG_WAKE\) != 0")
        self.assertEqual(self.pm.count("if (nanoTrigger) {"), 1)
        # Every earlier way out of the Thimsy chord section returns 0, so the wrapper's 0 changes nothing
        # for them.
        start = self.pm.index("private int interceptKeyBeforeQueueingImpl(")
        head = self.pm[start:self.pm.index("if (nanoTrigger) {")]
        returns = re.findall(r"\breturn\b([^;]*);", head)
        self.assertTrue(returns)
        for value in returns:
            self.assertEqual(value.strip(), "0", value)

    def test_back_override_select_for_a_trigger(self):
        # Review finding: Back held + a trigger was Select + L2/R2 in RetroArch (override on) because
        # the dispatched BUTTON_L2/R2 reached interceptKeyBeforeDispatching. The trigger key is never
        # dispatched, so the same Select-down runs from the trigger path.
        body = method(self.pm, "private void gammaTriggerBackSelect(KeyEvent padEvent)")
        gate = body[:body.index("mHandler.post(")]
        # Cheap checks on the reader thread, press only, Back held, once per combo, override on.
        self.assertIn("padEvent.getAction() != KeyEvent.ACTION_DOWN || !mBackPressed || mRetroarchSelectDown) return;", gate)
        self.assertIn('SystemProperties.getInt("persist.gammaos.retroarchoverride.backbutton", 0) != 1) return;', gate)
        self.assertNotIn("getForegroundAppPackageName", gate)
        self.assertNotIn("sendBtnSelectDown", gate)
        # On the handler: RetroArch in front, Select on the virtual pad (the Trigger Keys device has
        # no BTN_SELECT), on the device gammaBackReleased lets go of.
        post = body[body.index("mHandler.post("):]
        self.assertIn('fgApp.toLowerCase().contains("retroarch")', post)
        self.assertIn("nanoPadDeviceFor(deviceId)", post)
        self.assertIn("mRetroarchComboDeviceId = padId;", post)
        self.assertIn("(mRetroarchComboDeviceId != -1) ? mRetroarchComboDeviceId : mBackDeviceId", post)
        self.assertIn("sendBtnSelectDown(getDevicePathForDeviceId(targetDeviceId));", post)
        # The Back release path still lets Select go from the same combo device.
        release = method(self.pm, "private void gammaBackReleased()")
        self.assertIn("(mRetroarchComboDeviceId != -1) ? mRetroarchComboDeviceId : mBackDeviceId", release)
        self.assertIn("sendBtnSelectUp(", release)

    def test_held_trigger_blocks_the_combo(self):
        body = method(self.pm, "private boolean nanoOtherPadButtonHeld(int[] combo, int deviceId)")
        self.assertIn("ThimsyDeviceKeys.comboOtherButtons(combo)", body)
        # padmerge56 section 11: player 1's devices only (a player 2's held button does not spoil
        # player 1's combo), and a trigger held on the Trigger Keys device still does.
        self.assertRegex(body, r"for \(int k : ThimsyDeviceKeys\.TRIGGER_HELD_KEYCODES\) \{\s*"
                               r"if \(nanoHeldOnPlayerOne\(k\)\) return true;")
        held = method(self.pm, "private boolean nanoHeldOnPlayerOne(int keyCode)")
        self.assertIn("ThimsyDeviceKeys.heldOnPlayerOne(mNanoKeyState, mNanoPlayerOneSupplier, keyCode)", held)
        # the query behind it asks one device (-1: any) with SOURCE_ANY; the walk itself runs on the host
        # in test_padmerge56_fix_javafw (JF1)
        self.assertIn("getKeyCodeState(deviceId, InputDevice.SOURCE_ANY, keyCode)", self.pm)

    def test_button_map_names_the_pad(self):
        self.assertIn("nanoSummonButtonMap(nanoTrigger ? nanoPadDeviceFor(event.getDeviceId()) : event.getDeviceId());",
                      self.pm)
        body = method(self.pm, "private int nanoPadDeviceFor(int deviceId)")
        # padmerge56 Q3: the slot identity is fixed, so the pad is player 1's slot device by name and
        # 045e:0b13 (its controller number 1 breaks a tie), not whatever device_vid/device_pid name.
        self.assertIn('!"Thimsy Player 1".equals(dev.getName())', body)
        self.assertIn("dev.getVendorId() != ThimsyDeviceKeys.SLOT_VENDOR", body)
        self.assertIn("dev.getProductId() != ThimsyDeviceKeys.SLOT_PRODUCT", body)
        self.assertIn("if (dev.getControllerNumber() == 1) return id;", body)
        self.assertNotIn("device_vid", body)
        self.assertIn("return byName >= 0 ? byName : deviceId;", body)

    def test_hotkey_defaults_stay_on_the_triggers(self):
        # Anbernic + R2 fast forward and + L2 rewind by default: the translated keys reach these.
        self.assertIn('nanoHotkeyButton("fastforward", KeyEvent.KEYCODE_BUTTON_R2)', self.pm)
        self.assertIn('nanoHotkeyButton("rewind", KeyEvent.KEYCODE_BUTTON_L2)', self.pm)

    def test_stock_macro_drop_kept(self):
        # AOSP 14 drops MACRO_1..4 (result &= ~ACTION_PASS_TO_USER): the patch must not take it out.
        for line in removed_lines(self.patch, PM_REL):
            self.assertNotIn("KEYCODE_MACRO_", line)
            self.assertNotIn("~ACTION_PASS_TO_USER", line)

    def test_device_keys_constants(self):
        self.assertEqual(int_const(self.keys, "TRIGGER_KEYS_VENDOR"), 0x045E)
        self.assertEqual(int_const(self.keys, "TRIGGER_KEYS_PRODUCT"), 0x0F02)
        self.assertEqual(int_const(self.keys, "KEYCODE_MACRO_1"), 313)
        self.assertEqual(int_const(self.keys, "KEYCODE_MACRO_2"), 314)
        self.assertRegex(self.keys, r"TRIGGER_HELD_KEYCODES = \{KEYCODE_MACRO_1, KEYCODE_MACRO_2\};")
        # comboOtherButtons keeps BUTTON_L2/R2 (digital_triggers=1, pads with gammapad off): Nano parity.
        body = method(self.keys, "static int[] comboOtherButtons(int[] pair)")
        self.assertIn("BUTTON_L2", body)
        self.assertIn("BUTTON_R2", body)


class Consistency(util.TestCase):
    """The numbers gammapad sends and the policy reads are the same."""

    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.keys = arrangement.new_file(cls.patch, KEYS_REL)

    def test_trigger_gate_matches(self):
        gate = arrangement.new_file(self.patch, GATE_REL)
        if gate is None:
            self.skipTest("the patch does not create gammapad's TriggerGate.h yet")
        self.assertEqual(int_const(gate, "kTriggerKeyL"), 0x290)
        self.assertEqual(int_const(gate, "kTriggerKeyR"), 0x291)
        self.assertEqual(int_const(gate, "kDirectionKey"), 0x292)
        self.assertEqual(int_const(gate, "kTriggerKeysVendor"), int_const(self.keys, "TRIGGER_KEYS_VENDOR"))
        self.assertEqual(int_const(gate, "kTriggerKeysProduct"), int_const(self.keys, "TRIGGER_KEYS_PRODUCT"))
        # The thresholds live in the shared TriggerThreshold.h, which TriggerGate.h includes.
        self.assertIn('#include "TriggerThreshold.h"', gate)
        threshold = arrangement.new_file(self.patch, THRESHOLD_REL)
        self.assertIsNotNone(threshold, "the patch does not create gammapad's TriggerThreshold.h")
        self.assertEqual(int_const(threshold, "kTriggerPress"), 16384)
        self.assertEqual(int_const(threshold, "kTriggerRelease"), 12288)
        self.assertIn('"gammapad-triggers"', gate)
        self.assertIn('"Thimsy Trigger Keys"', gate)

    def test_generic_kl_maps_the_macro_keys(self):
        kl = arrangement.shipped_text(self.patch, GENERIC_KL_REL)
        if kl is None:
            self.skipTest("neither the patch nor the AOSP tree ships Generic.kl")
        self.assertRegex(kl, r"(?m)^key\s+656\s+MACRO_1\s*$")
        self.assertRegex(kl, r"(?m)^key\s+657\s+MACRO_2\s*$")
        self.assertRegex(kl, r"(?m)^key\s+658\s+MACRO_3\s*$")

    def test_android_keycodes(self):
        ke = arrangement.shipped_text(self.patch, KEYEVENT_REL)
        if ke is None:
            self.skipTest("neither the patch nor the AOSP tree ships KeyEvent.java")
        self.assertEqual(int_const(ke, "KEYCODE_MACRO_1"), int_const(self.keys, "KEYCODE_MACRO_1"))
        self.assertEqual(int_const(ke, "KEYCODE_MACRO_2"), int_const(self.keys, "KEYCODE_MACRO_2"))
        self.assertEqual(int_const(ke, "KEYCODE_MACRO_3"), int_const(self.keys, "KEYCODE_MACRO_3"))
        self.assertEqual(int_const(ke, "KEYCODE_DPAD_CENTER"), int_const(self.keys, "KEYCODE_DPAD_CENTER"))
        self.assertEqual(int_const(ke, "KEYCODE_BUTTON_L2"), 104)
        self.assertEqual(int_const(ke, "KEYCODE_BUTTON_R2"), 105)
