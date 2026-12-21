// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// PADD-ROUTER (docs/linux/DECISIONS.md CU-PADD-ROUTER): the hotkey router, intercept as a lease held
// by tap connections, keyboards grabbed while the menu is shown. No include guard: padd_protocol.h
// reads this file three times (padd_settings.d/README.md). No Settings row is added here: the router
// follows the hotkey settings chords.inc and the base list already name.

// The running emulator definition's id (the session's Launch module writes it before the stage
// starts). The router picks the hotkey profile whose id it is (overlay.md 5.2), so a new value is a
// new app: held keys are let go and waiting key sequences are dropped.
THIMSY_PADD_KEY(kGameDefinitionKey, "sys.thimsy.game.definition")
THIMSY_PADD_WATCH(kGameDefinitionKey)

// "sleeping" just before the device sleeps, "awake" after (the session's). Asleep, a held key is let
// go and the rest of a key sequence waits, as on Android when the screen goes off.
THIMSY_PADD_KEY(kPowerStateKey, "sys.thimsy.power.state")
THIMSY_PADD_WATCH(kPowerStateKey)

// "1" in safe mode (REG-SESSION): the router reads only the image's hotkey profiles, not the user's.
// Read when a launch starts, never watched.
THIMSY_PADD_KEY(kSafeModeKey, "sys.thimsy.safe_mode")

// The requests a tap client sends on its own connection, one per packet, in ASCII (overlay.md 4.2,
// section 8 guard 3). These are not store keys: the macro only names the words both sides send.
//   "intercept on"   this connection holds an intercept lease (intercept stays on while any does)
//   "intercept off"  it gives its lease back; the last lease given back turns intercept off
//   "key <code>"     a key on Thimsy Keys for the game: press, 100 ms, release (overlay.md 5.5)
//   "action <name>"  the running game's profile action <name>; only "menu" is accepted (the Quick
//                    Menu's "<Emulator> Menu" row, parity item 21, overlay.md 5.5). It runs once
//                    intercept is off and the game has had kThawNs to thaw, so Nano sends it right
//                    after its "intercept off" on the same connection
// A connection that closes gives its lease back at once (its requests sent before are still read).
THIMSY_PADD_KEY(kTapLeaseOn, "intercept on")
THIMSY_PADD_KEY(kTapLeaseOff, "intercept off")
THIMSY_PADD_KEY(kTapKeyRequest, "key ")
THIMSY_PADD_KEY(kTapActionRequest, "action ")
