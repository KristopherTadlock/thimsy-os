/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * What the pad settings do to a pad's state: gammapad's InputTransformer behaviours (Gamepad
 * Settings > Sticks & D-Pad, Calibrate & Test, Button Mapping) as one pure pipeline, so thimsy-padd
 * on Linux applies them to every pad as gammapad does on Android (docs/linux/controls.md P-47 to
 * P-49 and 11.8; OA-72, OA-73), and gammapad can take this header in place of its own code after the
 * AOSP job. Nano reads the same keys and formats (NanoPadRemap.h).
 *
 * Dual-licensed (Apache-2.0 OR MIT) so the MIT thimsy-padd may compile it (decision I5). Header only,
 * plain C++17, no kernel or Android headers, no global state. Held to the cases in
 * test/fixtures/padtransform/cases.json by Nano's NanoPadTransform_test and padd's xform_cases_test.
 *
 * The pipeline works on a pad's state, not on single events: the buttons held and every axis's
 * value, in gammapad's code space (NanoPadRemap.h) with every axis normalised: a stick or the d-pad
 * from -32768 to 32767 (0 at rest), a trigger from 0 to 32767. In order:
 *   1. Invert Left Stick and Invert Right Stick (invert_left, invert_right): both axes of the stick.
 *      Guess: gammapad's base InputTransformer.cpp is not in this tree; "invert the stick" is read as
 *      a stick mounted the other way round. kInvertsBothAxes says it in one place.
 *   2. Global Sensitivity (global_sensitivity, -3..3: Nano's rows -50%, -25%, -10%, Off, +10%, +25%,
 *      +50%): both sticks scaled by that percentage and clamped (guess: a straight scale; the row's
 *      labels are percentages).
 *   3. Analog to D-Pad (analog_to_dpad): the left stick pushes the d-pad at D-Pad Threshold percent
 *      (dpad_threshold, 50 by default) and lets it go below four fifths of it (the hysteresis, a
 *      guess); the stick then rests for games. D-Pad to Analog (dpad_to_analog): the d-pad pushes the
 *      left stick fully; the d-pad then rests for games. DPAD/Analog Swap sets both, so each drives
 *      the other. Guess: that the converted input rests is read from the rows' names and the Swap.
 *      Then the sticks the built-in D-pad stands in for (Oriented; NanoDpadAxis.h).
 *   4. Axis Remap and Button Remap (remap_axis, remap_btn): an input goes to its rule's target
 *      instead of its own code; where two inputs reach one axis, the one further from rest wins (a
 *      stick that lies idle a little off its middle never keeps the other one out).
 *   5. Button to Trigger Axis (btn_axis): the button held sets the axis to the rule's value, and is
 *      kept from games unless the rule keeps it.
 *   6. Axis to Button (axis_btn): the axis past on percent presses the button until it falls below
 *      off percent; h rests the axis for games, b (the default) keeps it. One rule with h rests it
 *      for every rule.
 *   7. Button Combo Map (combo_map): two buttons pressed within padremap::kComboWindowMs of each
 *      other give the combo's button instead of the two, while both are held. The first button
 *      is not held back (no added delay): a game sees it for at most the window before the combo
 *      takes it (guess: gammapad's timing is not known). When one of them is let go, the other stays
 *      kept from games until it is let go too, so nothing is pressed by a release.
 *   8. Passthrough Blacklist (blacklist_pass): those buttons never reach games.
 *   9. The device's own inputs (resolve): a target the device lacks goes to its position where it
 *      has one (ABS_GAS and ABS_RZ, ABS_BRAKE and ABS_Z are the same trigger; a trigger with no axis
 *      is its L2 or R2 key, pressed past half travel; the d-pad is the hat, or its BTN_DPAD keys),
 *      else nowhere. Every axis the device has and nothing drives rests.
 * A trigger a rule of steps 4 to 6 names is the device's the same way: by either name, and where the
 * device has no trigger axis its L2 or R2 key is the axis (held: full travel), so "Right Trigger" in
 * Axis to Button means R2 on a handheld whose triggers are keys. A button that Button Remap makes L2 or
 * R2 is that button, not the trigger: no trigger rule reads or hides it.
 * User calibration (cal_axis<N>, the Calibrate Analog Sticks wizard) is not part of the pipeline: it
 * rescales the built-in sticks before it (applyUserCal), and the platform skips it while the wizard
 * runs (kCalibratingKey).
 */
#pragma once

#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "NanoPadRemap.h"

namespace android {
namespace padxform {

// ---- the settings (Android's keys; Nano's rows and gammapad use them) ----

inline constexpr const char* kInvertLeftKey = "persist.gammaos.gamepad.invert_left";
inline constexpr const char* kInvertRightKey = "persist.gammaos.gamepad.invert_right";
inline constexpr const char* kAnalogToDpadKey = "persist.gammaos.gamepad.analog_to_dpad";
inline constexpr const char* kDpadToAnalogKey = "persist.gammaos.gamepad.dpad_to_analog";
inline constexpr const char* kDpadThresholdKey = "persist.gammaos.gamepad.dpad_threshold";
inline constexpr const char* kSensitivityKey = "persist.gammaos.gamepad.global_sensitivity";
inline constexpr const char* kRemapButtonsKey = "persist.gammaos.gamepad.remap_btn";
inline constexpr const char* kRemapAxesKey = "persist.gammaos.gamepad.remap_axis";
inline constexpr const char* kComboMapKey = "persist.gammaos.gamepad.combo_map";
inline constexpr const char* kAxisButtonsKey = "persist.gammaos.gamepad.axis_btn";
inline constexpr const char* kButtonAxesKey = "persist.gammaos.gamepad.btn_axis";
inline constexpr const char* kBlacklistKey = "persist.gammaos.gamepad.blacklist_pass";
// The built-in motor (Gamepad Settings > Vibration): pwm_enable (1 by default) turns it on or off,
// pwm_intensity (0..255, 255 by default) scales what it plays.
inline constexpr const char* kPwmEnableKey = "persist.gammaos.gamepad.pwm_enable";
inline constexpr const char* kPwmIntensityKey = "persist.gammaos.gamepad.pwm_intensity";
// The wizard's results, one key per stick axis: kCalAxisPrefix + the ABS_ code (NanoMenuPS3Menu.cpp's
// gpCalibSave writes cal_axis0, 1, 3 and 4).
inline constexpr const char* kCalAxisPrefix = "persist.gammaos.gamepad.cal_axis";
inline constexpr int kCalAxes[] = {0, 1, 3, 4};
// "1" while Nano's calibration wizard is open: the platform then shows the sticks without the user
// calibration, so the wizard measures them as they are. Nano writes it on both builds while its wizard
// is open (NanoMenu.cpp's calibratingKeyFollow, CU-MENU-A-6); gammapad leaves out only its Axis Remap then.
inline constexpr const char* kCalibratingKey = "sys.gammaos.gamepad.calibrating";

inline std::string calAxisKey(int absCode) { return std::string(kCalAxisPrefix) + std::to_string(absCode); }

// ---- evdev numbers (no kernel headers) ----

inline constexpr int kAbsX = 0x00, kAbsY = 0x01, kAbsZ = 0x02, kAbsRX = 0x03, kAbsRY = 0x04, kAbsRZ = 0x05;
inline constexpr int kAbsGas = 0x09, kAbsBrake = 0x0a, kAbsHat0X = 0x10, kAbsHat0Y = 0x11;
inline constexpr int kBtnTL2 = 0x138, kBtnTR2 = 0x139;
inline constexpr int kBtnDpadUp = 0x220, kBtnDpadDown = 0x221, kBtnDpadLeft = 0x222, kBtnDpadRight = 0x223;

// The normalised range: full travel one way, the other, and a trigger's key point (half travel).
inline constexpr int32_t kNormMax = 32767;
inline constexpr int32_t kNormMin = -32768;
inline constexpr int32_t kTriggerKeyNorm = 16384;

// Step 1's guess in one place: Invert Left Stick inverts ABS_X and ABS_Y (false: only ABS_Y).
inline constexpr bool kInvertsBothAxes = true;

inline bool isTriggerAxis(int code) {
    return code == kAbsZ || code == kAbsRZ || code == kAbsGas || code == kAbsBrake;
}
inline bool isLeftTrigger(int code) { return code == kAbsZ || code == kAbsBrake; }
// The other name of a trigger (ABS_Z and ABS_BRAKE, ABS_RZ and ABS_GAS); -1 for any other axis.
inline int triggerAlias(int code) {
    switch (code) {
        case kAbsZ: return kAbsBrake;
        case kAbsBrake: return kAbsZ;
        case kAbsRZ: return kAbsGas;
        case kAbsGas: return kAbsRZ;
        default: return -1;
    }
}

inline int32_t clampNorm(int64_t v, bool trigger) {
    const int64_t lo = trigger ? 0 : kNormMin;
    return static_cast<int32_t>(v < lo ? lo : v > kNormMax ? kNormMax : v);
}

// How far a value is from rest.
inline int64_t travelOf(int32_t v) { return v < 0 ? -static_cast<int64_t>(v) : v; }

// gammapad's code space crosses gamepad.rst's top and left buttons (NanoPadRemap.h): 307 is the left
// button there and the top one in gamepad.rst; 308 the other way round. Every other code is the same.
inline int ruleFromStandard(int code) { return code == 307 ? 308 : code == 308 ? 307 : code; }
inline int standardFromRule(int code) { return ruleFromStandard(code); }

// A property's integer as android::base::GetIntProperty reads it (decimal or 0x hex, the whole value);
// def when it is empty or not a number ("true" is not one, as on Android).
inline long intValue(const std::string& s, long def) {
    long v = 0;
    return padremap::parseCode(s, &v) ? v : def;
}

// Global Sensitivity's level as a percentage.
inline int sensitivityPercent(int level) {
    switch (level) {
        case -3: return 50;
        case -2: return 75;
        case -1: return 90;
        case 1: return 110;
        case 2: return 125;
        case 3: return 150;
        default: return 100;
    }
}

// ---- user calibration (cal_axis<N>) ----

// "center,min,max,deadzone,sensitivity,flag" as the wizard writes it: the stick's rest, its two
// ends and a dead zone, in the pad's output range (-32768..32767), and a sensitivity factor
// (0.50..2.00). The sixth field is always 0 from the wizard; its meaning in gammapad is not known, so
// it is read and ignored.
struct UserCal {
    int32_t center = 0;
    int32_t min = kNormMin;
    int32_t max = kNormMax;
    int32_t deadzone = 0;
    int sensPermille = 1000;
    bool operator==(const UserCal& o) const {
        return center == o.center && min == o.min && max == o.max && deadzone == o.deadzone &&
               sensPermille == o.sensPermille;
    }
};

// False for a value that is not one (too few fields, a field that is no number, max not above min).
inline bool parseUserCal(const std::string& s, UserCal* out) {
    const std::vector<std::string> f = padremap::splitList(s, ',');
    if (f.size() < 5) return false;
    long v[4] = {0, 0, 0, 0};
    for (int i = 0; i < 4; ++i) {
        if (!padremap::parseCode(f[i], &v[i])) return false;
    }
    char* end = nullptr;
    const double sens = std::strtod(f[4].c_str(), &end);
    if (end == f[4].c_str()) return false;
    if (v[2] <= v[1]) return false;
    UserCal c;
    c.min = static_cast<int32_t>(v[1]);
    c.max = static_cast<int32_t>(v[2]);
    c.center = static_cast<int32_t>(v[0] < v[1] ? v[1] : v[0] > v[2] ? v[2] : v[0]);
    c.deadzone = static_cast<int32_t>(v[3] < 0 ? 0 : v[3]);
    long permille = static_cast<long>(sens * 1000.0 + (sens >= 0 ? 0.5 : -0.5));
    c.sensPermille = static_cast<int>(permille < 100 ? 100 : permille > 4000 ? 4000 : permille);
    *out = c;
    return true;
}

// A stick axis's value through its calibration: the centre to 0, each end to full travel, the dead
// zone around the centre to 0 (the travel past it rescaled), then the sensitivity, clamped.
inline int32_t applyUserCal(const UserCal& c, int32_t v) {
    const int64_t d = static_cast<int64_t>(v) - c.center;
    const int64_t dz = c.deadzone;
    if (d >= -dz && d <= dz) return 0;
    int64_t out;
    if (d > 0) {
        const int64_t span = static_cast<int64_t>(c.max) - c.center - dz;
        out = span <= 0 ? kNormMax : ((d - dz) * kNormMax + span / 2) / span;
    } else {
        const int64_t span = static_cast<int64_t>(c.center) - c.min - dz;
        out = span <= 0 ? kNormMin : -(((-d - dz) * -static_cast<int64_t>(kNormMin) + span / 2) / span);
    }
    out = out * c.sensPermille / 1000;
    return clampNorm(out, false);
}

// ---- the settings as one value ----

struct Config {
    bool invertLeft = false;
    bool invertRight = false;
    int sensitivity = 0;  // -3..3
    bool analogToDpad = false;
    bool dpadToAnalog = false;
    int dpadThreshold = 50;  // percent, 1..100
    std::map<int, int> remapButtons;  // only real rules: no identity, no target 0 or below
    std::map<int, int> remapAxes;     // only real rules: no identity, no negative target
    std::vector<padremap::Combo> combos;
    std::vector<padremap::AxisButton> axisButtons;
    std::vector<padremap::ButtonAxis> buttonAxes;
    std::set<int> blacklist;
    std::map<int, UserCal> userCal;  // by ABS_ code (kCalAxes)

    // The pipeline changes nothing (user calibration aside): the platform then skips it.
    bool identity() const {
        return !invertLeft && !invertRight && sensitivity == 0 && !analogToDpad && !dpadToAnalog &&
               remapButtons.empty() && remapAxes.empty() && combos.empty() && axisButtons.empty() &&
               buttonAxes.empty() && blacklist.empty();
    }
    bool operator==(const Config& o) const {
        return invertLeft == o.invertLeft && invertRight == o.invertRight && sensitivity == o.sensitivity &&
               analogToDpad == o.analogToDpad && dpadToAnalog == o.dpadToAnalog &&
               dpadThreshold == o.dpadThreshold && remapButtons == o.remapButtons && remapAxes == o.remapAxes &&
               combos == o.combos && axisButtons == o.axisButtons && buttonAxes == o.buttonAxes &&
               blacklist == o.blacklist && userCal == o.userCal;
    }
    bool operator!=(const Config& o) const { return !(*this == o); }
};

// The settings from the store: get(key) gives a key's value, "" when unset. The switches read as
// gammapad's GetIntProperty reads them (only a number other than 0 is on).
template <class Get>
Config configFrom(Get&& get) {
    Config c;
    c.invertLeft = intValue(get(kInvertLeftKey), 0) != 0;
    c.invertRight = intValue(get(kInvertRightKey), 0) != 0;
    const long sens = intValue(get(kSensitivityKey), 0);
    c.sensitivity = static_cast<int>(sens < -3 ? -3 : sens > 3 ? 3 : sens);
    c.analogToDpad = intValue(get(kAnalogToDpadKey), 0) != 0;
    c.dpadToAnalog = intValue(get(kDpadToAnalogKey), 0) != 0;
    const long thr = intValue(get(kDpadThresholdKey), 50);
    c.dpadThreshold = static_cast<int>(thr < 1 ? 1 : thr > 100 ? 100 : thr);
    for (const auto& kv : padremap::parseRemap(get(kRemapButtonsKey))) {
        if (kv.first > 0 && kv.second > 0 && kv.second != kv.first) c.remapButtons[kv.first] = kv.second;
    }
    for (const auto& kv : padremap::parseRemap(get(kRemapAxesKey))) {
        if (kv.first >= 0 && kv.second >= 0 && kv.second != kv.first) c.remapAxes[kv.first] = kv.second;
    }
    c.combos = padremap::parseCombos(get(kComboMapKey));
    c.axisButtons = padremap::parseAxisButtons(get(kAxisButtonsKey));
    c.buttonAxes = padremap::parseButtonAxes(get(kButtonAxesKey));
    c.blacklist = padremap::parseCodeList(get(kBlacklistKey));
    for (int a : kCalAxes) {
        UserCal u;
        if (parseUserCal(get(calAxisKey(a)), &u)) c.userCal[a] = u;
    }
    return c;
}

// ---- the pipeline ----

// A pad's state in gammapad's code space: the buttons held, and each axis's normalised value.
struct State {
    std::set<int> keys;
    std::map<int, int32_t> axes;
    bool operator==(const State& o) const { return keys == o.keys && axes == o.axes; }
};

// What the device can show, in the same space.
struct Caps {
    std::set<int> keys;
    std::set<int> axes;
};

// The sticks the built-in D-pad (and face buttons) stand in for (NanoDpadAxis.h), as directions: -1 left or
// up, 1 right or down, 0 where they push nothing. They join in step 3, as D-Pad to Analog's stick does:
// after Invert, Global Sensitivity and Analog to D-Pad, before the remaps. Full travel on each axis.
struct Oriented {
    int x = 0, y = 0;    // the left stick
    int rx = 0, ry = 0;  // the right one
    bool any() const { return x != 0 || y != 0 || rx != 0 || ry != 0; }
};

class Pipeline {
 public:
    // A new configuration; true when it differs from the one in use, whose state (the d-pad and
    // axis-button hysteresis, the combos) is then forgotten.
    bool setConfig(const Config& c) {
        if (c == config_) return false;
        config_ = c;
        reset();
        return true;
    }
    const Config& config() const { return config_; }
    // Whether apply changes anything; when not, the caller need not call it.
    bool active() const { return !config_.identity() || oriented_.any(); }
    // What the next apply adds in step 3. The caller sets it with each state it gives.
    void setOriented(const Oriented& o) { oriented_ = o; }
    void reset() {
        dpad_ = DpadHold{};
        axisDown_.clear();
        prevKeys_.clear();
        downAt_.clear();
        comboOn_.clear();
        holdOff_.clear();
    }

    // The state games get for the input state in, at nowMs (any clock; only differences count: the
    // combo window). origin, when given, gets for each button in the result the input button it came
    // from (a remap's source, a combo's first button), where there is one.
    State apply(const State& in, int64_t nowMs, const Caps& caps, std::map<int, int>* origin = nullptr) {
        const Config& c = config_;
        State s = in;
        std::map<int, int> org;
        for (int k : s.keys) org[k] = k;

        // 1. Invert.
        auto negate = [&s](int code) {
            auto it = s.axes.find(code);
            if (it != s.axes.end()) it->second = clampNorm(-static_cast<int64_t>(it->second), false);
        };
        if (c.invertLeft) {
            if (kInvertsBothAxes) negate(kAbsX);
            negate(kAbsY);
        }
        if (c.invertRight) {
            if (kInvertsBothAxes) negate(kAbsRX);
            negate(kAbsRY);
        }
        // 2. Global Sensitivity.
        if (c.sensitivity != 0) {
            const int pct = sensitivityPercent(c.sensitivity);
            for (int code : {kAbsX, kAbsY, kAbsRX, kAbsRY}) {
                auto it = s.axes.find(code);
                if (it != s.axes.end()) it->second = clampNorm(static_cast<int64_t>(it->second) * pct / 100, false);
            }
        }
        // 3. The d-pad and the left stick.
        if (c.analogToDpad || c.dpadToAnalog) {
            dpadStep(&s);
        } else {
            dpad_ = DpadHold{};
        }
        pushStick(&s, kAbsX, oriented_.x);
        pushStick(&s, kAbsY, oriented_.y);
        pushStick(&s, kAbsRX, oriented_.rx);
        pushStick(&s, kAbsRY, oriented_.ry);
        // 4. Axis Remap, then Button Remap.
        if (!c.remapAxes.empty()) {
            std::map<int, int32_t> axes;
            for (const auto& a : s.axes) {
                auto r = c.remapAxes.find(a.first);
                const int alias = triggerAlias(a.first);
                if (r == c.remapAxes.end() && alias >= 0 && !caps.axes.count(alias)) r = c.remapAxes.find(alias);
                driveAxis(&axes, r == c.remapAxes.end() ? a.first : deviceAxis(r->second, caps), a.second);
            }
            for (const auto& r : c.remapAxes) {
                const int key = triggerKeyOf(r.first, caps);
                if (key < 0 || !s.keys.count(key)) continue;
                driveAxis(&axes, deviceAxis(r.second, caps), kNormMax);
                s.keys.erase(key);
                org.erase(key);
            }
            s.axes = std::move(axes);
        }
        // For step 6: the pad's own L2 and R2 keys, and the ones a button is remapped to (with that button).
        const bool ownL2 = s.keys.count(kBtnTL2) && !c.remapButtons.count(kBtnTL2);
        const bool ownR2 = s.keys.count(kBtnTR2) && !c.remapButtons.count(kBtnTR2);
        std::map<int, int> remapped;
        if (!c.remapButtons.empty()) {
            std::set<int> keys;
            std::map<int, int> o;
            for (int k : s.keys) {
                auto r = c.remapButtons.find(k);
                const int to = r == c.remapButtons.end() ? k : r->second;
                keys.insert(to);
                if (!o.count(to)) o[to] = org.count(k) ? org[k] : k;
                if (to != k && (to == kBtnTL2 || to == kBtnTR2)) remapped.emplace(to, k);
            }
            s.keys = std::move(keys);
            org = std::move(o);
        }
        // 5. Button to Trigger Axis.
        if (!c.buttonAxes.empty()) {
            std::set<int> drop;
            for (const padremap::ButtonAxis& r : c.buttonAxes) {
                if (!s.keys.count(r.button)) continue;
                s.axes[deviceAxis(r.axis, caps)] = clampNorm(r.value, isTriggerAxis(r.axis));
                if (!r.keepButton) drop.insert(r.button);
            }
            for (int k : drop) {
                s.keys.erase(k);
                org.erase(k);
            }
        }
        // 6. Axis to Button (each rule reads the axes as step 5 left them).
        if (!c.axisButtons.empty()) {
            if (axisDown_.size() != c.axisButtons.size()) axisDown_.assign(c.axisButtons.size(), false);
            const std::map<int, int32_t> before = s.axes;
            const bool l2 = ownL2 && s.keys.count(kBtnTL2), r2 = ownR2 && s.keys.count(kBtnTR2);
            // What the rules hide goes first, so that no rule's button is taken back with it.
            for (const padremap::AxisButton& r : c.axisButtons) {
                if (r.keepAxis) continue;
                auto it = s.axes.find(deviceAxis(r.axis, caps));
                if (it != s.axes.end()) it->second = 0;
                const int key = triggerKeyOf(r.axis, caps);
                if (key < 0 || !s.keys.count(key)) continue;
                const auto button = remapped.find(key);
                if (button != remapped.end()) {  // still held by that button
                    org[key] = button->second;
                    continue;
                }
                s.keys.erase(key);
                org.erase(key);
            }
            for (size_t i = 0; i < c.axisButtons.size(); ++i) {
                const padremap::AxisButton& r = c.axisButtons[i];
                auto b = before.find(deviceAxis(r.axis, caps));
                int64_t v = b == before.end() ? 0 : b->second;
                const int key = triggerKeyOf(r.axis, caps);
                if (key >= 0 && (key == kBtnTL2 ? l2 : r2)) v = kNormMax;
                int64_t travel100 = 0;
                int64_t full = kNormMax;
                if (r.on > 0) {
                    travel100 = v > 0 ? v * 100 : 0;
                } else {
                    travel100 = v < 0 ? -v * 100 : 0;
                    full = -static_cast<int64_t>(kNormMin);
                }
                const int64_t onMag = r.on > 0 ? r.on : -r.on;
                if (!axisDown_[i]) {
                    axisDown_[i] = travel100 >= onMag * full;
                } else if (travel100 == 0 || travel100 < static_cast<int64_t>(r.off) * full) {
                    axisDown_[i] = false;
                }
                if (axisDown_[i]) s.keys.insert(r.button);
            }
        } else {
            axisDown_.clear();
        }
        // 7. Button Combo Map.
        comboStep(&s, &org, nowMs);
        // 8. Passthrough Blacklist.
        for (int b : c.blacklist) {
            s.keys.erase(b);
            org.erase(b);
        }
        // 9. The device's own inputs.
        State out = resolve(s, caps);
        if (origin) {
            origin->clear();
            for (int k : out.keys) {
                auto it = org.find(k);
                if (it != org.end()) (*origin)[k] = it->second;
            }
        }
        return out;
    }

 private:
    struct DpadHold {
        bool left = false, right = false, up = false, down = false;
    };

    // The axis a rule's code names on this device: a trigger under the name the device has it by, and
    // under one name (ABS_Z, ABS_RZ) where it has neither, so that two rules mean the same one.
    static int deviceAxis(int code, const Caps& caps) {
        const int alias = triggerAlias(code);
        if (alias < 0 || caps.axes.count(code)) return code;
        if (caps.axes.count(alias)) return alias;
        return isLeftTrigger(code) ? kAbsZ : kAbsRZ;
    }
    // The key that is this trigger on a device with neither of the trigger's axes; -1 for any other.
    static int triggerKeyOf(int code, const Caps& caps) {
        if (!isTriggerAxis(code) || caps.axes.count(code) || caps.axes.count(triggerAlias(code))) return -1;
        return isLeftTrigger(code) ? kBtnTL2 : kBtnTR2;
    }
    // One input's value onto an axis: where several reach it, the one further from rest stays.
    static void driveAxis(std::map<int, int32_t>* axes, int code, int32_t v) {
        if (isTriggerAxis(code) && v < 0) v = 0;
        auto it = axes->emplace(code, v).first;
        if (travelOf(v) > travelOf(it->second)) it->second = v;
    }

    // A direction as a stick's axis, all the way; none leaves the axis to the stick itself.
    static void pushStick(State* s, int code, int dir) {
        if (dir != 0) s->axes[code] = dir < 0 ? kNormMin : kNormMax;
    }

    // Step 3. The d-pad as it came is the hat and the BTN_DPAD keys together; the d-pad that goes on is
    // written as the hat (resolve makes it the BTN_DPAD keys on a device without one).
    void dpadStep(State* s) {
        const Config& c = config_;
        bool l = s->keys.count(kBtnDpadLeft) > 0, r = s->keys.count(kBtnDpadRight) > 0;
        bool u = s->keys.count(kBtnDpadUp) > 0, d = s->keys.count(kBtnDpadDown) > 0;
        auto hx = s->axes.find(kAbsHat0X);
        if (hx != s->axes.end()) {
            l = l || hx->second < 0;
            r = r || hx->second > 0;
        }
        auto hy = s->axes.find(kAbsHat0Y);
        if (hy != s->axes.end()) {
            u = u || hy->second < 0;
            d = d || hy->second > 0;
        }
        if (c.analogToDpad) {
            auto ax = s->axes.find(kAbsX);
            auto ay = s->axes.find(kAbsY);
            const int64_t x = ax == s->axes.end() ? 0 : ax->second;
            const int64_t y = ay == s->axes.end() ? 0 : ay->second;
            const int64_t on = c.dpadThreshold;
            const int64_t off = c.dpadThreshold * 4 / 5;
            // Pushed at on percent of the travel, let go below off percent.
            auto hold = [on, off](bool was, int64_t travel100, int64_t full) {
                if (travel100 <= 0) return false;
                return was ? travel100 >= off * full : travel100 >= on * full;
            };
            const int64_t pos = kNormMax, neg = -static_cast<int64_t>(kNormMin);
            dpad_.right = hold(dpad_.right, x > 0 ? x * 100 : 0, pos);
            dpad_.left = hold(dpad_.left, x < 0 ? -x * 100 : 0, neg);
            dpad_.down = hold(dpad_.down, y > 0 ? y * 100 : 0, pos);
            dpad_.up = hold(dpad_.up, y < 0 ? -y * 100 : 0, neg);
            if (ax != s->axes.end()) ax->second = 0;
            if (ay != s->axes.end()) ay->second = 0;
        } else {
            dpad_ = DpadHold{};
        }
        const bool keep = !c.dpadToAnalog;  // the d-pad still reaches games as the d-pad
        const bool ol = dpad_.left || (keep && l), orr = dpad_.right || (keep && r);
        const bool ou = dpad_.up || (keep && u), od = dpad_.down || (keep && d);
        if (c.dpadToAnalog) {
            pushStick(s, kAbsX, (r ? 1 : 0) - (l ? 1 : 0));
            pushStick(s, kAbsY, (d ? 1 : 0) - (u ? 1 : 0));
        }
        s->keys.erase(kBtnDpadUp);
        s->keys.erase(kBtnDpadDown);
        s->keys.erase(kBtnDpadLeft);
        s->keys.erase(kBtnDpadRight);
        s->axes[kAbsHat0X] = ol == orr ? 0 : ol ? kNormMin : kNormMax;
        s->axes[kAbsHat0Y] = ou == od ? 0 : ou ? kNormMin : kNormMax;
    }

    // Step 7.
    void comboStep(State* s, std::map<int, int>* org, int64_t nowMs) {
        const std::vector<padremap::Combo>& combos = config_.combos;
        if (combos.empty()) {
            prevKeys_.clear();
            downAt_.clear();
            comboOn_.clear();
            holdOff_.clear();
            return;
        }
        if (comboOn_.size() != combos.size()) comboOn_.assign(combos.size(), false);
        // When each button went down.
        for (int k : s->keys) {
            if (!prevKeys_.count(k)) downAt_[k] = nowMs;
        }
        for (auto it = downAt_.begin(); it != downAt_.end();) {
            it = s->keys.count(it->first) ? std::next(it) : downAt_.erase(it);
        }
        prevKeys_ = s->keys;
        for (auto it = holdOff_.begin(); it != holdOff_.end();) {
            it = s->keys.count(*it) ? std::next(it) : holdOff_.erase(it);
        }
        auto held = [s](int k) { return s->keys.count(k) > 0; };
        std::set<int> used;
        // A combo ends when one of its buttons is let go; the other is kept from games until let go.
        for (size_t i = 0; i < combos.size(); ++i) {
            if (!comboOn_[i]) continue;
            const padremap::Combo& cb = combos[i];
            const bool a = held(cb.first), b = held(cb.second);
            if (a && b) {
                used.insert(cb.first);
                used.insert(cb.second);
                continue;
            }
            comboOn_[i] = false;
            if (a) holdOff_.insert(cb.first);
            if (b) holdOff_.insert(cb.second);
        }
        // A combo starts when its two buttons are held, went down within the window of each other and
        // are no other combo's.
        for (size_t i = 0; i < combos.size(); ++i) {
            if (comboOn_[i]) continue;
            const padremap::Combo& cb = combos[i];
            if (!held(cb.first) || !held(cb.second)) continue;
            if (used.count(cb.first) || used.count(cb.second) || holdOff_.count(cb.first) ||
                holdOff_.count(cb.second)) {
                continue;
            }
            const int64_t gap = downAt_[cb.first] - downAt_[cb.second];
            if (gap > padremap::kComboWindowMs || gap < -padremap::kComboWindowMs) continue;
            comboOn_[i] = true;
            used.insert(cb.first);
            used.insert(cb.second);
        }
        std::vector<std::pair<int, int>> emits;  // the combo's button, the input it came from
        for (size_t i = 0; i < combos.size(); ++i) {
            if (!comboOn_[i]) continue;
            auto o = org->find(combos[i].first);
            emits.push_back({combos[i].emit, o == org->end() ? combos[i].first : o->second});
        }
        for (int k : used) {
            s->keys.erase(k);
            org->erase(k);
        }
        for (int k : holdOff_) {
            s->keys.erase(k);
            org->erase(k);
        }
        for (const auto& e : emits) {
            s->keys.insert(e.first);
            if (!org->count(e.first)) (*org)[e.first] = e.second;
        }
    }

    // Step 9.
    static State resolve(const State& s, const Caps& caps) {
        State out;
        for (int k : s.keys) {
            if (caps.keys.count(k)) out.keys.insert(k);
        }
        for (const auto& a : s.axes) {
            const int code = a.first;
            const int32_t v = a.second;
            if (caps.axes.count(code)) {
                driveAxis(&out.axes, code, v);
                continue;
            }
            const int alias = triggerAlias(code);
            if (alias >= 0 && caps.axes.count(alias)) {
                driveAxis(&out.axes, alias, v);
                continue;
            }
            if (isTriggerAxis(code)) {
                const int key = isLeftTrigger(code) ? kBtnTL2 : kBtnTR2;
                if (v >= kTriggerKeyNorm && caps.keys.count(key)) out.keys.insert(key);
                continue;
            }
            if ((code == kAbsHat0X || code == kAbsHat0Y) && v != 0) {
                const int key = code == kAbsHat0X ? (v < 0 ? kBtnDpadLeft : kBtnDpadRight)
                                                  : (v < 0 ? kBtnDpadUp : kBtnDpadDown);
                if (caps.keys.count(key)) out.keys.insert(key);
            }
        }
        for (int a : caps.axes) {
            if (!out.axes.count(a)) out.axes[a] = 0;
        }
        return out;
    }

    Config config_;
    Oriented oriented_;
    DpadHold dpad_;
    std::vector<bool> axisDown_;
    std::set<int> prevKeys_;
    std::map<int, int64_t> downAt_;
    std::vector<bool> comboOn_;
    std::set<int> holdOff_;
};

}  // namespace padxform
}  // namespace android
