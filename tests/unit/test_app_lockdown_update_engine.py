"""Android's own updater answers only root and system (OWNER_DECISIONS_45 lockdown58-4).

update_engine writes partitions as root and never asked who calls; the policy alone decided, which stops
nobody on a device that boots permissive. The gate in front of both of its services is built with g++ from
the patch and runs its own AOSP test, with stand-ins for binder. That both services have it is read here.
"""
import os
import re
import unittest

from tests import util
from tests.unit import test_app_lockdown_guard as guard
from tests.unit import test_padmerge56 as pad
from tests.unit import test_screen_arrangement as arrangement

ENGINE = "system/update_engine"
STUBS = os.path.join(util.TESTS, "fixtures", "update_engine_binder")


class Gate(util.TestCase):
    def test_its_own_cases_pass(self):
        patch = guard.patch_text()
        os.makedirs(self.path("update_engine/aosp"))
        guard.extract(patch, f"{ENGINE}/aosp/binder_system_callers.h", self.path("update_engine/aosp"))
        text = guard.extract(patch, f"{ENGINE}/aosp/binder_system_callers_unittest.cc", self.tmp)
        out = guard.run_gtest(self, [self.path("binder_system_callers_unittest.cc")], [self.tmp, STUBS], "gate")
        cases = re.findall(r"^TEST\((\w+), (\w+)\)", text, re.M)
        self.assertEqual(len(cases), 3)
        for suite, case in cases:
            self.assertIn(f"[       OK ] {suite}.{case}\n", out)


class Services(unittest.TestCase):
    def post(self, rel):
        text = arrangement.new_file(guard.patch_text(), rel)
        if text is None:
            path = os.path.join(util.AOSP, rel)
            if not os.path.isfile(path):
                pad.missing_prerequisite(self, f"the shipped {rel}")
            text = util.slurp(path, text=True)
        return text

    def test_both_services_are_behind_it(self):
        for name, bn in (("binder_service_android.h", "BnUpdateEngine"),
                         ("binder_service_stable_android.h", "BnUpdateEngineStable")):
            text = self.post(f"{ENGINE}/aosp/{name}")
            self.assertIn(f"    : public SystemCallersOnly<android::os::{bn}>,\n", text)
            self.assertNotIn("onTransact", text)   # nothing goes round it
            self.assertNotIn(f"public android::os::{bn}", text)

    def test_the_callers_we_ship_are_system(self):
        for app in ("Updater/app/src/main", "Settings"):
            self.assertIn('android:sharedUserId="android.uid.system"',
                          self.post(f"packages/apps/{app}/AndroidManifest.xml"), app)

    def test_aosp_builds_its_test(self):
        self.assertIn('"aosp/binder_system_callers_unittest.cc",', self.post(f"{ENGINE}/Android.bp"))


if __name__ == "__main__":
    unittest.main()
