# SPDX-License-Identifier: MIT
"""The drivers a plugged-in USB Wi-Fi stick may load (thimsy-session's core/UsbWifi.cpp) against the
catalog's usb-adapters pack, whose firmware they need (docs/linux/DEVICE-CATALOG.md 4.8): each driver
has its firmware in the pack or needs none, and each Wi-Fi driver of the pack can be loaded.

    py -3.12 -I -m unittest discover -s linux/tests -t linux -p test_usb_wifi.py
"""
from __future__ import annotations

import json
import re
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parents[1]
SOURCE = LINUX / "src/thimsy-session/src/core/UsbWifi.cpp"
# The chip's program is in the chip: the kernel's drivers name no firmware.
NO_FIRMWARE = {"rtl8187", "rt2500usb"}


def drivers() -> list:
    text = SOURCE.read_text(encoding="utf-8")
    m = re.search(r"kDrivers = \{(.*?)\};", text, re.S)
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
        self.assertEqual({pack_module(d) for d in names if d not in NO_FIRMWARE}, pack_modules())
        self.assertLessEqual(NO_FIRMWARE, set(names))


if __name__ == "__main__":
    unittest.main()
