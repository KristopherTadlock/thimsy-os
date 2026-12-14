# SPDX-License-Identifier: MIT
"""USB file transfer (MTP), stages M1 and M2 of mtp_plan.md (DECISIONS.md CU-W40-D8-1): the
kernel options the gadget and uMTP-Responder need, pinned for RK3566 and stated by its linux.d;
Buildroot's umtprd in the RK3566 hardware pack; device.json's usb block and the ARCs' entries.

Standard library only; nothing is built."""

import json
import sys
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(LINUX / "tools" / "thimsy-import"))

from thimsy_import import devicejson, kconfig  # noqa: E402

CRITICAL = LINUX / "tools" / "thimsy-import" / "kernel-critical.conf"
MTP_CONF = LINUX / "tools" / "thimsy-import" / "kernel-critical.d" / "mtp.conf"
RK3566_D = LINUX / "board" / "rk3566" / "linux.d"
HW_RK3566 = LINUX / "configs" / "fragments" / "hw-rk3566.fragment"

# mtp_plan.md section 3.2's ten options, all built in.
OPTIONS = ("CONFIG_POSIX_MQUEUE", "CONFIG_USB_GADGET", "CONFIG_USB_DWC3", "CONFIG_USB_DWC3_DUAL_ROLE",
           "CONFIG_PHY_ROCKCHIP_INNO_USB2", "CONFIG_EXTCON", "CONFIG_CONFIGFS_FS", "CONFIG_USB_CONFIGFS",
           "CONFIG_USB_CONFIGFS_F_FS", "CONFIG_USB_F_FS")


class TestKernel(unittest.TestCase):
    def test_the_ten_options_are_pinned_for_rk3566(self) -> None:
        pinned = kconfig.read_critical(MTP_CONF, "RK3566")
        self.assertEqual(sorted(pinned), sorted(OPTIONS))
        for opt, (want, reason) in pinned.items():
            with self.subTest(opt=opt):
                self.assertEqual(want, "y")
                self.assertTrue(reason, "a comment line above %s says why" % opt)

    def test_not_gadget_only(self) -> None:
        # Gadget-only DWC3 drops host mode for both controllers; the ARC's second DWC3 is its host port.
        crit = kconfig.read_critical_set(CRITICAL, "RK3566")
        self.assertNotIn("CONFIG_USB_DWC3_GADGET", crit)
        self.assertEqual(crit["CONFIG_USB_DWC3_DUAL_ROLE"][0], "y")

    def test_no_other_family_and_no_type_c(self) -> None:
        # RK3566 only for now; nothing pins TYPEC, which other RK3566 devices may need (section 4.7).
        for family in ("all", "H700"):
            with self.subTest(family=family):
                self.assertEqual(kconfig.read_critical(MTP_CONF, family), {})
        self.assertNotIn("CONFIG_TYPEC", kconfig.read_critical_set(CRITICAL, "RK3566"))

    def test_rk3566_linux_d_states_them(self) -> None:
        merged = kconfig.read_fragments(kconfig.fragment_files(RK3566_D))
        for opt in OPTIONS:
            with self.subTest(opt=opt):
                self.assertEqual(merged.get(opt), "y")


class TestPackage(unittest.TestCase):
    def test_umtprd_in_the_rk3566_pack(self) -> None:
        lines = HW_RK3566.read_text(encoding="utf-8").splitlines()
        self.assertIn("BR2_PACKAGE_UMTPRD=y", lines)
        self.assertIn("BR2_PACKAGE_UMTPRD=y",
                      (LINUX / "configs" / "thimsy_rk3566_hw_defconfig").read_text(encoding="utf-8").splitlines())

    def test_not_in_the_qemu_pack(self) -> None:
        # The QEMU disk has no device port; no usb block, no responder.
        self.assertNotIn("UMTPRD", (LINUX / "configs" / "thimsy_qemu_aarch64_hw_defconfig").read_text(encoding="utf-8"))


class TestUsbBlock(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.schema = devicejson.load_schema(LINUX / "schema" / "device.schema.json")
        cls.doc = json.loads((LINUX / "board/rk3566/devices/anbernic-rg-arc-d.json").read_text(encoding="utf-8"))

    def check(self, usb) -> list:
        doc = json.loads(json.dumps(self.doc))
        doc["usb"] = usb
        return devicejson.check(doc, self.schema)

    def test_what_it_takes(self) -> None:
        for good in ({"gadget": {"udc": "fcc00000.usb", "role": "peripheral", "cable": "extcon",
                                 "max_speed": "high-speed"}},
                     {"gadget": {"udc": "musb-hdrc.1.auto"}},          # the rest have defaults
                     {"gadget": {"udc": "5100000.usb", "cable": "udc", "max_speed": "full-speed"}},
                     {}):                                                # no gadget: no MTP
            with self.subTest(usb=good):
                self.assertEqual(self.check(good), [])

    def test_what_it_refuses(self) -> None:
        for bad in ({"gadget": {}},                                      # the UDC is required
                    {"gadget": {"udc": ""}},
                    {"gadget": {"udc": "../fcc00000.usb"}},              # a name, not a path
                    {"gadget": {"udc": "fcc00000.usb", "role": "host"}},  # only peripheral exists
                    {"gadget": {"udc": "fcc00000.usb", "role": "dual"}},
                    {"gadget": {"udc": "fcc00000.usb", "cable": "typec"}},
                    {"gadget": {"udc": "fcc00000.usb", "max_speed": "fast"}},
                    {"gadget": {"udc": "fcc00000.usb", "vid": "1d6b"}},  # a field it does not know
                    {"typec": {}},
                    "fcc00000.usb"):
            with self.subTest(usb=bad):
                self.assertTrue(self.check(bad))

    def test_the_arcs_describe_their_device_port(self) -> None:
        for name in ("anbernic-rg-arc-d", "anbernic-rg-arc-s"):
            with self.subTest(device=name):
                doc = json.loads((LINUX / "board/rk3566/devices" / (name + ".json")).read_text(encoding="utf-8"))
                self.assertEqual(doc["usb"], {"gadget": {"udc": "fcc00000.usb", "role": "peripheral",
                                                         "cable": "extcon", "max_speed": "high-speed"}})
                # Unverified until Phase 0 (M0): the note says so.
                self.assertTrue(doc["notes"]["/usb"].startswith("guess"))
                self.assertEqual(devicejson.check(doc, self.schema), [])

    def test_the_qemu_disk_has_none(self) -> None:
        for f in sorted(LINUX.glob("board/qemu-aarch64-virt/devices/*.json")):
            self.assertNotIn("usb", json.loads(f.read_text(encoding="utf-8")), f.name)


if __name__ == "__main__":
    unittest.main(verbosity=2)
