// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The contract between thimsy-padd and Nano on Linux (docs/linux/controls.md, overlay.md): the names
// and numbers both sides use, in one header both compile, so the compiler keeps them in step. padd
// includes it from io/Control.h, core/PadClass.h, core/Mappings.h, core/Players.h and core/Chords.h;
// Nano's platform/linux from InputPolicy.h, Launcher.h, Settings.cpp and ExternalPads.cpp. Header only,
// no library.
//
// Android-shared Nano code (nano/NanoAbxy.h) cannot include libthimsy, so it keeps its own copy of
// kPhysPrefix; tools/nano-tree/tests/test_controls_linux.py checks that one.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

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
// player number; value: the pad's code family, nano/NanoPadStandard.h's PadCodes, 0 gamepad.rst) and
// a summon (code: 1 Quick Menu, 2 Applications, 3 button map; value: a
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
// sys.thimsy.padd.merged: the external pad merged into Thimsy Gamepad (Merge Controllers on: player
// 1's external controller), in sys.thimsy.padd.player.<N>'s form; empty when none is.
inline constexpr const char* kMergedKey = "sys.thimsy.padd.merged";
// The store's longest value (a property's 91 bytes).
inline constexpr std::size_t kValueMax = 91;

// ---- the External Controllers sub-section (OA-77; Nano's platform/linux/ExternalPads.cpp) ----

// sys.thimsy.padd.pads: every external pad padd has placed, as "<id>:<player>" pairs separated by
// spaces, lowest player first ("3:1 5:2"; empty when none). The id is padd's handle for the pad, the
// same while it stays connected and never given to another pad while padd runs (a pad that
// reconnects gets a new one; a padd started again starts elsewhere), so a request for a pad that
// went changes nothing; the player is 1 for the pad merged into Thimsy Gamepad. A pad's name is in
// sys.thimsy.padd.player.<N> (or sys.thimsy.padd.merged for player 1). Pairs that would pass
// kValueMax are left out.
inline constexpr const char* kPadsKey = "sys.thimsy.padd.pads";
// sys.thimsy.padd.assign: Nano's request to give a pad a player number, "<seq> <id> <player>". padd
// acts on each new value once (a new seq: Nano writes the last seq it finds there plus one), by
// nano/NanoPadMerge.h's PlayerPlan::assign (a number another pad holds is swapped), and publishes the
// result in kPadsKey; a request the rule refuses, or for an id no connected pad has, changes
// nothing. A value already there when padd starts is an earlier padd's, never acted on.
inline constexpr const char* kAssignKey = "sys.thimsy.padd.assign";

struct PadPlace {
    int id = -1;
    int player = 0;
};

// kPadsKey's value for these places, in the order given.
inline std::string padsValue(const std::vector<PadPlace>& pads) {
    std::string v;
    for (const PadPlace& p : pads) {
        const std::string pair = std::to_string(p.id) + ":" + std::to_string(p.player);
        if (v.size() + (v.empty() ? 0 : 1) + pair.size() > kValueMax) break;
        v += (v.empty() ? "" : " ") + pair;
    }
    return v;
}

// kPadsKey's places; a malformed pair is skipped.
inline std::vector<PadPlace> parsePads(const std::string& v) {
    std::vector<PadPlace> out;
    size_t at = 0;
    while (at < v.size()) {
        size_t end = v.find(' ', at);
        if (end == std::string::npos) end = v.size();
        const std::string pair = v.substr(at, end - at);
        at = end + 1;
        const size_t colon = pair.find(':');
        if (colon == std::string::npos || colon == 0 || colon + 1 >= pair.size()) continue;
        char* e1 = nullptr;
        char* e2 = nullptr;
        const long id = std::strtol(pair.c_str(), &e1, 10);
        const long player = std::strtol(pair.c_str() + colon + 1, &e2, 10);
        if (e1 != pair.c_str() + colon || *e2 != 0 || id < 0 || player < 1) continue;
        out.push_back({static_cast<int>(id), static_cast<int>(player)});
    }
    return out;
}

// kAssignKey's value.
inline std::string assignValue(long seq, int id, int player) {
    return std::to_string(seq) + " " + std::to_string(id) + " " + std::to_string(player);
}

// kAssignKey's request; false when v is not one.
inline bool parseAssign(const std::string& v, long* seq, int* id, int* player) {
    const char* p = v.c_str();
    char* e = nullptr;
    const long s = std::strtol(p, &e, 10);
    if (e == p || *e != ' ') return false;
    p = e + 1;
    const long i = std::strtol(p, &e, 10);
    if (e == p || *e != ' ' || i < 0) return false;
    p = e + 1;
    const long n = std::strtol(p, &e, 10);
    if (e == p || *e != 0) return false;
    *seq = s;
    *id = static_cast<int>(i);
    *player = static_cast<int>(n);
    return true;
}

// The pad's name in a sys.thimsy.padd.player.<N> or sys.thimsy.padd.merged value ("<event node>
// <vendor>:<product> <name>"); "" when there is none.
inline std::string nameOfPlayerValue(const std::string& v) {
    const size_t a = v.find(' ');
    if (a == std::string::npos) return "";
    const size_t b = v.find(' ', a + 1);
    return b == std::string::npos ? std::string() : v.substr(b + 1);
}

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
// Merge Controllers, one key in every display mode (Nano's NanoPadMerge.h, which padd's Router checks
// it against at compile time; OA-77): unset or "1" joins one external controller to player 1.
inline constexpr const char* kMergeKey = "persist.gammaos.gamepad.merge_external";
// The Vibration Device (Nano's NanoRumbleRoute.h): where player 1's rumble goes with a pad merged.
inline constexpr const char* kVibrationDeviceKey = "persist.gammaos.gamepad.ff_vibrate_device";
// A game's stage runs (its pid is set): the hotkey layer acts over a game.
inline constexpr const char* kStagePidKey = "sys.thimsy.stage.pid";

// Every setting padd reads from the store that a Nano Settings row writes: Nano's Settings.cpp
// supports exactly these on Linux (its kPaddSettings), because padd applies them. Sorted (strcmp).
inline constexpr const char* kPaddSettings[] = {
    kSwapKey,
    kDevicesKey,
    kVibrationDeviceKey,
    kMergeKey,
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
// intercept, the stage and Nano's reassignment requests.
inline constexpr const char* kWatchedKeys[] = {
    kInterceptKey, "persist.gammaos.gamepad.", "persist.gammaos.hotkeys.", "sys.gammaos.bindings.",
    "sys.thimsy.stage.", kAssignKey,
};

// ---- what padd writes for Nano's overlay (Android's keys, so overlayPoll reads them unchanged) ----

inline constexpr const char* kSummonKey = "sys.gammaos.nano.qs_summon";      // 1, 2 or 3
inline constexpr const char* kShowOverlayKey = "sys.gammaos.nano.show_overlay";
inline constexpr const char* kButtonMapDeviceKey = "sys.gammaos.nano.bmap_dev";  // "vid:pid::name"
// The session's request; padd asks "quit-game" until the stage's own close exists.
inline constexpr const char* kSessionRequestKey = "sys.thimsy.session.request";

}  // namespace padd
}  // namespace thimsy
