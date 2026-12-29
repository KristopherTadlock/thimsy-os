/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// What a Settings tree row stores and what else it does (W40-C8; DECISIONS.md CU-W40-C8-1 to 3):
// the values a toggle row writes and reads as on, the action a toggle runs after its write, and the
// choices a list row offers on a platform. NanoMenuSettingsTree.cpp and NanoMenuSettingsRender.cpp
// use it; no Android code, so the host tests run it.
#pragma once

#include <atomic>
#include <cstddef>
#include <string>
#include <vector>

#include "NanoSwapPlan.h"

namespace android {
namespace settingrows {

// Android's system time_12_24 holds "12" or "24" (Use 24-Hour Format, PARITY PA-85).
inline constexpr const char* kTimeFormatKey = "time_12_24";
// Android's global airplane_mode_on (Network & Internet > Airplane Mode, PARITY PA-89).
inline constexpr const char* kAirplaneKey = "airplane_mode_on";
// External Display > Mode: docked, dual or mirror.
inline constexpr const char* kDisplayModeKey = "persist.gammaos.display.mode";
// Display > Screen Orientation, Nano's home: auto, landscape, rev_landscape, portrait, rev_portrait.
inline constexpr const char* kScreenOrientationKey = "persist.gammaos.nano.orientation";
// Developer Options > Stay Awake While Charging: Android's global stay_on_while_plugged_in, a
// bit mask (1 AC, 2 USB, 4 wireless); on is 7 (all), as the XMB row writes (parity-13).
inline constexpr const char* kStayAwakeKey = "stay_on_while_plugged_in";

// The values a toggle row writes for on and for off. Most rows store 1 and 0, or true and false
// where the row's default is one of those; Use 24-Hour Format stores Android's own 24 and 12.
struct ToggleValues {
    const char* on;
    const char* off;
};

inline ToggleValues toggleValues(const std::string& key, const std::string& defaultVal) {
    if (key == kTimeFormatKey) return {"24", "12"};
    if (key == kStayAwakeKey) return {"7", "0"};   // not "1" (AC only), as the XMB row writes
    if (defaultVal == "true" || defaultVal == "false") return {"true", "false"};
    return {"1", "0"};
}

// Whether a toggle row's stored value reads as on. Any other value of time_12_24 (Android's unset
// "null") reads as off, as Android's own switch shows it then for a 12-hour locale.
inline bool toggleIsOn(const std::string& key, const std::string& value) {
    if (key == kTimeFormatKey) return value == "24";
    if (key == kStayAwakeKey) return !value.empty() && value != "0";   // the bit mask: 1, 2, 4, 7
    return value == "1" || value == "true";
}

// What a toggle does besides storing its value.
enum class ToggleEffect {
    None,
    // The clock's format everywhere Nano keeps it, as Setup's Time Format does
    // (NanoMenu::applyTimeFormat), instead of the bare write.
    TimeFormat,
    // After the write, the radios off or back (nanoseam::radios::setAirplaneMode), as the Quick
    // Menu's toggle does.
    AirplaneMode,
};

// Airplane Mode's ordering, shared by every row that toggles it (the Settings tree's and the
// XMB menu's; SYNC54 slice 7): the radios turn off the render thread, one change at a time,
// and only the latest toggle applies, so two quick toggles' threads cannot run out of order
// and leave the radios the opposite of the row (nano-144 review 52).
class LatestToggle {
 public:
    unsigned next() { return ++mGen; }                    // a toggle was made: its generation
    bool current(unsigned gen) const { return gen == mGen.load(); }   // still the latest

 private:
    std::atomic<unsigned> mGen{0};
};

inline ToggleEffect toggleEffect(const std::string& key) {
    if (key == kTimeFormatKey) return ToggleEffect::TimeFormat;
    if (key == kAirplaneKey) return ToggleEffect::AirplaneMode;
    return ToggleEffect::None;
}

// What the platform does, for the choices a list row offers.
struct ListCaps {
    bool dualScreen = true;   // nanoplat::Cap::DualScreen
    bool mirrorMode = true;   // nanoplat::Cap::MirrorMode
    bool accelerometer = true;  // nanoplat::Cap::Accelerometer
    bool automaticSwap = false;  // nanoplat::Cap::SwapAutomatic
};

// Virtual Memory where the system finds the swap file's size itself (CU-MEMORY): its choices, its
// text, and the choice a stored value stands for. Unset and an older size in MB are Automatic.
inline constexpr const char* kAutomaticSwapChoices = "auto:Automatic,0:Off";
inline constexpr const char* kAutomaticSwapHelp =
    "Uses free space on the games card when memory runs short. Automatic takes only what is needed, "
    "never more than the device's memory, and leaves room for your files. Off keeps everything in memory.";
inline bool automaticSwapRow(const char* key, const ListCaps& caps) {
    return caps.automaticSwap && key != nullptr && std::string(key) == swapplan::kSettingKey;
}
inline const char* automaticSwapChoice(const std::string& stored) {
    return swapplan::settingOn(stored.c_str()) ? swapplan::kSettingAuto : "0";
}

// A list row's choices ("value:Label,..." as parseListOptions reads them) without those the
// platform cannot do: External Display > Mode offers Dual Screen and Mirror only where the platform
// does them, as the PS3 menus' Dual Screen Mode and Mirror Mode rows; Screen Orientation offers
// Auto only with an accelerometer to turn the home by (ORIENT W40-D4b: Linux's fixed orientations).
// Virtual Memory's sizes give way to Automatic and Off where the system finds the size itself.
// Every other row is unchanged.
inline std::string listOptionsShown(const std::string& key, const std::string& options, const ListCaps& caps) {
    if (automaticSwapRow(key.c_str(), caps)) return kAutomaticSwapChoices;
    const bool displayMode = key == kDisplayModeKey;
    const bool orientation = key == kScreenOrientationKey;
    if (!displayMode && !orientation) return options;
    std::string out;
    size_t start = 0;
    while (start <= options.size()) {
        size_t end = options.find(',', start);
        if (end == std::string::npos) end = options.size();
        const std::string item = options.substr(start, end - start);
        const std::string value = item.substr(0, item.find(':'));
        const bool shown = !item.empty() && !(displayMode && value == "dual" && !caps.dualScreen) &&
                           !(displayMode && value == "mirror" && !caps.mirrorMode) &&
                           !(orientation && value == "auto" && !caps.accelerometer);
        if (shown) {
            if (!out.empty()) out += ',';
            out += item;
        }
        start = end + 1;
    }
    return out;
}

// A plain decimal number in its shortest spelling ("1.30" is "1.3", "1.0" is "1"); any other text as
// it is. Text only, so nothing is rounded.
inline std::string plainNumber(const std::string& v) {
    const bool minus = !v.empty() && v[0] == '-';
    const size_t first = minus ? 1 : 0;
    const size_t dot = v.find('.');
    const size_t wholeEnd = dot == std::string::npos ? v.size() : dot;
    if (wholeEnd <= first || dot == v.size() - 1) return v;   // no digits before or after the dot
    for (size_t i = first; i < v.size(); i++)
        if (i != dot && (v[i] < '0' || v[i] > '9')) return v;
    size_t from = first;
    while (from + 1 < wholeEnd && v[from] == '0') from++;
    size_t to = v.size();
    if (dot != std::string::npos) {
        while (to > dot + 1 && v[to - 1] == '0') to--;
        if (to == dot + 1) to = dot;
    }
    const std::string out = v.substr(from, to - from);
    return minus && out != "0" ? "-" + out : out;
}

// Where a stored value stands among a list row's choices, or -1: the same text, else the same number
// (Android and apps store a scale of 1 as "1.0" or "1").
inline int choiceIndex(const std::vector<std::string>& values, const std::string& stored) {
    for (size_t i = 0; i < values.size(); i++)
        if (values[i] == stored) return (int)i;
    const std::string number = plainNumber(stored);
    for (size_t i = 0; i < values.size(); i++)
        if (plainNumber(values[i]) == number) return (int)i;
    return -1;
}

// What a list row stores after one step (direction 1 or -1, wrapping). `kept` is the value the row
// held that is none of its choices (set by hand, by an app or by Android), or empty: it stays one
// more choice, after the last, so a step off it can be taken back.
inline std::string steppedChoice(const std::vector<std::string>& values, const std::string& kept,
                                 const std::string& stored, int direction) {
    if (values.empty()) return stored;
    const int count = (int)values.size();
    const int at = choiceIndex(values, stored);
    if (at < 0) return direction > 0 ? values.front() : values.back();
    const int places = count + (kept.empty() ? 0 : 1);
    const int next = (at + (direction > 0 ? 1 : places - 1)) % places;
    return next < count ? values[(size_t)next] : kept;
}

}  // namespace settingrows
}  // namespace android
