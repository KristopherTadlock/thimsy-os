/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * D-pad Acts As (docs/linux/DECISIONS.md CU-DPAD-AXIS): what the built-in D-pad is to a game on a device
 * that lacks an analog stick. The rules both platforms share: the four modes, which of them a device has,
 * the hotkeys (the hotkey combo or the function button + a direction), when the choice goes back to the
 * D-pad, and what is said. Both pad daemons compile this header, thimsy-padd on Linux and gammapad on Android
 * (through its Android.bp's include_dirs), and Nano reads it for its rows, the notice and the Button Map.
 *
 * Dual-licensed (Apache-2.0 OR MIT) so the MIT thimsy-padd may compile it (decision I5). Header only, plain
 * C++17, no kernel or Android headers, no global state.
 */
#pragma once

#include <string>
#include <vector>

#include "NanoHotkeyCombo.h"

namespace android {
namespace dpadaxis {

// The mode in use ("dpad", "left", "right" or "both"; empty: dpad). The hotkeys (in the pad daemon) and the
// Quick Menu write it; the daemon follows it and puts the mode in use back over a value the device has not.
inline constexpr const char* kModeKey = "sys.gammaos.gamepad.dpad_axis";
// "Reset D-pad After Each Game": 1 (the default) goes back to the D-pad whenever a game or app starts or ends.
inline constexpr const char* kResetKey = "persist.gammaos.gamepad.dpad_axis_reset";
// The mode to keep while Reset D-pad After Each Game is off, over a restart too. Empty while it is on.
inline constexpr const char* kKeptKey = "persist.gammaos.gamepad.dpad_axis_kept";
// "<n>;<mode>": the daemon's word that the player changed the mode over a game or app, for the notice. The
// number makes the same mode chosen twice two notices. A reset by itself is not said.
inline constexpr const char* kSaidKey = "sys.gammaos.gamepad.dpad_axis_said";
// The device's own sticks ("left,right", "left", "right" or "none"): on Android PhoneWindowManager writes the first,
// for gammapad, from device_keys.json, which Nano reads itself; on Linux thimsy-prop the second from device.json, for Nano.
inline constexpr const char* kBuiltinSticksKey = "sys.gammaos.gamepad.builtin_sticks";
inline constexpr const char* kDeviceSticksKey = "ro.thimsy.device.stick_names";
// The notice's name (NanoMenu::bannerText).
inline constexpr const char* kNotice = "dpad_axis";

enum class Mode { Dpad = 0, Left = 1, Right = 2, Both = 3 };
inline constexpr Mode kModes[] = {Mode::Dpad, Mode::Left, Mode::Right, Mode::Both};

inline const char* name(Mode m) {
    switch (m) {
        case Mode::Left: return "left";
        case Mode::Right: return "right";
        case Mode::Both: return "both";
        default: return "dpad";
    }
}

// False for a word that is no mode; "" is the D-pad.
inline bool parse(const std::string& v, Mode* out) {
    if (v.empty()) {
        *out = Mode::Dpad;
        return true;
    }
    for (Mode m : kModes) {
        if (v != name(m)) continue;
        *out = m;
        return true;
    }
    return false;
}

// The analog sticks of the device itself, from its own description, never from the virtual pad, which
// declares both on every device. A device whose description does not say has both, so nothing is offered.
struct Sticks {
    bool left = true;
    bool right = true;
    bool operator==(const Sticks& o) const { return left == o.left && right == o.right; }
};

inline const char* sticksValue(const Sticks& s) {
    return s.left ? (s.right ? "left,right" : "left") : s.right ? "right" : "none";
}
inline Sticks parseSticks(const std::string& v) {
    if (v == "none") return {false, false};
    if (v == "left") return {true, false};
    if (v == "right") return {false, true};
    return {};
}

// Whether the device has the choice at all: one with both sticks has no rows and no hotkeys.
inline bool offered(const Sticks& s) { return !(s.left && s.right); }
// A stick the device has is not one the D-pad stands in for by itself; "both" is there wherever one is missing.
inline bool allowed(Mode m, const Sticks& s) {
    if (!offered(s)) return m == Mode::Dpad;
    if (m == Mode::Left) return !s.left;
    if (m == Mode::Right) return !s.right;
    return true;
}
inline std::vector<Mode> choices(const Sticks& s) {
    std::vector<Mode> v;
    for (Mode m : kModes)
        if (offered(s) && allowed(m, s)) v.push_back(m);
    return v;
}

inline bool isBtnDpad(int code) { return code >= 0x220 && code <= 0x223; }   // BTN_DPAD_UP, DOWN, LEFT, RIGHT
// The hotkey a direction is with the hotkey combo or the function button held (evdev BTN_DPAD_*).
inline int hotkeyOfDirection(int code) {
    switch (code) {
        case 0x220: return hkcombo::kDpadAxisUp;
        case 0x221: return hkcombo::kDpadAxisDown;
        case 0x222: return hkcombo::kDpadAxisLeft;
        case 0x223: return hkcombo::kDpadAxisRight;
        default: return hkcombo::kNoHotkey;
    }
}
// And the mode it chooses: left and right the stick of that side, down the D-pad again, up both sticks.
inline bool modeOfHotkey(int hotkey, Mode* out) {
    switch (hotkey) {
        case hkcombo::kDpadAxisLeft: *out = Mode::Left; return true;
        case hkcombo::kDpadAxisRight: *out = Mode::Right; return true;
        case hkcombo::kDpadAxisUp: *out = Mode::Both; return true;
        case hkcombo::kDpadAxisDown: *out = Mode::Dpad; return true;
        default: return false;
    }
}

// Where the four face buttons lie on the device. Diamond: each where its gamepad.rst code says. Saturn: the RG ARC's
// X Y Z over A B C in a slant, whose codes are Nintendo names and no places (A is BTN_EAST, B SOUTH, X NORTH, Y WEST):
// of its block of four A is the lowest, B the one to the right, X to the left and Y the highest, as on an Xbox pad.
enum class Faces { Diamond, Saturn };
// layout: device.json's face_layout.
inline Faces facesOf(const std::string& layout) { return layout == "saturn" ? Faces::Saturn : Faces::Diamond; }

// The face button (its gamepad.rst code) that is this way of the stick: dir -1 or 1, across or down.
inline int faceAt(Faces f, bool vertical, int dir) {
    const bool arc = f == Faces::Saturn;
    if (vertical) return dir < 0 ? (arc ? 0x134 : 0x133) : (arc ? 0x131 : 0x130);
    return dir < 0 ? (arc ? 0x133 : 0x134) : (arc ? 0x130 : 0x131);
}
// The direction a face button is while the four are the right stick, by position: -1, 0 or 1 across and down.
// code: its gamepad.rst code; false for any other button.
inline bool faceDirection(int code, Faces f, int* x, int* y) {
    *x = *y = 0;
    for (int dir : {-1, 1}) {
        if (code == faceAt(f, false, dir)) *x = dir;
        if (code == faceAt(f, true, dir)) *y = dir;
    }
    return *x != 0 || *y != 0;
}

// An emulator's own menu can't be worked in this mode: it has no D-pad and no left stick, or no button to choose with.
// The daemon goes back to the D-pad as that menu is opened, and says so.
inline bool blocksMenus(Mode m) { return m == Mode::Right || m == Mode::Both; }

// Reset D-pad After Each Game as stored: on unless 0 (as every 0/1 pad setting).
inline bool resets(const std::string& stored) { return stored != "0"; }

// The mode a daemon starts with. mode: kModeKey, which outlives the daemon but not a restart of the device; kept:
// kKeptKey, read only while Reset D-pad After Each Game is off.
inline Mode atStart(const std::string& mode, bool reset, const std::string& kept, const Sticks& s) {
    Mode m = Mode::Dpad;
    if (!parse(!mode.empty() || reset ? mode : kept, &m) || !allowed(m, s)) return Mode::Dpad;
    return m;
}

inline std::string said(long n, Mode m) { return std::to_string(n) + ";" + name(m); }
inline bool parseSaid(const std::string& v, Mode* out) {
    const size_t at = v.find(';');
    return at != std::string::npos && at + 1 < v.size() && parse(v.substr(at + 1), out);
}

// ---- texts (Nano's catalogues) ----

// The mode as the row's value and choice, and as what a hotkey does in the Button Map.
inline const char* label(Mode m) {
    switch (m) {
        case Mode::Left: return "Left Stick";
        case Mode::Right: return "Right Stick";
        case Mode::Both: return "Left Stick, Buttons: Right Stick";
        default: return "D-pad";
    }
}
// The mode as a sentence: the notice, and the Button Map's line. toAnalog: D-Pad to Analog is on, which makes the
// D-pad the left stick by itself, so "Normal" would be untrue.
inline const char* sentence(Mode m, bool toAnalog) {
    switch (m) {
        case Mode::Left: return "D-pad: Left Stick";
        case Mode::Right: return "D-pad: Right Stick";
        case Mode::Both: return "D-pad: Left Stick, Buttons: Right Stick";
        default: return toAnalog ? "D-pad: Left Stick (D-Pad to Analog)" : "D-pad: Normal";
    }
}

}  // namespace dpadaxis
}  // namespace android
