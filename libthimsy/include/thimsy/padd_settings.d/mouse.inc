// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// PADD-MOUSE's padd keys (docs/linux/DECISIONS.md CU-PADD-MOUSE-1 to 6; thimsy-padd's core/MouseMode.h).
// Nano's Mouse Mode rows (Quick Menu > Gamepad Settings > Touch & Mouse > Mouse Mode), nano-144's keys:
// settings, so Nano's Linux Settings supports them and the rows show.
THIMSY_PADD_KEY(kMouseStickSpeedKey, "persist.gammaos.gamepad.mouse_stick_speed")
THIMSY_PADD_KEY(kMouseDpadSpeedKey, "persist.gammaos.gamepad.mouse_dpad_speed")
THIMSY_PADD_KEY(kMouseBoostKey, "persist.gammaos.gamepad.mouse_boost")
THIMSY_PADD_KEY(kMouseScrollSpeedKey, "persist.gammaos.gamepad.mouse_scroll_speed")
THIMSY_PADD_SETTING(kMouseStickSpeedKey)
THIMSY_PADD_SETTING(kMouseDpadSpeedKey)
THIMSY_PADD_SETTING(kMouseBoostKey)
THIMSY_PADD_SETTING(kMouseScrollSpeedKey)
// The switch: Nano's Control Center Mouse tile and the combo (Select + R1 held 2 s) flip it; padd
// writes "0" when it starts with it on and when Controller Bindings goes off. Not a setting (no
// Settings row writes it), but padd hears it change.
THIMSY_PADD_KEY(kMouseActiveKey, "sys.gammaos.gamepad.mouse_active")
THIMSY_PADD_WATCH(kMouseActiveKey)
// What the user is to hear of it over a game or app: "on" or "off", for which the session shows Nano's
// notice, and empty when a change needs no word. A key of its own: a session request without a number
// replaces the ones that wait, and Nano writes one as its menu closes, which is when this is said.
THIMSY_PADD_KEY(kMouseSaidKey, "sys.thimsy.padd.mouse_mode")
