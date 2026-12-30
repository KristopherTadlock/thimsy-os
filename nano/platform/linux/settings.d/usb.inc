// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// Developer Options' USB Debugging and Wireless Debugging (parity-14; FEATURE-GAPS S-21):
// Android's global adb_enabled and adb_wifi_enabled, kept as the properties thimsy-session's
// Debug and Usb modules read. On Linux both are SSH (over the gadget's CDC NCM link, and over
// Wi-Fi), off by default and refused until the user sets their own password or a key; in a dev
// image Wireless Debugging is on by default (W7-SSH-4), and Settings.cpp's read says so.
// USB Debugging hides where the port cannot be a USB device (Cap::UsbDebugging needs
// sys.thimsy.usb.supported); Wireless Debugging hides with no Wi-Fi (the ARC-S), as the Wi-Fi
// rows do (Cap::Wifi).
THIMSY_SETTING_IF(UsbDebugging, Global, "adb_enabled", "persist.thimsy.usb.debug", AsIs)
THIMSY_SETTING_IF(WirelessDebugging, Global, "adb_wifi_enabled", "persist.thimsy.ssh.enabled", AsIs)
// Debugging Password shows whether root has a password of the user's own, which the session publishes;
// a new one goes through platform/seams/Debug.h, never through a setting (CU-DEBUG-PASSWORD-1).
THIMSY_SETTING_IF(DebugPassword, PropReadOnly, "sys.thimsy.ssh.password", "", AsIs)
