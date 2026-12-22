"""No app can make itself a controller: /dev/uinput is for system_server and gammapad (OWNER_DECISIONS_45
lockdown58-3). Read from the patch and an AOSP tree; a vendor's own ueventd rule is a device check."""
import os
import re
import unittest

from tests import util
from tests.unit import test_padmerge56 as pad

UEVENTD = "system/core/rootdir/ueventd.rc"
RC = "frameworks/native/services/gammapad/gammapad.rc"
ZYGOTE = "frameworks/base/core/java/com/android/internal/os/ZygoteInit.java"
AID_UHID = "3011"


class InputNodes(unittest.TestCase):
    def text(self, rel):
        path = os.path.join(util.AOSP, rel)
        if not os.path.isfile(path):
            pad.missing_prerequisite(self, f"the shipped {rel}")
        with open(path, encoding="utf-8") as f:
            return f.read()

    def test_uinput_is_not_for_everyone(self):
        rules = re.findall(r"^/dev/(uinput|uhid)\s+(\d+)\s+(\w+)\s+(\w+)$", self.text(UEVENTD), re.M)
        self.assertEqual(sorted(rules), [("uhid", "0660", "uhid", "uhid"), ("uinput", "0660", "uhid", "uhid")])

    def test_gammapad_is_in_the_group_that_may_open_it(self):
        self.assertRegex(self.text(RC), r"\n    group system input uhid\n")

    def test_system_server_is_in_it_too(self):
        groups = re.search(r'"--setgroups=([\d,]*)"\s*\+ "([\d,]*)"', self.text(ZYGOTE))
        self.assertIn(AID_UHID, (groups.group(1) + groups.group(2)).split(","))

    def test_the_touch_maps_are_the_mapper_apps_and_gammapads(self):
        rc = self.text(RC)
        self.assertIn("    mkdir /data/misc/gammapad/screenmap 0770 system input\n", rc)
        self.assertRegex(rc, r"\n    user system\n")
        self.assertNotIn("0777", rc)
        manifest = self.text("packages/apps/GammaScreenMapper/AndroidManifest.xml")
        self.assertIn('android:sharedUserId="android.uid.system"', manifest)


if __name__ == "__main__":
    unittest.main()
