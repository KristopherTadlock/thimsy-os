// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// PADD-CHORDS (docs/linux/DECISIONS.md CU-PADD-CHORDS): the function button given to games, the
// shader chord, the function button's state for the session, the hotkey tap without an overlay and
// padd acting over a game the session started without a stage. No include guard: padd_protocol.h
// reads this file three times (padd_settings.d/README.md).

// Toolbox > "%s Button Opens Quick Menu" (S-9). Off gives the function button to games, as
// PhoneWindowManager does (devkeys::functionToSystem; Linux has no HOME key, so only the switch
// counts). A setting: Nano's Linux Settings supports it, so the row shows.
THIMSY_PADD_KEY(kFunctionToSystemKey, "persist.gammaos.nano.mode_quick_settings")
THIMSY_PADD_SETTING(kFunctionToSystemKey)
THIMSY_PADD_WATCH(kFunctionToSystemKey)

// The global shader's switch, which function + Select (Back + Select on Back-only devices) flips
// (C-9a, global-shaders.md 8). padd writes it, never reads it as a setting: no Settings row is
// added here (the shader rows have their own Cap, CU-REG-NANO).
THIMSY_PADD_KEY(kShaderEnableKey, "persist.gammaos.shader.enable")

// The function button held while padd acts (a game runs or the menu is shown): "1" and "0", written
// on each change only (C-9b). The session turns Volume into brightness while it is "1"
// (SESSION-POWER). Cleared when padd starts and stops.
THIMSY_PADD_KEY(kFnKey, "sys.thimsy.padd.fn")
// The session writes a new value here (any text that differs from the last, such as a count) each
// time it uses a Volume press as brightness. padd then counts the function button as used in a
// chord, so its release opens no Quick Menu and its hold to quit ends (Android's mNanoChordUsed).
THIMSY_PADD_KEY(kFnUsedKey, "sys.thimsy.padd.fn_used")
THIMSY_PADD_WATCH(kFnUsedKey)
// The function button held on its own over a game, for thimsy-rescue's no-summon take-over
// (PLAN D5; DECISIONS.md CU-W40-D13-4): the CLOCK_MONOTONIC ms the hold began (fnHoldValue),
// written when a clean hold starts and "0" when it ends or stops being clean (a chord, the menu
// opening, the hold to quit, the emergency). A hold with no Nano menu over the game, with the
// button given to games, or with another key already held is never published. Cleared when padd
// starts and stops, as kFnKey is.
THIMSY_PADD_KEY(kFnHoldKey, "sys.thimsy.padd.fn_hold")

// The number of the summon kSummonKey and kShowOverlayKey ask for, written before both: the same as
// the value of that summon's record on the tap. The overlay raises on the keys, and its own summon's
// record can come after it has the tap; by the number it is not read as a second press.
THIMSY_PADD_KEY(kSummonSeqKey, "sys.thimsy.padd.summon_seq")

// The running game's process group, the session's own key (Nano's Launcher writes it today). padd
// acts over a game when the stage's pid is set, or, with no stage, when this one is (C-7a).
THIMSY_PADD_KEY(kGamePidKey, "sys.thimsy.game.pid")
THIMSY_PADD_WATCH(kGamePidKey)

// How the menu reaches the screen in this launch (overlay.md 4.2, 4.5): "a" to "d", or "none",
// perhaps followed by a reason. Unset or "none": no Nano menu over this game, so the hotkey tap asks
// for the game's own menu instead of summon 1.
THIMSY_PADD_KEY(kOverlayPathKey, "sys.thimsy.overlay.path")
THIMSY_PADD_WATCH(kOverlayPathKey)

// padd's request for a profile action it cannot run itself: "<seq>:<action>", seq one past the last
// (C-7a: "menu", the game's own menu, when no overlay is there). The hotkey router (PADD-ROUTER) or
// the session (STAGE-2) acts on a new seq.
THIMSY_PADD_KEY(kActionKey, "sys.thimsy.padd.action")

// The two-finger tap over a game (W40-D3d, nano/NanoTwoFingerTap.h's kProp; FEATURE-GAPS Q-18): on,
// padd watches the touchscreen and a two-finger tap over a game opens the Quick Menu. Off by default,
// as nano-144. Not a setting: nano-144 has no row for it (a property set by hand), so neither does
// Linux; padd only hears its change.
THIMSY_PADD_KEY(kTwoFingerTapKey, "persist.gammaos.nano.two_finger_quickmenu")
THIMSY_PADD_WATCH(kTwoFingerTapKey)
