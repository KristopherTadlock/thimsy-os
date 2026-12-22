"""adb asks for each computer once, and takes no connection from the device itself (OWNER_DECISIONS_45
lockdown58-2). The address check (packages/modules/adb/daemon/own_device.cpp) is built with g++ from the
patch and run against its own AOSP test; the rest is read from the patch and, for the files it only
changes, from an AOSP tree.
"""
import os
import re
import unittest

from tests import util
from tests.unit import test_app_lockdown_guard as guard
from tests.unit import test_padmerge56 as pad
from tests.unit import test_screen_arrangement as arrangement

ADB = "packages/modules/adb"
BASE_MK = "device/phh/treble/base.mk"
TV_MK = "device/phh/treble/lineage_tv_arm64_bvN.mk"
PROP_FILES = (BASE_MK, TV_MK, "device/phh/treble/system.prop", "build/make/target/board/gsi_system_ext.prop")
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
