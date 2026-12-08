// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Xform.h"

#include <linux/input.h>

#include <algorithm>
#include <string_view>

#include "thimsy/padd_protocol.h"

namespace padd {

namespace pp = thimsy::padd;
namespace px = android::padxform;

// The keys padd reads by thimsy/padd_protocol.h's names (padd_settings.d/xform.inc) are the ones Nano's
// rows write and the shared rules name (nano/NanoPadTransform.h).
static_assert(std::string_view(pp::kInvertLeftKey) == px::kInvertLeftKey, "Invert Left Stick");
static_assert(std::string_view(pp::kInvertRightKey) == px::kInvertRightKey, "Invert Right Stick");
static_assert(std::string_view(pp::kAnalogToDpadKey) == px::kAnalogToDpadKey, "Analog to D-Pad");
static_assert(std::string_view(pp::kDpadToAnalogKey) == px::kDpadToAnalogKey, "D-Pad to Analog");
static_assert(std::string_view(pp::kDpadThresholdKey) == px::kDpadThresholdKey, "D-Pad Threshold");
static_assert(std::string_view(pp::kSensitivityKey) == px::kSensitivityKey, "Global Sensitivity");
static_assert(std::string_view(pp::kRemapButtonsKey) == px::kRemapButtonsKey, "Button Remap");
static_assert(std::string_view(pp::kRemapAxesKey) == px::kRemapAxesKey, "Axis Remap");
static_assert(std::string_view(pp::kComboMapKey) == px::kComboMapKey, "Button Combo Map");
static_assert(std::string_view(pp::kAxisButtonsKey) == px::kAxisButtonsKey, "Axis to Button");
static_assert(std::string_view(pp::kButtonAxesKey) == px::kButtonAxesKey, "Button to Trigger Axis");
static_assert(std::string_view(pp::kBlacklistKey) == px::kBlacklistKey, "Passthrough Blacklist");
static_assert(std::string_view(pp::kCalibratingKey) == px::kCalibratingKey, "the wizard is open");

namespace {

// Whether key is the user calibration's key for axis: px::kCalAxisPrefix and the axis in decimal.
constexpr bool isCalKey(const char* key, int axis) {
    const char* p = px::kCalAxisPrefix;
    while (*p != 0 && *p == *key) {
        ++p;
        ++key;
    }
    if (*p != 0) return false;
    int n = 0;
    bool digits = false;
    while (*key >= '0' && *key <= '9') {
        n = n * 10 + (*key - '0');
        ++key;
        digits = true;
    }
    return digits && *key == 0 && n == axis;
}

int64_t clampTo(int64_t v, int64_t lo, int64_t hi) { return std::max(lo, std::min(hi, v)); }

}  // namespace

// The user calibration's keys, one per stick axis the wizard calibrates (px::kCalAxes).
static_assert(isCalKey(pp::kCalAxisLeftXKey, ABS_X), "the left stick's X calibration");
static_assert(isCalKey(pp::kCalAxisLeftYKey, ABS_Y), "the left stick's Y calibration");
static_assert(isCalKey(pp::kCalAxisRightXKey, ABS_RX), "the right stick's X calibration");
static_assert(isCalKey(pp::kCalAxisRightYKey, ABS_RY), "the right stick's Y calibration");
static_assert(sizeof(px::kCalAxes) / sizeof(px::kCalAxes[0]) == 4, "a key for every axis the wizard calibrates");

px::Config xformConfigFrom(const StoreGet& get) {
    // The shared parser reads px's names, each checked against padd's above.
    return px::configFrom([&get](const std::string& key) { return get(key); });
}

bool calibratingFrom(const StoreGet& get) { return get(pp::kCalibratingKey) == "1"; }

int32_t toNorm(const XformAxis& a, int32_t v) {
    if (a.max <= a.min) return 0;
    const int64_t x = clampTo(v, a.min, a.max);
    if (a.trigger) {
        const int64_t span = static_cast<int64_t>(a.max) - a.min;
        return static_cast<int32_t>(((x - a.min) * px::kNormMax + span / 2) / span);
    }
    if (x >= a.rest) {
        const int64_t span = static_cast<int64_t>(a.max) - a.rest;
        if (span <= 0) return 0;
        return static_cast<int32_t>(((x - a.rest) * px::kNormMax + span / 2) / span);
    }
    const int64_t span = static_cast<int64_t>(a.rest) - a.min;
    if (span <= 0) return 0;
    return static_cast<int32_t>(-(((a.rest - x) * -static_cast<int64_t>(px::kNormMin) + span / 2) / span));
}

int32_t fromNorm(const XformAxis& a, int32_t n) {
    if (a.max <= a.min) return a.rest;
    const int64_t norm = n;
    if (a.trigger) {
        const int64_t t = norm < 0 ? 0 : norm;
        return static_cast<int32_t>(a.min + (t * (static_cast<int64_t>(a.max) - a.min) + 16383) / px::kNormMax);
    }
    if (norm >= 0) {
        return static_cast<int32_t>(a.rest + (norm * (static_cast<int64_t>(a.max) - a.rest) + 16383) / px::kNormMax);
    }
    return static_cast<int32_t>(a.rest - ((-norm) * (static_cast<int64_t>(a.rest) - a.min) + 16384) /
                                                 -static_cast<int64_t>(px::kNormMin));
}

int positionalAxis(uint16_t code, const SourceCaps& caps) {
    if (caps.abs.count(ABS_RX)) return code;
    switch (code) {
        case ABS_Z: return caps.abs.count(ABS_RZ) ? ABS_RX : code;
        case ABS_RZ: return caps.abs.count(ABS_Z) ? ABS_RY : code;
        case ABS_BRAKE: return ABS_Z;
        case ABS_GAS: return ABS_RZ;
        default: return code;
    }
}

void XformStage::setDevice(const std::set<uint16_t>& keys, const std::map<uint16_t, XformAxis>& axes,
                           android::bmap::PadCodes codes) {
    keyRule_.clear();
    ruleKey_.clear();
    axisRule_.clear();
    ruleAxis_.clear();
    axes_ = axes;
    caps_ = px::Caps{};
    for (uint16_t k : keys) {
        const int rule = px::ruleFromStandard(android::bmap::toStandard(codes, k, /*alts=*/true));
        keyRule_[k] = rule;
        if (!ruleKey_.count(rule)) ruleKey_[rule] = k;
        caps_.keys.insert(rule);
    }
    for (const auto& a : axes) {
        const int rule = a.second.rule >= 0 ? a.second.rule : a.first;
        axisRule_[a.first] = rule;
        if (!ruleAxis_.count(rule)) ruleAxis_[rule] = a.first;
        caps_.axes.insert(rule);
    }
    pipeline_.reset();
}

void XformStage::apply(std::set<uint16_t>* keys, std::map<uint16_t, int32_t>* axes, int64_t nowNs,
                       std::map<uint16_t, uint16_t>* origin) {
    px::State in;
    for (uint16_t k : *keys) {
        auto r = keyRule_.find(k);
        if (r != keyRule_.end()) in.keys.insert(r->second);
    }
    std::map<int, int32_t> raw;  // each rule axis's value as it came, in the device's range
    for (const auto& a : *axes) {
        auto r = axisRule_.find(a.first);
        if (r == axisRule_.end() || in.axes.count(r->second)) continue;
        in.axes[r->second] = toNorm(axes_.at(a.first), a.second);
        raw[r->second] = a.second;
    }
    std::map<int, int> org;
    const px::State out = pipeline_.apply(in, nowNs / 1000000, caps_, origin ? &org : nullptr);
    keys->clear();
    for (int k : out.keys) {
        auto d = ruleKey_.find(k);
        if (d != ruleKey_.end()) keys->insert(d->second);
    }
    for (const auto& a : out.axes) {
        auto d = ruleAxis_.find(a.first);
        if (d == ruleAxis_.end()) continue;
        auto was = in.axes.find(a.first);
        if (was != in.axes.end() && was->second == a.second) {
            (*axes)[d->second] = raw.at(a.first);  // untouched: exactly as it came
        } else {
            (*axes)[d->second] = fromNorm(axes_.at(d->second), a.second);
        }
    }
    if (origin) {
        origin->clear();
        for (const auto& o : org) {
            auto to = ruleKey_.find(o.first);
            auto from = ruleKey_.find(o.second);
            if (to != ruleKey_.end() && from != ruleKey_.end()) (*origin)[to->second] = from->second;
        }
    }
}

}  // namespace padd
