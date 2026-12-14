// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/DockWake.h"

#include <linux/input.h>

#include "NanoRumbleRoute.h"

namespace padd {

namespace {

bool isHat(uint16_t type, uint16_t code) { return type == EV_ABS && code >= ABS_HAT0X && code <= ABS_HAT3Y; }

uint32_t slot(uint16_t type, uint16_t code) { return (static_cast<uint32_t>(type) << 16) | code; }

}  // namespace

bool DockWake::pending() const {
    for (const auto& kv : pushed_) {
        if (!kv.second.empty()) return true;
    }
    return false;
}

DockWake::Verdict DockWake::event(int pad, uint16_t type, uint16_t code, int32_t value, int64_t nowMs) {
    if (type == EV_SYN) return Verdict::Pass;   // the merger and the mirrors send a frame only on a change
    const bool tracked = type == EV_KEY || isHat(type, code);
    auto it = pushed_.find(pad);
    const bool pushedArmed = tracked && it != pushed_.end() && it->second.count(slot(type, code));
    if (armed_) {
        if (android::rumbleroute::isPadPress(type, code, value)) {
            pushed_[pad].insert(slot(type, code));
            return gap_.press(true, nowMs) ? Verdict::Wake : Verdict::Drop;
        }
        // A release of a key or hat pushed before the sleep reaches the game, so nothing stays held.
        const bool release = (type == EV_KEY && value == 0) || (isHat(type, code) && value == 0);
        if (release && !pushedArmed) return Verdict::Pass;
        if (release) it->second.erase(slot(type, code));
        return Verdict::Drop;
    }
    if (!pushedArmed) return Verdict::Pass;
    // After the wake: the rest of a press that came while armed (its repeats, its release) is dropped;
    // a new press of it (a key down again, the hat pushed another way) is the game's.
    if (type == EV_KEY && value == 2) return Verdict::Drop;   // still held: its release is still to come
    it->second.erase(slot(type, code));
    if (it->second.empty()) pushed_.erase(it);
    return android::rumbleroute::isPadPress(type, code, value) ? Verdict::Pass : Verdict::Drop;
}

}  // namespace padd
