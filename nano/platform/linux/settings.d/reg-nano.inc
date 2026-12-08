// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// REG-NANO's settings (CU-REG-NANO): rows of Settings.cpp's fragment table (README.md).

// Gamepad Settings > Buttons > Neo Geo Layout (S-1/neogeo, W37-arcade-5): Nano's own preference,
// read by NanoArcadeRemap.h when it writes the per-game remap files at each launch.
THIMSY_SETTING(Prop, "persist.gammaos.nano.neogeo_layout", "", AsIs)

// QS Blacklist (S-16/qsblacklist): the Quick Menu hides a row whose tile is listed
// (NanoMenuPS3Menu.cpp's qsTileHidden reads the key and its chunks _0 to _4). Nano is the only reader
// on Linux.
THIMSY_SETTING(Prop, "persist.gammaos.qs.blacklist", "", AsIs)
THIMSY_SETTING(Prop, "persist.gammaos.qs.blacklist_0", "", AsIs)
THIMSY_SETTING(Prop, "persist.gammaos.qs.blacklist_1", "", AsIs)
THIMSY_SETTING(Prop, "persist.gammaos.qs.blacklist_2", "", AsIs)
THIMSY_SETTING(Prop, "persist.gammaos.qs.blacklist_3", "", AsIs)
THIMSY_SETTING(Prop, "persist.gammaos.qs.blacklist_4", "", AsIs)

// System > Date & Time > Use 24-Hour Format (S-2/datetime): Android's system time_12_24 ("12" or
// "24") over Nano's persist.gammaos.nano.clock12 ("1" is 12-hour), which every clock Nano draws
// reads (NanoMenuSystem.cpp).
THIMSY_SETTING(System, "time_12_24", "persist.gammaos.nano.clock12", Clock12)

// About Device (S-16/about): Build Number is the image's version and commit (20-build-props.sh
// writes ro.thimsy.build.version and ro.thimsy.build.commit), Kernel Version the running kernel's
// release (ro.thimsy.kernel, which thimsy-prop boot writes: REG-BUILD). Both read-only.
THIMSY_SETTING(PropReadOnly, "ro.build.display.id", "ro.thimsy.build.version", BuildNumber)
THIMSY_SETTING(PropReadOnly, "ro.gammaos.kernel.version", "ro.thimsy.kernel", AsIs)
