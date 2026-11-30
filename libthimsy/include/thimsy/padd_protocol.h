// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The contract between thimsy-padd and Nano on Linux (docs/linux/controls.md, overlay.md): the names
// and numbers both sides use, in one header both compile, so the compiler keeps them in step. padd
// includes it from io/Control.h, core/PadClass.h, core/Mappings.h, core/Players.h and core/Chords.h;
// Nano's platform/linux from InputPolicy.h, Launcher.h and Settings.cpp. Header only, no library.
//
// Android-shared Nano code (nano/NanoAbxy.h) cannot include libthimsy, so it keeps its own copy of
// kPhysPrefix; tools/nano-tree/tests/test_controls_linux.py checks that one.
#pragma once

#include <cstdint>

namespace thimsy {
namespace padd {

// ---- the intercept tap (padd's io/Control.h, Nano's InputPolicy.h) ----

// sys.thimsy.padd.intercept: "1" while Nano's menu is shown over a game; every padd device is then
// silent and its events go to the tap.
inline constexpr const char* kInterceptKey = "sys.thimsy.padd.intercept";
// Set to "1" once Thimsy Gamepad exists, cleared when padd stops.
inline constexpr const char* kReadyKey = "sys.thimsy.padd.ready";
// The tap's SOCK_SEQPACKET socket.
inline constexpr const char* kDefaultTapPath = "/run/thimsy/padd-tap.sock";
// Tap records beyond input events, both above EV_MAX (0x1f): a batch's pad record (code: the
// player number) and a summon (code: 1 Quick Menu, 2 Applications, 3 button map; value: a
// sequence number; overlay.md 4.2).
inline constexpr uint16_t kTapPadRecord = 0xF6;
inline constexpr uint16_t kTapSummonRecord = 0xF5;

// ---- padd's devices ----

// Every device padd makes has a phys starting so (Thimsy Gamepad "thimsy-padd/p1", a mirror
// "thimsy-padd/p<N>/<the pad's phys>"); no real device has it.
inline constexpr const char* kPhysPrefix = "thimsy-padd/";
// sys.thimsy.padd.player.<N>: "<event node> <vendor>:<product> <name>" for player N, which the launch
// reads to pin RetroArch's ports; padd publishes players 1 to kMaxPublishedPlayers.
inline constexpr const char* kPlayerKeyPrefix = "sys.thimsy.padd.player.";
inline constexpr int kMaxPublishedPlayers = 8;

// ---- the mappings padd writes for games (padd's core/Mappings.h, Nano's Launcher.h) ----

inline constexpr const char* kInputDir = "/run/thimsy/input";
inline constexpr const char* kSdlMappingFile = "gamecontrollerdb.txt";
// kInputDir + "/" + kSdlMappingFile: SDL_GAMECONTROLLERCONFIG_FILE in every game's environment.
inline constexpr const char* kSdlMappingPath = "/run/thimsy/input/gamecontrollerdb.txt";
inline constexpr const char* kRetroarchAutoconfigFile = "autoconfig/udev/Thimsy Gamepad.cfg";

// ---- the settings padd follows (Android's names: gammapad's and PhoneWindowManager's) ----

inline constexpr const char* kSwapKey = "persist.gammaos.gamepad.abxy_swap";        // ABXY Swap
inline constexpr const char* kDevicesKey = "persist.gammaos.gamepad.devices";       // Devices to Capture
inline constexpr const char* kHotkeysEnableKey = "persist.gammaos.hotkeys.enable";  // Universal Hotkeys
inline constexpr const char* kHotkeySaveKey = "persist.gammaos.hotkeys.save";
inline constexpr const char* kHotkeyLoadKey = "persist.gammaos.hotkeys.load";
inline constexpr const char* kHotkeyFastForwardKey = "persist.gammaos.hotkeys.fastforward";
inline constexpr const char* kHotkeyRewindKey = "persist.gammaos.hotkeys.rewind";
inline constexpr const char* kHotkeyQuitKey = "persist.gammaos.hotkeys.quit";          // Quit Game Button
inline constexpr const char* kHotkeyQuitHoldKey = "persist.gammaos.hotkeys.quithold";  // Hold to Quit
inline constexpr const char* kHotkeyButtonMapKey = "persist.gammaos.hotkeys.buttonmap";
inline constexpr const char* kHotkeyComboKey = "persist.gammaos.hotkeys.combo";        // NanoHotkeyCombo.h kProp
inline constexpr const char* kHotkeyStartSelectKey = "persist.gammaos.hotkeys.startselect";  // its kLegacyProp
inline constexpr const char* kBindingsKey = "sys.gammaos.bindings.enabled";            // Controller Bindings
// A game's stage runs (its pid is set): the hotkey layer acts over a game.
inline constexpr const char* kStagePidKey = "sys.thimsy.stage.pid";

// Every setting padd reads from the store that a Nano Settings row writes: Nano's Settings.cpp
// supports exactly these on Linux (its kPaddSettings), because padd applies them. Sorted (strcmp).
inline constexpr const char* kPaddSettings[] = {
    kSwapKey,
    kDevicesKey,
    kHotkeyButtonMapKey,
    kHotkeyComboKey,
    kHotkeysEnableKey,
    kHotkeyFastForwardKey,
    kHotkeyLoadKey,
    kHotkeyQuitKey,
    kHotkeyQuitHoldKey,
    kHotkeyRewindKey,
    kHotkeySaveKey,
    kHotkeyStartSelectKey,
    kBindingsKey,
};

// The keys, and the prefixes ending in '.', whose changes wake padd's loop: every kPaddSettings key,
// intercept and the stage.
inline constexpr const char* kWatchedKeys[] = {
    kInterceptKey, "persist.gammaos.gamepad.", "persist.gammaos.hotkeys.", "sys.gammaos.bindings.",
    "sys.thimsy.stage.",
};

// ---- what padd writes for Nano's overlay (Android's keys, so overlayPoll reads them unchanged) ----

inline constexpr const char* kSummonKey = "sys.gammaos.nano.qs_summon";      // 1, 2 or 3
inline constexpr const char* kShowOverlayKey = "sys.gammaos.nano.show_overlay";
inline constexpr const char* kButtonMapDeviceKey = "sys.gammaos.nano.bmap_dev";  // "vid:pid::name"
// The session's request; padd asks "quit-game" until the stage's own close exists.
inline constexpr const char* kSessionRequestKey = "sys.thimsy.session.request";

}  // namespace padd
}  // namespace thimsy
