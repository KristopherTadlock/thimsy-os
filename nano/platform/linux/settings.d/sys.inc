// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// SEAM-SYS's settings (CU-SEAM-SYS): rows of Settings.cpp's fragment table (README.md). Each is kept in
// a key a Linux component acts on; the seams in nano/platform/seams/ (Radios.h, Clock.h, PerfMode.h)
// carry the actions.

// Network & Internet > Airplane Mode, and the Quick Menu's toggle (S-2/airplane, N-4/airplane):
// Android's global airplane_mode_on. Linux keeps it in persist.thimsy.airplane, which NET-WIFI's
// D30net will read at boot (TODO.md, SEAM-SYS); today the Wi-Fi switch, which the seam sets to 0, is
// what keeps Wi-Fi off after a reboot. Turning it on or off is nanoseam::radios::setAirplaneMode
// (Radios.cpp), which remembers the radios and turns them off and back. Shown where Cap::AirplaneMode (NANO_WITH_AIRPLANE,
// and a radio to turn off).
THIMSY_SETTING_IF(AirplaneMode, Global, "airplane_mode_on", "persist.thimsy.airplane", AsIs)

// System > Date & Time > Automatic Date & Time (S-2/datetime): Android's global auto_time. Linux
// keeps it in persist.thimsy.time.ntp (unset reads the row's default, on), which D40time reads at
// boot and SESSION-SYS's Clock module watches to start or stop it. Set Manually and Set via Internet
// write the same key (Clock.cpp).
THIMSY_SETTING(Global, "auto_time", "persist.thimsy.time.ntp", AsIs)

// Settings > Thimsy > Performance Mode (S-4): the user's mode, stock, max or powersave. Nano's own
// writers set the key directly (the Quick Menu, the Control Center); the session's Perf module
// remembers what it applied. Shown where Cap::CpuProfiles (the family hook offers perf-max).
THIMSY_SETTING_IF(CpuProfiles, Prop, "persist.gammaos.performance_mode", "", AsIs)

// Battery > Battery Saver (S-2/batterysaver): Android's global low_power. Linux keeps it in
// persist.thimsy.power.saver; while it is 1, SESSION-SYS's Perf module applies the powersave profile
// whatever the mode, and turns it off when a charger comes online. Hidden on Linux since W40-C9 (the
// owner's settings split: Performance Mode is Linux's power control), by Cap::BatterySaver, which
// Linux never has; the alias and the session's handling stay for a family that turns it back on.
THIMSY_SETTING_IF(BatterySaver, Global, "low_power", "persist.thimsy.power.saver", AsIs)
