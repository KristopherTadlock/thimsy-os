// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/PressWatch.h"

#include <linux/input.h>

#include "core/Merger.h"
#include "core/PadSlots.h"

namespace padd {
namespace {

namespace ps = android::padslots;

// Every place a button or an analog trigger can go to, so none of a pad's is left out for want of room.
const Layout& everyPlace() {
    static const Layout l = [] {
        PadSpec spec;
        Layout all = computeLayout(spec, {}, /*mergeRoom=*/true);
        all.padAbs[ABS_Z] = AbsInfo{};
        all.padAbs[ABS_RZ] = AbsInfo{};
        return all;
    }();
    return l;
}

const AbsInfo* infoOf(const std::optional<SourceCaps>& caps, uint16_t code) {
    if (!caps) return nullptr;
    auto it = caps->abs.find(code);
    return it == caps->abs.end() ? nullptr : &it->second;
}

}  // namespace

PressWatch PressWatch::external(const SourceCaps& caps, android::bmap::PadCodes codes) {
    PressWatch w;
    const MergedRoutes r = mergedRoutes(caps, everyPlace(), 0, codes);
    for (const auto& b : r.buttons) w.keys_[b.first] = b.second;
    for (const AxisMap& a : r.axes) {
        if (a.trigger) w.triggers_[a.code].range = resolveRange(a.cal, infoOf(caps, a.code), a.invert, true);
    }
    w.hat_ = r.hat;
    return w;
}

PressWatch PressWatch::builtIn(const PadSpec& spec, int source, const std::optional<SourceCaps>& caps) {
    PressWatch w;
    for (const ButtonMap& b : spec.buttons) {
        if (b.source == source) w.keys_[b.code] = b.to;
    }
    if (spec.passThrough) {
        if (caps) {
            for (uint16_t k : caps->keys) w.keys_.emplace(k, targetFor(k));
        }
        w.hat_ = true;
    }
    for (const AxisMap& a : spec.axes) {
        if (a.source == source && a.trigger) {
            w.triggers_[a.code].range = resolveRange(a.cal, infoOf(caps, a.code), a.invert, true);
        }
    }
    if (spec.hotkey >= 0) {
        for (auto it = w.keys_.begin(); it != w.keys_.end();) {
            it = it->second.code == spec.hotkey ? w.keys_.erase(it) : std::next(it);
        }
    }
    return w;
}

bool PressWatch::event(uint16_t type, uint16_t code, int32_t value) {
    if (type == EV_KEY) {
        auto it = keys_.find(code);
        return it != keys_.end() && ps::countedKeyPress(it->second.code, value);
    }
    if (type != EV_ABS) return false;
    if (hat_ && (code == ABS_HAT0X || code == ABS_HAT0Y)) {
        (code == ABS_HAT0X ? hatX_ : hatY_) = value;
        const int dir = ps::hatDirection(hatX_, hatY_);
        const bool counted = ps::countedHat(hatDir_, dir);
        hatDir_ = dir;
        return counted;
    }
    auto t = triggers_.find(code);
    if (t == triggers_.end()) return false;
    return ps::triggerCrossed(&t->second.held, scaleTrigger(t->second.range, value) * 32767 / kTriggerMax);
}

void PressWatch::reset() {
    hatX_ = hatY_ = 0;
    hatDir_ = 4;
    for (auto& t : triggers_) t.second.held = false;
}

}  // namespace padd
