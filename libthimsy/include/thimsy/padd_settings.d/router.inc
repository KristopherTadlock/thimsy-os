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

// Keep Running in Background (parity item 19): the running launch's package (the session's, from
// launch.json), "1" while this image keeps apps behind the home (the session's: the keep-running
// marker and MemTotal above the low-memory cutoff, as Cap::KeepRunning), and Keep Running's list
// (Nano's, base and continuations: nano/NanoKeepRule.h). Back held 3 s skips the quit for a kept
// package, never for RetroArch (Android's nanoBackHoldKeeps). Read at the hold.
// It is also the app whose row in players.txt says how many players may play and which players' devices
// stand from the start (player slots, OA-85), so a new value is heard: the session writes it before the
// stage starts.
THIMSY_PADD_KEY(kGamePackageKey, "sys.thimsy.game.package")
THIMSY_PADD_WATCH(kGamePackageKey)
THIMSY_PADD_KEY(kKeepRunningKey, "sys.thimsy.keep_running")
THIMSY_PADD_KEY(kKeepRunningPkgsKey, "persist.gammaos.nano.background_pkgs")

// "sleeping" just before the device sleeps, "awake" after (the session's). Asleep, a held key is let
// go and the rest of a key sequence waits, as on Android when the screen goes off.
THIMSY_PADD_KEY(kPowerStateKey, "sys.thimsy.power.state")
THIMSY_PADD_WATCH(kPowerStateKey)
// "1" while thimsy-stage closes the game (its core/StageCore.h). Read when a quit
// runs or its "then" is due, and by Nano's menu, which does not hold such a game (GamePause.h).
THIMSY_PADD_KEY(kGameClosingKey, "sys.thimsy.game.closing")
// "1" once a wake has lit the screen and let the game run, "0" again just before "sleeping" (the
// session's). "awake" comes only after the radios, Wi-Fi and the shares are started again, and the user
// plays before that. A wake that stays dark (PlugWake) leaves it "0".
THIMSY_PADD_KEY(kGameWokenKey, "sys.thimsy.game.woken")
THIMSY_PADD_WATCH(kGameWokenKey)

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

// "1" while the launch in front is a browser (CU-BROWSER: the session's Launch module, from the
// definition's "browser": true, never launch.json's word alone). padd's BrowserMode drives it.
THIMSY_PADD_KEY(kGameBrowserKey, "sys.thimsy.game.browser")
THIMSY_PADD_WATCH(kGameBrowserKey)
// The browser controls' hint on a device that lacks a stick (nano/NanoBrowserPad.h names the same; CU-BROWSER-PADS-6):
// padd's word to the session that it is due, with the layout, and "1" once it was given, for good.
THIMSY_PADD_KEY(kBrowserHintSaidKey, "sys.gammaos.gamepad.browser_layout_said")
THIMSY_PADD_KEY(kBrowserHintShownKey, "persist.gammaos.gamepad.browser_layout_hint")
THIMSY_PADD_KEY(kTapActionRequest, "action ")

// The kind of the launch in front (the session's Launch module, from its definition; written before the pids).
// "retroarch" names the face buttons as RetroPad does; every other kind as an Xbox pad does, and gets the RG
// ARC's own A, B, X and Y by their print (docs/linux/DECISIONS.md CU-ARCD-LABELS-1).
THIMSY_PADD_KEY(kGameKindKey, "sys.thimsy.game.kind")
THIMSY_PADD_WATCH(kGameKindKey)
