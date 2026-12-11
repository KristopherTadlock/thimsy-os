// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// PADD-ACTIONS (docs/linux/DECISIONS.md CU-W40-D5): what padd writes when a Custom Button Action
// asks for something outside the pad. No include guard: padd_protocol.h reads this file three
// times (padd_settings.d/README.md).

// Launch App (CU-W40-D5-9): "<CLOCK_MONOTONIC ms> <definition id>" (padOpenValue below). The home
// Nano starts that emulator with no game; padd closes a running game first. Not a setting.
THIMSY_PADD_KEY(kPadOpenKey, "sys.thimsy.padd.open")
// Run Shell Command (CU-W40-D5-10): the command, read by the session's PadShell module on its
// request "pad-shell". Not a setting.
THIMSY_PADD_KEY(kPadShellKey, "sys.thimsy.padd.shell")
