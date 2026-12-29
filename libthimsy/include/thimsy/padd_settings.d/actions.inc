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
// request "pad-shell", in one of a few keys that start so (padShellKey below). Not a setting.
THIMSY_PADD_KEY(kPadShellKey, "sys.thimsy.padd.shell")

// Dock wake (CU-W40-D7-4, nano-144's DockWake): "1" while the session's Doze module holds a docked
// doze (docked to a TV on outside power and asleep: the screen off, no suspend), so a controller's
// button can wake it; "0" or unset otherwise (linux/docs/session.md, the shared runtime keys). padd
// arms its dock wake on it while a game is in front, and at the home too unless Nano is in its
// own sleep loop, which reads the buttons itself (platform/seams/Dock.h; kNanoScreenOffKey
// below). Not a setting.
THIMSY_PADD_KEY(kDockIdleKey, "sys.thimsy.dock.idle")
THIMSY_PADD_WATCH(kDockIdleKey)
// Nano's own screen-off: "1" while its home sleep loop (enterDrmSleep) holds the screen off, set
// before it asks the session to sleep and cleared when it wakes, or by the session once that Nano is
// gone (a Nano that dies there clears nothing; CU-GROUP-W40-1). A session sleep at the home
// (the Power key) leaves it "0": Nano is awake behind the blanked screen and no loop of its
// reads a pad button as a wake, so padd's dock wake arms there instead. Not a setting.
THIMSY_PADD_KEY(kNanoScreenOffKey, "sys.gammaos.nano.screenoff")
THIMSY_PADD_WATCH(kNanoScreenOffKey)
// The session's request that ends a doze with the screen on (its Doze module): padd's dock wake
// asks it, and so does Nano's sys.gammaos.nano.dowake (controlkeys.d/dock-wake.inc).
THIMSY_PADD_KEY(kDockWakeVerb, "wake")
