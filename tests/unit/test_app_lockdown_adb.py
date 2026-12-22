"""adb asks for each computer once, and takes no connection from the device itself (OWNER_DECISIONS_45
lockdown58-2). The address check (packages/modules/adb/daemon/own_device.cpp) is built with g++ from the
patch and run against its own AOSP test; the rest is read from the patch and, for the files it only
changes, from an AOSP tree.
"""
import os
import re
import subprocess
import unittest

from tests import util
from tests.unit import test_app_lockdown_guard as guard
from tests.unit import test_padmerge56 as pad
from tests.unit import test_screen_arrangement as arrangement

ADB = "packages/modules/adb"
BASE_MK = "device/phh/treble/base.mk"
TV_MK = "device/phh/treble/lineage_tv_arm64_bvN.mk"
PROP_FILES = (BASE_MK, TV_MK, "device/phh/treble/system.prop", "build/make/target/board/gsi_system_ext.prop")
NANO = "frameworks/base/cmds/gammaos-nano"
SERVER = "frameworks/base/services/core/java/com/android/server"
MANAGER = SERVER + "/adb/AdbDebuggingManager.java"
WAIT = SERVER + "/gammaos/ThimsyAdbWait.java"
SETTINGS = "frameworks/base/core/java/android/provider/Settings.java"


def make_list(text, name):
    """The words every "NAME += ..." of a makefile adds."""
    words = []
    for m in re.finditer(r"^%s \+=((?:[^\n]*\\\n)*[^\n]*)" % name, text, re.M):
        words += m.group(1).replace("\\\n", " ").split()
    return words


class OwnDevice(util.TestCase):
    def test_the_address_checks_own_cases_pass(self):
        patch = guard.patch_text()
        os.makedirs(self.path("daemon"))
        for name in ("own_device.h", "own_device.cpp", "own_device_test.cpp"):
            text = guard.extract(patch, f"{ADB}/daemon/{name}", self.path("daemon"))
        out = guard.run_gtest(self, [self.path("daemon/own_device.cpp"), self.path("daemon/own_device_test.cpp")],
                              [self.tmp], "own_device")
        cases = re.findall(r"^TEST\((\w+), (\w+)\)", text, re.M)
        self.assertGreater(len(cases), 14)
        for suite, case in cases:
            self.assertIn(f"[       OK ] {suite}.{case}\n", out)


class VolumeKeys(util.TestCase):
    """A waiting key on the cable, allowed with both volume keys: the two ends' own cases, then the parts
    between them read from the patch."""

    def text(self, rel):
        text = arrangement.new_file(guard.patch_text(), rel)
        if text is None:
            path = os.path.join(util.AOSP, rel)
            if not os.path.isfile(path):
                pad.missing_prerequisite(self, f"the shipped {rel}")
            text = util.slurp(path, text=True)
        return text

    def test_the_holds_own_cases_pass(self):
        patch = guard.patch_text()
        guard.extract(patch, f"{NANO}/NanoAdbHold.h", self.tmp)
        text = guard.extract(patch, f"{NANO}/test/unit/NanoAdbHold_test.cpp", self.tmp)
        out = guard.run_gtest(self, [self.path("NanoAdbHold_test.cpp")], [self.tmp], "adbhold")
        cases = re.findall(r"^TEST\((\w+), (\w+)\)", text, re.M)
        self.assertGreater(len(cases), 9)
        for suite, case in cases:
            self.assertIn(f"[       OK ] {suite}.{case}\n", out)

    def test_the_waits_own_cases_pass(self):
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac")
        guard.extract(guard.patch_text(), WAIT, self.tmp)
        built = subprocess.run([javac, "-Xlint:all", "-Werror", "-encoding", "UTF-8", "-d", self.path("classes"),
                                os.path.join(util.TESTS, "fixtures/thimsy_adb_wait/AdbWaitCheck.java"),
                                self.path("ThimsyAdbWait.java")], capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        ran = subprocess.run([java, "-cp", self.path("classes"), "AdbWaitCheck"], capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        self.assertIn("all passed", ran.stdout)

    def test_nano_rescue_feeds_it_the_devices_own_keys_only(self):
        code = self.text(f"{NANO}/rescue/nano_rescue.cpp")
        self.assertIn("nanoadbhold::ownDevice(id.bustype, real)", code)
        loop = code[code.index("int main() {"):]
        self.assertIn("if (devices.own(fd)) {", loop)
        self.assertEqual(loop.count("adbHold.key("), 1)
        # Before the menu's own filter, which drops what isn't player 1's.
        self.assertLess(loop.index("adbHold.key("), loop.index("if (!devices.menuAllowed(fd)) continue;"))
        self.assertIn("ie[k].code == SYN_DROPPED) adbHold.forget(fd);", loop)
        service = self.text(f"{NANO}/gammaos-nano.rc")
        service = service[service.index("service nano-rescue "):]
        self.assertRegex(service[:700], r"\n    capabilities [^\n]*\bCHOWN DAC_OVERRIDE\n")

    def test_system_server_takes_an_order_and_only_for_the_waiting_key(self):
        code = self.text(MANAGER)
        take = code[code.index("private static String takeNanoApproval()"):]
        self.assertIn("NanoOrder.take(value, NanoOrderCodec.ADB_APPROVE)", take[:600])
        look = code[code.index("private void lookAtNanoWait("):code.index("private void askNanoAboutKey(")]
        approve = look[look.index("case APPROVE:"):look.index("case REFUSE:")]
        self.assertIn("allowDebugging(true, key);", approve)
        self.assertEqual(code.count("allowDebugging(true, key)"), 1)
        ask = code[code.index("private void askNanoAboutKey("):]
        self.assertLess(ask.index("if (!wait.end()) return;"), ask.index("allowDebugging(always, key);"))

    def test_the_hold_turns_no_accessibility_feature_on(self):
        code = self.text("frameworks/base/services/core/java/com/android/server/policy/PhoneWindowManager.java")
        rule = code[code.index("new TwoKeysCombinationRule(KEYCODE_VOLUME_DOWN, KEYCODE_VOLUME_UP)"):]
        self.assertLess(rule.index('"sys.thimsy.adb.pending"'), rule.index("mAccessibilityShortcutController"))


class Daemon(unittest.TestCase):
    def setUp(self):
        self.patch = guard.patch_text()

    def test_both_network_listeners_check_the_peer_before_a_transport(self):
        for name, call in (("transport_local.cpp", "register_socket_transport("),
                           ("adb_wifi.cpp", "register_socket_transport(")):
            code = arrangement.section_post(self.patch, f"{ADB}/daemon/{name}")
            check = code.index("if (IsOwnDevice(reinterpret_cast<sockaddr*>(&peer), peer_len, ReadOwnAddresses()))")
            self.assertIn("&peer_len", code[:check])
            if call in code:
                self.assertLess(check, code.index(call), name)

    def test_there_is_no_listener_without_a_property(self):
        code = arrangement.section_post(self.patch, f"{ADB}/daemon/main.cpp")
        self.assertIn("TcpPortFromProperties(service_port, persist_port)", code)
        self.assertNotIn("is_usb", code)
        self.assertNotIn("DEFAULT_ADB_LOCAL_TRANSPORT_PORT", code)

    def test_the_check_is_in_adbds_library_and_its_test_in_adbds_suite(self):
        bp = arrangement.section_post(self.patch, f"{ADB}/Android.bp")
        self.assertIn('"daemon/own_device.cpp",', bp)
        self.assertIn('"daemon/own_device_test.cpp",', bp)


class Properties(unittest.TestCase):
    def text(self, rel):
        path = os.path.join(util.AOSP, rel)
        if not os.path.isfile(path):
            pad.missing_prerequisite(self, f"the shipped {rel}")
        with open(path, encoding="utf-8") as f:
            return f.read()

    def test_no_file_of_the_image_switches_the_approval_off(self):
        for rel in PROP_FILES:
            self.assertNotIn("ro.adb.secure=0", self.text(rel), rel)

    def test_both_products_switch_it_on_as_a_product_property(self):
        for rel in (BASE_MK, TV_MK):
            self.assertIn("ro.adb.secure=1", make_list(self.text(rel), "PRODUCT_PRODUCT_PROPERTIES"), rel)

    def test_usb_debugging_stays_on_by_default(self):
        for rel in (BASE_MK, TV_MK):
            self.assertIn("persist.sys.usb.config=adb",
                          make_list(self.text(rel), "PRODUCT_SYSTEM_DEFAULT_PROPERTIES"), rel)

    def test_an_approval_does_not_expire(self):
        text = arrangement.section_post(guard.patch_text(), SETTINGS)
        self.assertRegex(text, r"long DEFAULT_ADB_ALLOWED_CONNECTION_TIME = 0;")

    def test_the_switch_for_expiring_approvals_still_has_an_off(self):
        text = arrangement.section_post(guard.patch_text(), "packages/apps/Settings/src/com/android/settings/"
                                        "development/AdbAuthorizationTimeoutPreferenceController.java")
        self.assertIn("REVOKE_AFTER_MS = 604800000;", text)
        self.assertIn("authTimeout = REVOKE_AFTER_MS;", text)


if __name__ == "__main__":
    unittest.main()
