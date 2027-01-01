# SPDX-License-Identifier: MIT
"""Which drivers the RK3566 kernel has and leaves out (docs/linux/DECISIONS.md CU-DRIVERS-1 to 5), read from
the imported config with the fragments of board/rk3566/linux.d over it. A fragment added later that turns one
back on, or one that is still needed off, fails here by name.

    py -3.12 -I -m unittest discover -s linux/tests -t linux -p test_kernel_drivers.py
"""
from __future__ import annotations

import json
import re
import sys
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(LINUX / "tools" / "thimsy-import"))

from thimsy_import import kconfig  # noqa: E402

SOURCE = LINUX / "src/thimsy-session/src/core/UsbWifi.cpp"

# The option that builds each driver a USB Wi-Fi stick may load (core/UsbWifi.cpp), and the firmware it asks
# for by name in the kernel's source: a prefix of the paths in the image's own list. "" needs none.
WIFI = {
    "ar5523": ("AR5523", "ar5523.bin"),
    "ath9k_htc": ("ATH9K_HTC", "ath9k_htc/htc_9271-"),
    "carl9170": ("CARL9170", "carl9170-1.fw"),
    "brcmfmac": ("BRCMFMAC", "brcm/brcmfmac43569"),
    "mt7601u": ("MT7601U", "mediatek/mt7601u.bin|mt7601u.bin"),
    "mt76x0u": ("MT76x0U", "mediatek/mt7610u.bin"),
    "mt76x2u": ("MT76x2U", "mediatek/mt7662u.bin|mt7662.bin"),
    "rt2500usb": ("RT2500USB", ""),
    "rt2800usb": ("RT2800USB", "rt2870.bin"),
    "rt73usb": ("RT73USB", "rt73.bin"),
    "rtl8187": ("RTL8187", ""),
    "rtl8192cu": ("RTL8192CU", "rtlwifi/rtl8192cufw"),
    "rtl8192du": ("RTL8192DU", "rtlwifi/rtl8192dufw"),
    "rtl8xxxu": ("RTL8XXXU", "rtlwifi/rtl8188eufw"),
    "rtw88_8723du": ("RTW88_8723DU", "rtw88/rtw8723d_fw"),
    "rtw88_8812au": ("RTW88_8812AU", "rtw88/rtw8812a_fw"),
    "rtw88_8814au": ("RTW88_8814AU", "rtw88/rtw8814a_fw"),
    "rtw88_8821au": ("RTW88_8821AU", "rtw88/rtw8821a_fw"),
    "rtw88_8821cu": ("RTW88_8821CU", "rtw88/rtw8821c_fw"),
    "rtw88_8822bu": ("RTW88_8822BU", "rtw88/rtw8822b_fw"),
    "rtw88_8822cu": ("RTW88_8822CU", "rtw88/rtw8822c_fw"),
    "rtw89_8851bu": ("RTW89_8851BU", "rtw89/rtw8851b_fw"),
    "rtw89_8852au": ("RTW89_8852AU", "rtw89/rtw8852a_fw"),
    "rtw89_8852bu": ("RTW89_8852BU", "rtw89/rtw8852b_fw"),
    "rtw89_8852cu": ("RTW89_8852CU", "rtw89/rtw8852c_fw"),
    "rtw89_8922au": ("RTW89_8922AU", "rtw89/rtw8922a_fw"),
}

# What went, by the owner's words or because no RK3566 handheld has the chip.
GONE = {
    "USB serial adapters": ["USB_SERIAL", "USB_ACM"],
    "mobile modems": ["USB_NET_QMI_WWAN", "USB_NET_CDC_MBIM", "USB_WDM", "WWAN", "USB_SERIAL_OPTION",
                      "USB_SERIAL_SIERRAWIRELESS"],
    "server networking": ["NETFILTER", "BRIDGE", "VLAN_8021Q", "VETH", "MACVLAN", "OPENVSWITCH", "MPLS", "NFSD",
                          "IP_MROUTE", "NET_SCH_HTB"],
    "chips": ["MTD", "SPI_ROCKCHIP_SFC", "CHARGER_BQ24735", "CHARGER_GPIO", "SENSORS_ISL29018", "SENSORS_TSL2563",
              "TSL2583", "SND_SOC_RK3288_HDMI_ANALOG", "SND_SOC_ES8316", "SND_SOC_ES8328_I2C", "SND_SOC_ES8328_SPI",
              "SND_SOC_MAX98090", "SND_SOC_TS3A227E", "SND_SOC_SPDIF"],
    "file systems": ["XFS_FS", "NTFS3_FS"],
    "Wi-Fi without firmware": ["ATH9K", "ATH6KL", "ATH10K", "WCN36XX", "WLAN_VENDOR_ATMEL", "WLAN_VENDOR_ZYDAS"],
}
# An option another one opens is absent from the .config once that is off, and in the imported one before.
OPENED_BY = {"USB_SERIAL_OPTION": "USB_SERIAL", "USB_SERIAL_SIERRAWIRELESS": "USB_SERIAL"}

KEPT = {
    "a phone's tethering": ["USB_USBNET", "USB_NET_RNDIS_HOST", "USB_NET_CDCETHER", "USB_NET_CDC_NCM"],
    "USB network adapters": ["USB_RTL8152", "USB_NET_AX8817X", "USB_NET_AX88179_178A"],
    "USB sound": ["SND_USB_AUDIO"],
    "keyboards, mice, controllers": ["USB_HID", "HID_GENERIC", "JOYSTICK_XPAD", "HID_PLAYSTATION", "HID_NINTENDO"],
    "HDMI sound": ["DRM_DW_HDMI_I2S_AUDIO", "SND_SOC_HDMI_CODEC"],
    "the family's sound and power chips": ["SND_SOC_RK817", "CHARGER_RK817", "BATTERY_CW2015", "REGULATOR_FAN53555"],
    "a VPN's own end": ["TUN", "WIREGUARD"],
    "network shares": ["NFS_FS", "CIFS"],
    "drives": ["EXFAT_FS", "VFAT_FS", "EXT4_FS", "NTFS_FS", "USB_STORAGE", "BLK_DEV_SD"],
}

# What is a module so that the kernel is smaller (CU-BOOT-1S-KERNEL-SIZE), and the modules of the late-modules
# list that load each. A module another listed one depends on comes with it.
LATE = LINUX / "board/rk3566/common/rootfs-overlay/usr/share/thimsy/family/rk3566/late-modules"
LATE_MODULES = {
    "NFS_FS": ["nfs"], "NFS_V3": ["nfsv3"], "NFS_V4": ["nfsv4", "nfs_layout_nfsv41_files", "nfs_layout_flexfiles"],
    "CIFS": ["cifs"],
    "AX88796B_PHY": ["ax88796b"], "USB_USBNET": ["usbnet"], "USB_RTL8152": ["r8152"], "USB_RTL8150": ["rtl8150"],
    "USB_NET_AX8817X": ["asix"], "USB_NET_AX88179_178A": ["ax88179_178a"], "USB_NET_CDCETHER": ["cdc_ether"],
    "USB_NET_CDC_NCM": ["cdc_ncm"], "USB_NET_RNDIS_HOST": ["rndis_host"],
    "BLK_DEV_SD": ["sd_mod"], "USB_STORAGE": ["usb-storage"], "USB_UAS": ["uas"],
    "SND_USB_AUDIO": ["snd-usb-audio"], "SND_SEQUENCER": ["snd-seq"], "SND_SEQ_DUMMY": ["snd-seq-dummy"],
    "SND_HRTIMER": ["snd-hrtimer"],
    "JOYSTICK_XPAD": ["xpad"], "BT_HIDP": ["hidp"],
    "CRYPTO_LZO": ["lzo"], "CRYPTO_LZ4": ["lz4"], "CRYPTO_LZ4HC": ["lz4hc"], "CRYPTO_ZSTD": ["zstd"],
    "IKCONFIG": ["configs"], "MAC80211": ["mac80211"],
    "XFRM_USER": ["xfrm_user"], "NET_KEY": ["af_key"], "INET_AH": ["ah4"], "INET_ESP": ["esp4"],
    "INET_IPCOMP": ["ipcomp", "xfrm4_tunnel"],
}
# Modules that come with another listed one: the SCSI core with sd_mod.
OTHER_LOADERS = ("SCSI",)
# The HID drivers whose module is not "hid-" and the option's name in lower case with "-" for "_".
HID_NAMES = {"HID_ACRUX": "hid-axff", "HID_BETOP_FF": "hid-betopff", "HID_DRAGONRISE": "hid-dr",
             "HID_EMS_FF": "hid-emsff", "HID_GREENASIA": "hid-gaff", "HID_PANTHERLORD": "hid-pl",
             "HID_SMARTJOYPLUS": "hid-sjoy", "HID_SENSOR_CUSTOM_SENSOR": "hid-sensor-custom",
             "HID_WACOM": "wacom", "HID_ZEROPLUS": "hid-zpff",
             "HID_THINGM": "hid-led"}   # HID_THINGM is the old name of a driver merged into hid-led

# Out, for no device tree of the family has the hardware (CU-BOOT-1S-KERNEL-SIZE).
UNUSED = ["CLK_RK3576", "CLK_RK3562", "CLK_RV1126B", "DRM_PANEL_ELIDA_KD35T133", "DRM_PANEL_JADARD_JD9365DA_H3",
          "DRM_PANEL_MIPI_DBI", "ARM_SMMU", "ARM_SMMU_V3", "TCG_TPM", "SERIAL_AMBA_PL011", "ARM_SCPI_PROTOCOL",
          "ARM_FFA_TRANSPORT", "PHY_ROCKCHIP_DP", "PHY_ROCKCHIP_EMMC", "PHY_ROCKCHIP_DPHY_RX0",
          "PHY_ROCKCHIP_INNO_CSIDPHY", "PHY_ROCKCHIP_INNO_HDMI", "PHY_ROCKCHIP_PCIE", "PHY_ROCKCHIP_SNPS_PCIE3",
          "PHY_ROCKCHIP_USB", "ROCKCHIP_PHY", "REGULATOR_ACT8865", "REGULATOR_TPS6586X", "MFD_TPS6586X",
          "REGULATOR_GPIO", "REGULATOR_VCTRL", "REGULATOR_VIRTUAL_CONSUMER", "REGULATOR_USERSPACE_CONSUMER",
          "TOUCHSCREEN_ATMEL_MXT", "I2C_HID_OF_GOODIX", "SENSORS_PWM_FAN", "LEDS_IS31FL32XX", "SPI_ROCKCHIP",
          "KEYBOARD_GPIO_POLLED", "GAMEPORT", "SND_SOC_ROCKCHIP_PDM", "SND_SOC_ROCKCHIP_SPDIF"]
UNUSED_CHIPS = ["elida,kd35t133", "panel-mipi-dbi-spi", "arm,smmu-v3", "arm,pl011", "arm,scpi", "arm,ffa",
                "active-semi,act8865", "regulator-gpio", "vctrl-regulator", "atmel,maxtouch", "hid-over-i2c",
                "pwm-fan", "rockchip,rk3568-spi", "rockchip,rk3066-spi", "gpio-keys-polled",
                "rockchip,rk3568-spdif"]

# The compatible strings the removed chips' drivers answer to.
CHIPS = ["everest,es8316", "everest,es8328", "everest,es8388", "maxim,max98090", "maxim,max98091", "ti,ts3a227e",
         "rockchip,rk3288-hdmi-analog", "linux,spdif-dit", "linux,spdif-dir", "ti,bq24735", "gpio-charger",
         "isil,isl29018", "isil,isl29023", "isil,isl29035", "amstaos,tsl2560", "amstaos,tsl2561", "amstaos,tsl2562",
         "amstaos,tsl2563", "amstaos,tsl2580", "amstaos,tsl2581", "amstaos,tsl2583", "jedec,spi-nor", "spi-nand"]


def family_config() -> dict:
    have = {}
    for line in (LINUX / "gpl/generated/rk3566/linux/config").read_text(encoding="utf-8").splitlines():
        m = re.match(r"CONFIG_(\w+)=(.*)$", line)
        if m:
            have[m.group(1)] = m.group(2)
    folder = LINUX / "board/rk3566/linux.d"
    for option, value in dict(kconfig.read_fragments(kconfig.fragment_files(folder))).items():
        have[option[len("CONFIG_"):] if option.startswith("CONFIG_") else option] = value
    return have


class KernelDrivers(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.config = family_config()
        doc = json.loads((LINUX / "generated/rk3566/firmware.json").read_text(encoding="utf-8"))
        cls.firmware = set()

        def walk(node) -> None:
            if isinstance(node, dict):
                if isinstance(node.get("path"), str):
                    cls.firmware.add(node["path"])
                node = list(node.values())
            if isinstance(node, list):
                for child in node:
                    walk(child)

        walk(doc)

    def value(self, option: str) -> str:
        return self.config.get(option, "n")

    def test_what_nobody_uses_is_out(self) -> None:
        for group, options in GONE.items():
            for option in options:
                with self.subTest(group=group, option=option):
                    self.assertEqual(self.value(OPENED_BY.get(option, option)), "n")

    def test_what_is_used_stays(self) -> None:
        for group, options in KEPT.items():
            for option in options:
                with self.subTest(group=group, option=option):
                    self.assertIn(self.value(option), ("y", "m"))

    def late_list(self) -> list:
        lines = LATE.read_text(encoding="utf-8").splitlines()
        return [ln.strip() for ln in lines if ln.strip() and not ln.startswith("#")]

    def test_every_late_module_has_its_loader(self) -> None:
        listed = self.late_list()
        self.assertEqual(len(listed), len(set(listed)))
        small = kconfig.read_fragments([LINUX / "board/rk3566/linux.d/kernel-small.fragment"])
        asked = {o[len("CONFIG_"):] for o, v in small.items() if v == "m"}
        wanted = dict(LATE_MODULES)
        for option in asked | {o for o in self.config if o.startswith("HID_") and self.config[o] == "m"}:
            if option.startswith("HID_"):
                wanted[option] = [HID_NAMES.get(option, option.lower().replace("_", "-"))]
        for option in asked - set(OTHER_LOADERS) - {o for o in asked if o.startswith("USB_STORAGE_")}:
            self.assertIn(option, wanted, "no module named for it")
        for option, modules in wanted.items():
            with self.subTest(option=option):
                self.assertEqual(self.value(option), "m")
                for module in modules:
                    self.assertIn(module, listed)
        for option in asked:
            if option.startswith("USB_STORAGE_"):
                name = "ums-" + option[len("USB_STORAGE_"):].lower().replace("ene_ub6250", "eneub6250")
                self.assertIn(name, listed)

    def test_the_network_file_systems_load_before_the_adapters(self) -> None:
        listed = self.late_list()
        self.assertLess(max(listed.index(m) for m in ("nfs", "nfsv3", "nfsv4", "cifs")), listed.index("usbnet"))
        self.assertLess(listed.index("ax88796b"), listed.index("asix"))

    def test_what_no_tree_has_the_hardware_for_is_out(self) -> None:
        for option in UNUSED:
            with self.subTest(option=option):
                self.assertEqual(self.value(option), "n")
        roots = [LINUX / "gpl/generated/rk3566", LINUX / "gpl/board/rk3566"]
        for path in [p for root in roots for p in root.rglob("*") if p.suffix in (".dts", ".dtsi", ".dtso")]:
            text = path.read_text(encoding="utf-8", errors="replace")
            for chip in UNUSED_CHIPS:
                self.assertNotIn('"%s"' % chip, text, path.name)

    def test_ntfs_is_one_driver_loaded_when_needed(self) -> None:
        # A module: thimsy-session loads it for the first such drive (Session::loadNtfs).
        self.assertEqual((self.value("NTFS_FS"), self.value("NTFS3_FS")), ("m", "n"))

    def test_every_usb_wifi_driver_is_built_and_has_its_firmware(self) -> None:
        m = re.search(r"kDrivers = \{(.*?)\};", SOURCE.read_text(encoding="utf-8"), re.S)
        listed = re.findall(r'"([^"]+)"', re.sub(r"//[^\n]*", "", m.group(1)))
        self.assertEqual(set(listed), set(WIFI))
        for driver, (option, firmware) in WIFI.items():
            with self.subTest(driver=driver):
                self.assertEqual(self.value(option), "m")
                if firmware:
                    wanted = tuple(firmware.split("|"))
                    self.assertTrue([p for p in self.firmware if p.startswith(wanted)], firmware)

    def test_no_handheld_of_the_family_names_a_removed_chip(self) -> None:
        # The trees this repository brings; those of the kernel's own source were read by hand (CU-DRIVERS-2).
        roots = [LINUX / "gpl/generated/rk3566", LINUX / "gpl/board/rk3566"]
        texts = [p for root in roots for p in root.rglob("*") if p.suffix in (".dts", ".dtsi", ".dtso")]
        self.assertTrue(texts)
        for path in texts:
            text = path.read_text(encoding="utf-8", errors="replace")
            for chip in CHIPS:
                self.assertNotIn('"%s"' % chip, text, path.name)


if __name__ == "__main__":
    unittest.main()
