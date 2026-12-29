// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// SESSION-SYS's settings (CU-SESSION-SYS): rows of Settings.cpp's fragment table (README.md). Each
// is acted on by a thimsy-session module (linux/docs/session.md, "System modules"), which watches
// the key; Nano keeps them under Android's names, as the rows name them. Performance Mode, Battery
// Saver and Set via Internet are SEAM-SYS's rows (sys.inc).

// Quick Menu > Device > Fan Speed and the Toolbox's Fan Speed (S-5): auto, cool, max or off. The
// session's Fan module drives device.json's fan block; shown only on a device with one (Cap::Fan,
// ro.thimsy.device.fan).
THIMSY_SETTING_IF(Fan, Prop, "persist.gammaos.fan_mode", "", AsIs)

// Toolbox > Virtual Memory (S-14, CU-MEMORY): "auto" or 0 for off; a size in MB, from before, is
// "auto". The session's Swap module follows it. Compressed memory does not depend on it. Shown where
// the image has the swap file (Cap::Swap, the marker /usr/share/thimsy/features/swap).
THIMSY_SETTING_IF(Swap, Prop, "persist.gammaos.swap.size_mb", "", AsIs)

// Safe mode (S-26b): "1" for the boot the Quick Menu's Safe Mode started (the session's SafeMode
// module writes it; reboot:safe asks for it). Read-only: only the session sets it, for one boot.
THIMSY_SETTING_IF(RebootSafeMode, PropReadOnly, "sys.thimsy.safe_mode", "", AsIs)
