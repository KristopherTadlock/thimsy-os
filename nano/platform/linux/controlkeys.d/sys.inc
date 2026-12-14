// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// SEAM-SYS's control keys (CU-SEAM-SYS): rows of ControlKeys.cpp's table (README.md). Each is also a
// row of tools/nano-tree/control-keys.d/sys.json.

// The fixed-performance mode while the in-game overlay is shown (S-4b): Android's init turns the key
// into IPower's FIXED_PERFORMANCE. The family hook's fixedperf-on and fixedperf-off write sysfs as
// root, so they are the session's (SESSION-SYS's Perf module: perf:fixed-off also puts the stored
// mode back), not a hook Nano runs. These replace kControlRows' two Hook rows.
{"sys.gammaos.nano.fixedperf", "1", Action::Session, "perf:fixed-on", ""},
{"sys.gammaos.nano.fixedperf", "0", Action::Session, "perf:fixed-off", ""},

// The user's performance mode (S-4, S-4a): on Android the vendor's governor trigger applies each
// write of the key (the Quick Menu's Performance Mode and the Control Center's tile only write it).
// On Linux the same writes are the session's perf:<mode>. Any other value is only kept, as the vendor
// trigger ignores it (nanoApplyPerfClock reads it as stock).
{"persist.gammaos.performance_mode", "stock", Action::Session, "perf:stock", ""},
{"persist.gammaos.performance_mode", "max", Action::Session, "perf:max", ""},
{"persist.gammaos.performance_mode", "powersave", Action::Session, "perf:powersave", ""},

// The legacy power screen's Safe Mode (NanoMenuInput.cpp) writes nano_action=safemode itself, where
// the Quick Menu's goes through Power.cpp; both are the session's one-boot safe mode (SESSION-SYS's
// SafeMode module, CU-W40-C8-4). Recovery and Android stay refused.
{"service.bootanim.nano_action", "safemode", Action::Session, "reboot:safe", ""},
