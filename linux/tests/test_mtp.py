# SPDX-License-Identifier: MIT
"""USB file transfer (MTP), stages M1 and M2 of mtp_plan.md (DECISIONS.md CU-W40-D8-1): the
kernel options the gadget and uMTP-Responder need, pinned for RK3566 and stated by its linux.d;
Buildroot's umtprd in every tier's root (features/mtp.fragment), never in a hardware pack, which
gives a card only modules and firmware; device.json's usb block and the ARCs' entries.

Standard library only; nothing is built."""

import json
import re
import sys
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(LINUX / "tools" / "thimsy-import"))
sys.path.insert(0, str(LINUX / "tools"))

import defconfig  # noqa: E402
from thimsy_import import devicejson, kconfig  # noqa: E402

CRITICAL = LINUX / "tools" / "thimsy-import" / "kernel-critical.conf"
MTP_CONF = LINUX / "tools" / "thimsy-import" / "kernel-critical.d" / "mtp.conf"
RK3566_D = LINUX / "board" / "rk3566" / "linux.d"
MTP_FEATURE = "configs/fragments/features/mtp.fragment"
EROFS_PART = LINUX / "board" / "common" / "post-image.d" / "10-erofs.sh"
# What a fragment only hardware packs take may select besides the kernel and U-Boot (BR2_LINUX_*,
# BR2_TARGET_*): tools of the build machine, boot firmware U-Boot's build takes, and firmware
# files, which land in usr/lib/firmware. A package of kernel modules or firmware files joins this
# list; a program does not (it belongs in a features fragment, in the tier's root).
# wireless-regdb: data only, regulatory.db built into RK3566's kernel (linux-extra-firmware.mk).
# thimsy-firmware: firmware files only, the family's firmware.json list (DECISIONS.md BUILD-14).
HW_PACKAGES = ("BR2_PACKAGE_HOST_", "BR2_PACKAGE_ROCKCHIP_RKBIN", "BR2_PACKAGE_LINUX_FIRMWARE",
               "BR2_PACKAGE_WIRELESS_REGDB", "BR2_PACKAGE_THIMSY_FIRMWARE")

# mtp_plan.md section 3.2's ten options, all built in.
GADGET = ("CONFIG_POSIX_MQUEUE", "CONFIG_USB_GADGET", "CONFIG_USB_DWC3", "CONFIG_USB_DWC3_DUAL_ROLE",
          "CONFIG_PHY_ROCKCHIP_INNO_USB2", "CONFIG_EXTCON", "CONFIG_CONFIGFS_FS", "CONFIG_USB_CONFIGFS",
          "CONFIG_USB_CONFIGFS_F_FS", "CONFIG_USB_F_FS")
# Nano's transfer watch (W40-D8e, CU-W40-D8-5; review fix for #50): /proc/<pid>/task/<tid>/io is
# there only with TASK_IO_ACCOUNTING, which depends on TASK_XACCT (it counts rchar and wchar),
# which depends on TASKSTATS (the kernel's init/Kconfig).
IO_COUNTS = ("CONFIG_TASKSTATS", "CONFIG_TASK_XACCT", "CONFIG_TASK_IO_ACCOUNTING")
# USB Debugging's CDC NCM function beside MTP (parity-14; board/rk3566/linux.d/usb-debug.fragment).
NCM = ("CONFIG_USB_CONFIGFS_NCM", "CONFIG_USB_F_NCM")
OPTIONS = GADGET + IO_COUNTS + NCM


class TestKernel(unittest.TestCase):
    def test_the_options_are_pinned_for_rk3566(self) -> None:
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

    def test_the_transfer_watch_reads_the_io_file_the_options_give(self) -> None:
        # The reader the three options are for: Nano's mtpThreads, on the session's umtprd.
        src = (LINUX.parent / "nano" / "NanoMenuMtp.cpp").read_text(encoding="utf-8")
        self.assertIn('"/proc/%d/task/%s/io"', src)
        for field in ('"rchar: "', '"wchar: "'):
            self.assertIn(field, src)
        pinned = kconfig.read_critical(MTP_CONF, "RK3566")
        for opt in IO_COUNTS:
            self.assertEqual(pinned[opt][0], "y", opt)


class TestPackage(unittest.TestCase):
    """Review B2: umtprd was selected in hw-rk3566.fragment, so the hardware pack's tree built
    /usr/sbin/umtprd and no card got it: 10-erofs.sh takes a card's programs from the tier's root
    and only modules and firmware from the pack."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.tree = defconfig.Tree(LINUX)
        cls.tiers = [t for t in cls.tree.targets.values() if t.kind == "tier"]
        cls.packs = [t for t in cls.tree.targets.values() if t.kind == "hw"]

    def selected(self, name: str) -> bool:
        m = self.tree.build_merge(name)
        self.assertEqual(m.errors, [])
        s = m.settings.get("BR2_PACKAGE_UMTPRD")
        return s is not None and s.value == "y"

    def test_umtprd_is_in_every_tiers_root(self) -> None:
        self.assertTrue(self.tiers)
        for t in self.tiers:
            with self.subTest(tier=t.name):
                self.assertIn(MTP_FEATURE, self.tree.features_for(t.name))
                self.assertTrue(self.selected(t.name))

    def test_the_rk3566_cards_tier_has_it(self) -> None:
        # The ARCs describe a device port; their cards' root is the tier the pack is built against.
        tier = self.tree.targets["thimsy_rk3566_hw"].sdk_from
        self.assertEqual(self.tree.targets[tier].kind, "tier")
        self.assertTrue(self.selected(tier))

    def test_no_hardware_pack_selects_it(self) -> None:
        self.assertTrue(self.packs)
        for t in self.packs:
            with self.subTest(pack=t.name):
                self.assertFalse(self.selected(t.name))
                self.assertNotIn("UMTPRD", (LINUX / "configs" / (t.name + "_defconfig")).read_text(encoding="utf-8"))

    def test_a_hardware_pack_gives_a_card_only_modules_and_firmware(self) -> None:
        # The loop that copies the pack's tree into a card's root. If it grows, the rule below
        # (and features/mtp.fragment's comment) may be loosened with it.
        mo = re.search(r"^\tfor d in ([^;]+); do\n(?:.*\n){0,8}?\t\tcard_say \"hardware pack: ",
                       EROFS_PART.read_text(encoding="utf-8"), re.M)
        self.assertIsNotNone(mo)
        self.assertEqual(sorted(mo.group(1).split()),
                         ["lib/firmware", "lib/modules", "usr/lib/firmware", "usr/lib/modules"])

    def test_hardware_only_fragments_select_no_program(self) -> None:
        tier_refs = {r for t in self.tiers for r in t.fragments}
        seen = 0
        for t in self.packs:
            for ref in t.fragments:
                if ref in tier_refs or not self.tree.fragment_path(ref).is_file():
                    continue   # shared with the tiers (common), or a pending path
                for s in self.tree.parse(ref):
                    if not s.symbol.startswith("BR2_PACKAGE_") or s.value is None:
                        continue
                    seen += 1
                    with self.subTest(fragment=ref, symbol=s.symbol):
                        self.assertTrue(s.symbol.startswith(HW_PACKAGES),
                                        "%s: a hardware pack's programs reach no card" % s.where())
        self.assertTrue(seen)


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
