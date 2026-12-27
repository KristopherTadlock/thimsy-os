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
//
// Packages add padd settings without editing this file (CU-REG-BUILD, docs/linux/DECISIONS.md): each
// owns one of padd_settings.d/{xform,chords,router,mouse,actions,display,leds}.inc, which this header
// takes in by __has_include (padd_settings.d/fragments.inc lists them). An .inc file holds only
// these lines, with no include guard (it is read three times):
//   THIMSY_PADD_KEY(kInvertLeftXKey, "persist.gammaos.gamepad.invert_lx")  a named key, declared here
//   THIMSY_PADD_SETTING(kInvertLeftXKey)   a setting padd reads and Nano's Settings row writes: it joins
//                                          kPaddSettings
//   THIMSY_PADD_WATCH("sys.thimsy.dock.") a key, or a prefix ending in '.', whose change wakes padd's
//                                          loop: it joins kWatchedKeys
// kPaddSettings and kWatchedKeys are the base lists below followed by the fragments' entries, so
// their order means nothing: every lookup goes through isPaddSetting() and isWatched() (or a linear
// search), never a binary search. The static_asserts at the end keep each table free of
// duplicates and every setting heard.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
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

// Every device padd makes has a phys starting so: player N's is "thimsy-padd/p<N>" ("Thimsy Gamepad" for
// player 1, "Thimsy Player <N>" for 2 to 16); no real device has it. The players' devices have one
// identity (bus 0006, 5448:0001, the version being the player's number) and one set of buttons and axes, whatever pad is behind them
// (docs/linux/controls.md 4.2), so an emulator is bound to them once, by name.
inline constexpr const char* kPhysPrefix = "thimsy-padd/";
inline constexpr const char* kPlayerNamePrefix = "Thimsy Player ";
// sys.thimsy.padd.player.<N>: "<event node> <vendor>:<product> <name>" of player N's device, whose
// nodes the launch gives SDL in player order (Launcher.h's sdlDeviceOrder); padd publishes players 1 to
// kMaxPublishedPlayers. "" for a player with no device. The name is the device's, not the pad's: pads are in kSlotsFile.
inline constexpr const char* kPlayerKeyPrefix = "sys.thimsy.padd.player.";
inline constexpr int kMaxPublishedPlayers = 16;
// sys.thimsy.padd.merged: the external pad Merge Controllers feeds into Thimsy Gamepad (not one set to
// Player 1 by hand), as "- <vendor>:<product> <the pad's name>"; empty when none is.
inline constexpr const char* kMergedKey = "sys.thimsy.padd.merged";
// The store's longest value (a property's 91 bytes).
inline constexpr std::size_t kValueMax = 91;

// ---- the External Controllers sub-section (OA-77; Nano's platform/linux/ExternalPads.cpp) ----

// The slots file (player_slots_plan.md 7.8 and 19; OA-85): which player every controller is, with its
// name, whether it waits, was set by hand and has a motor, which players' devices stand, and the numbers
// of controllers that left, in gammapad's own format (frameworks' /data/misc/gammapad/slots), so
// nano/NanoExtPads.h's parseSlots reads both. A whole new file each time (renamed over the old one),
// mode 0644, and then kSlotsGenKey gets a new number: read the file when it moves, never on a timer.
inline constexpr const char* kSlotsFile = "/run/thimsy/padd-slots";
inline constexpr const char* kSlotsGenKey = "sys.thimsy.padd.slots_gen";
// How many players each app takes (mods/gammapad/players.txt, the file Android's gammapad reads), by the
// definition's package; an app with no row takes all 16.
inline constexpr const char* kPlayersFile = "/usr/share/thimsy/padd/players.txt";

// sys.thimsy.padd.pads: every external pad that has a player, as "<id>:<player>" pairs separated by
// spaces, lowest player first ("3:1 5:2"; empty when none). Pairs that would pass kValueMax are left
// out (it holds about nine), so the whole list is kSlotsFile, with the same ids. The id is the
// controller's, the same while it stays connected (over a restart of padd too) and never given to another
// controller while padd runs, so a request for one that went changes nothing.
inline constexpr const char* kPadsKey = "sys.thimsy.padd.pads";
// Nano's commands and padd's answers. Each command starts with a number Nano raises by one from the value
// it finds there; padd acts once on each new one, and never on a value already there when it starts
// (kIdentifyKey's state apart).
//
// sys.thimsy.padd.assign: "<seq> <id> <player>": the controller gets this number by hand, shared when
// another has it (nobody else moves); 0 is Automatic. The built-in controls, a number over 16 and an id
// no connected controller has change nothing.
inline constexpr const char* kAssignKey = "sys.thimsy.padd.assign";
// sys.thimsy.padd.identify: "<seq> on" while Nano's External Controllers sub-section is open, "<seq> off"
// after. While it is on, and Nano has the pad (its menu over a game, or no game in front), every
// controller's presses are reported in kPressedKey and kVibrateKey is answered. It is a state: a padd that
// starts takes the one it finds.
inline constexpr const char* kIdentifyKey = "sys.thimsy.padd.identify";
// sys.thimsy.padd.vibrate: "<seq> <id>": this controller buzzes (400 ms), at most once a second.
inline constexpr const char* kVibrateKey = "sys.thimsy.padd.vibrate";
// sys.thimsy.padd.vibrated: "<seq> <answer>", kVibrateKey's seq and "ok", "busy" (within the second),
// "nomotor", "gone" (no such controller) or "fail".
inline constexpr const char* kVibratedKey = "sys.thimsy.padd.vibrated";
// sys.thimsy.padd.pressed: "<seq> <id> [<id> ...]": the controller whose button was just pressed, then the
// others pressed in the last 250 ms, newest first; at most one report per controller in 250 ms.
inline constexpr const char* kPressedKey = "sys.thimsy.padd.pressed";
// Nano's own name on both builds (nano/NanoSlots.h's kSessionProp): "<seq>;<package or runner:...>" before
// it starts an app or its own libretro runner, "<seq>;" when that ended. padd keeps a session for it: a
// player's device whose pad drops out stays until the session ends, the app's standby players stand from
// its start, and a runner's row in kPlayersFile applies. kSlotsFile's "session <seq>" line is the answer.
inline constexpr const char* kSessionKey = "sys.gammaos.gamepad.session";
// The session's own list of launches parked behind the home, "<n>:<package>" separated by commas: a parked
// app's players' devices stay.
inline constexpr const char* kLaunchParkedKey = "sys.thimsy.launch.parked";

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
    if (e == p || *e != ' ' || i < 0 || i > 0x7fffffffL) return false;
    p = e + 1;
    const long n = std::strtol(p, &e, 10);
    if (e == p || *e != 0 || n < 0 || n > kMaxPublishedPlayers) return false;
    *seq = s;
    *id = static_cast<int>(i);
    *player = static_cast<int>(n);
    return true;
}

// kVibrateKey's and kIdentifyKey's values.
inline std::string vibrateValue(long seq, int id) { return std::to_string(seq) + " " + std::to_string(id); }
inline std::string identifyValue(long seq, bool on) { return std::to_string(seq) + (on ? " on" : " off"); }

// The name in a sys.thimsy.padd.player.<N> or sys.thimsy.padd.merged value ("<event node>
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
// Players 2 to 16's: this directory and "Thimsy Player <N>.cfg". kSdlMappingFile has a line for each
// player: their identities differ in the version, which is the player's number.
inline constexpr const char* kRetroarchAutoconfigDir = "autoconfig/udev";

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
// The Disc Swap Button: by position like the Button Map Button, but a hotkey (disc_next; W40-D5b).
inline constexpr const char* kHotkeyDiscKey = "persist.gammaos.hotkeys.disc";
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

// The packages' named keys (THIMSY_PADD_KEY lines of padd_settings.d/*.inc).
#define THIMSY_PADD_KEY(name, value) inline constexpr const char* name = value;
#define THIMSY_PADD_SETTING(key)
#define THIMSY_PADD_WATCH(key)
#include "padd_settings.d/fragments.inc"
#undef THIMSY_PADD_KEY
#undef THIMSY_PADD_SETTING
#undef THIMSY_PADD_WATCH

// Every setting padd reads from the store that a Nano Settings row writes: Nano's Settings.cpp
// supports exactly these on Linux (its kPaddSettings), because padd applies them. The base list is
// sorted (strcmp); the packages' entries (THIMSY_PADD_SETTING) follow it, so look keys up with
// isPaddSetting(), which does not depend on the order.
#define THIMSY_PADD_KEY(name, value)
#define THIMSY_PADD_SETTING(key) key,
#define THIMSY_PADD_WATCH(key)
inline constexpr const char* kPaddSettings[] = {
    kSwapKey,
    kDevicesKey,
    kVibrationDeviceKey,
    kMergeKey,
    kHotkeyButtonMapKey,
    kHotkeyComboKey,
    kHotkeyDiscKey,
    kHotkeysEnableKey,
    kHotkeyFastForwardKey,
    kHotkeyLoadKey,
    kHotkeyQuitKey,
    kHotkeyQuitHoldKey,
    kHotkeyRewindKey,
    kHotkeySaveKey,
    kHotkeyStartSelectKey,
    kBindingsKey,
#include "padd_settings.d/fragments.inc"
};
#undef THIMSY_PADD_KEY
#undef THIMSY_PADD_SETTING
#undef THIMSY_PADD_WATCH

// The keys, and the prefixes ending in '.', whose changes wake padd's loop: every kPaddSettings key,
// intercept, the stage, Nano's commands for the External Controllers sub-section, Nano's sessions and the
// parked launches, then the packages' (THIMSY_PADD_WATCH).
#define THIMSY_PADD_KEY(name, value)
#define THIMSY_PADD_SETTING(key)
#define THIMSY_PADD_WATCH(key) key,
inline constexpr const char* kWatchedKeys[] = {
    kInterceptKey, "persist.gammaos.gamepad.", "persist.gammaos.hotkeys.", "sys.gammaos.bindings.",
    "sys.thimsy.stage.", kAssignKey, kIdentifyKey, kVibrateKey, kSessionKey, kLaunchParkedKey,
#include "padd_settings.d/fragments.inc"
};
#undef THIMSY_PADD_KEY
#undef THIMSY_PADD_SETTING
#undef THIMSY_PADD_WATCH

namespace detail {

constexpr bool sameKey(const char* a, const char* b) {
    while (*a != 0 && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

// Whether a change to key is heard through w: w is key, or a prefix of it ending in '.'.
constexpr bool heardThrough(const char* key, const char* w) {
    if (sameKey(key, w)) return true;
    std::size_t n = 0;
    while (w[n] != 0) ++n;
    if (n == 0 || w[n - 1] != '.') return false;
    for (std::size_t i = 0; i < n; ++i) {
        if (key[i] != w[i]) return false;  // key's NUL stops it too: w[i] is never 0 here
    }
    return true;
}

template <std::size_t N>
constexpr bool allDistinct(const char* const (&keys)[N]) {
    for (std::size_t i = 0; i < N; ++i) {
        for (std::size_t j = i + 1; j < N; ++j) {
            if (sameKey(keys[i], keys[j])) return false;
        }
    }
    return true;
}

template <std::size_t N, std::size_t M>
constexpr bool allHeard(const char* const (&keys)[N], const char* const (&watched)[M]) {
    for (std::size_t i = 0; i < N; ++i) {
        bool heard = false;
        for (std::size_t j = 0; j < M && !heard; ++j) heard = heardThrough(keys[i], watched[j]);
        if (!heard) return false;
    }
    return true;
}

}  // namespace detail

static_assert(detail::allDistinct(kPaddSettings), "a padd setting is listed twice (padd_settings.d)");
static_assert(detail::allDistinct(kWatchedKeys), "a watched key is listed twice (padd_settings.d)");
static_assert(detail::allHeard(kPaddSettings, kWatchedKeys),
              "a padd setting padd would not hear change: add a THIMSY_PADD_WATCH line for it");

// Whether key is one of kPaddSettings (base or a package's), in any order.
inline bool isPaddSetting(std::string_view key) {
    for (const char* k : kPaddSettings) {
        if (key == k) return true;
    }
    return false;
}

// Whether a change to key wakes padd's loop (kWatchedKeys: a key, or a prefix ending in '.').
inline bool isWatched(std::string_view key) {
    for (const char* w : kWatchedKeys) {
        const std::string_view ws(w);
        if (key == ws || (!ws.empty() && ws.back() == '.' && key.substr(0, ws.size()) == ws)) return true;
    }
    return false;
}

// ---- what padd writes for Nano's overlay (Android's keys, so overlayPoll reads them unchanged) ----

inline constexpr const char* kSummonKey = "sys.gammaos.nano.qs_summon";      // 1, 2 or 3
inline constexpr const char* kShowOverlayKey = "sys.gammaos.nano.show_overlay";
inline constexpr const char* kButtonMapDeviceKey = "sys.gammaos.nano.bmap_dev";  // "vid:pid::name"
// Back held 3 s (nano/NanoBackHold.h): padd's request, a number; the overlay answers it in home_ack.
inline constexpr const char* kGoHomeKey = "sys.gammaos.nano.go_home";
inline constexpr const char* kHomeAckKey = "sys.gammaos.nano.home_ack";
// The session's request; padd asks "quit-game" until the stage's own close exists.
inline constexpr const char* kSessionRequestKey = "sys.thimsy.session.request";

// ---- Button actions that reach outside the pad (PADD-ACTIONS, CU-W40-D5-9 and -10) ----

// The session's request that runs kPadShellKey's command (its PadShell module).
inline constexpr const char* kPadShellVerb = "pad-shell";
// The session's banner for Browser Mode's cursor mode, "browser-cursor:on" or ":off" (its Launch module,
// which knows that a browser is in front).
inline constexpr const char* kBrowserCursorVerb = "browser-cursor";
// The session's banner for Mouse Mode over a game or app, "mouse-mode:on" or ":off" (the same module).
inline constexpr const char* kMouseModeVerb = "mouse-mode";
// How long the home Nano still takes a Launch App padd wrote: long enough for a running game to
// save and close (the stage's ladder) and Nano to come back, short enough that a launch that never
// came back is not started minutes later by surprise.
inline constexpr long long kPadOpenFreshMs = 60000;

// An emulator definition's id as the session and Nano name it: [a-z0-9][a-z0-9._-]{0,63}.
inline bool isDefinitionId(std::string_view id) {
    if (id.empty() || id.size() > 64) return false;
    for (size_t i = 0; i < id.size(); ++i) {
        const char c = id[i];
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (!alnum && (i == 0 || (c != '.' && c != '_' && c != '-'))) return false;
    }
    return true;
}

// kPadOpenKey's value: "<ms> <id>".
inline std::string padOpenValue(long long nowMs, std::string_view id) {
    return std::to_string(nowMs) + " " + std::string(id);
}

// ---- the function button's clean hold (kFnHoldKey, padd_settings.d/chords.inc) ----

// How old a published hold may be and still count: the 10 s recovery hold (nano's
// kRecoveryHoldMs) ends every clean hold, so an older value is a dead padd's, not a held button.
inline constexpr long long kFnHoldFreshMs = 10000;

// kFnHoldKey's value while the hold runs: the CLOCK_MONOTONIC ms it began; "0" when none does.
// A hold beginning at monotonic 0 publishes "1", not the no-hold "0" parseFnHold refuses.
inline std::string fnHoldValue(long long sinceMs) { return std::to_string(sinceMs < 1 ? 1 : sinceMs); }

// Reads kFnHoldKey's value: true with the hold's start for a positive decimal ms, false for "0",
// unset or anything else.
inline bool parseFnHold(std::string_view value, long long* sinceMs) {
    if (value.empty() || value.size() > 18) return false;
    long long n = 0;
    for (char c : value) {
        if (c < '0' || c > '9') return false;
        n = n * 10 + (c - '0');
    }
    if (n <= 0) return false;
    *sinceMs = n;
    return true;
}

// Reads kPadOpenKey's value. False for anything but "<ms> <id>" with a definition id.
inline bool parsePadOpen(std::string_view value, long long* ms, std::string* id) {
    const size_t sp = value.find(' ');
    if (sp == 0 || sp == std::string_view::npos || sp > 19) return false;
    long long n = 0;
    for (size_t i = 0; i < sp; ++i) {
        if (value[i] < '0' || value[i] > '9') return false;
        n = n * 10 + (value[i] - '0');
    }
    const std::string_view rest = value.substr(sp + 1);
    if (!isDefinitionId(rest)) return false;
    *ms = n;
    *id = std::string(rest);
    return true;
}

}  // namespace padd
}  // namespace thimsy
