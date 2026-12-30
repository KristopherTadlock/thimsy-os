# SPDX-License-Identifier: MIT
"""The drivers a plugged-in USB Wi-Fi stick may load (thimsy-session's core/usb_wifi.rs) against the
catalog's usb-adapters pack, whose firmware they need (docs/linux/DEVICE-CATALOG.md 4.8): each driver
has its firmware in the pack or needs none, and each Wi-Fi driver of the pack can be loaded. The third
group, Realtek's Wi-Fi 6 and 7 sticks (rtw89, CU-DRIVERS-3), is not in the pack: their firmware is in the
RK3566 image's own list. That each driver is built is test_kernel_drivers.py's.

    py -3.12 -I -m unittest discover -s linux/tests -t linux -p test_usb_wifi.py
"""
from __future__ import annotations

import json
import re
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parents[1]
SOURCE = LINUX.parent / "rust/crates/thimsy-session/src/core/usb_wifi.rs"
# The chip's program is in the chip: the kernel's drivers name no firmware.
NO_FIRMWARE = {"rtl8187", "rt2500usb"}


def image_firmware() -> str:
    """The RK3566 image's list, as text."""
    return (LINUX / "generated/rk3566/firmware.json").read_text(encoding="utf-8")


def drivers() -> list:
    text = SOURCE.read_text(encoding="utf-8")
    m = re.search(r"const DRIVERS: [^=]*= \[(.*?)\];", text, re.S)
    assert m, "no driver list in %s" % SOURCE
    return re.findall(r'"([^"]+)"', m.group(1))


def pack_modules() -> set:
    doc = json.loads((LINUX / "catalog/components.json").read_text(encoding="utf-8"))
    out = set()
    for name in doc["packs"]["usb-adapters"]["components"]:
        c = doc["components"][name]
        if c["purpose"] == "wifi":
            out.update(c["modules"])
    return out


def pack_module(driver: str) -> str:
    """The module the catalog names: rtw88's firmware is its chip module's (rtw88_8821c), and the
    USB driver a stick's id belongs to is the chip's name with a u (rtw88_8821cu)."""
    return driver[:-1] if driver.startswith("rtw88_") else driver


class UsbWifiDrivers(unittest.TestCase):
    def test_each_driver_has_its_firmware_in_the_pack_or_needs_none(self) -> None:
        names = drivers()
        self.assertEqual(len(names), len(set(names)))
        self.assertEqual({pack_module(d) for d in names if d not in NO_FIRMWARE and not d.startswith("rtw89_")},
                         pack_modules())
        self.assertLessEqual(NO_FIRMWARE, set(names))

    def test_each_wifi_6_driver_has_its_firmware_in_the_image(self) -> None:
        listed, image = [d for d in drivers() if d.startswith("rtw89_")], image_firmware()
        self.assertTrue(listed)
        for d in listed:
            chip = re.fullmatch(r"rtw89_(\d+[a-z])u", d)
            self.assertTrue(chip, d)
            self.assertIn('"rtw89/rtw%s_fw' % chip.group(1), image)


if __name__ == "__main__":
    unittest.main()
