// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The two-finger tap's evdev decoding (core/TouchTap.h).

#include "core/TouchTap.h"

#include <linux/input.h>

#include <cstring>

#include "thimsy/padd_protocol.h"

namespace padd {

namespace {

double slopOf(const SourceCaps& caps, uint16_t axis) {
    auto it = caps.abs.find(axis);
    if (it == caps.abs.end()) return 1.0;
    return android::twofinger::slopUnits(it->second.min, it->second.max, it->second.resolution);
}

}  // namespace

bool isTouchscreenNode(const NodeClassInput& n) {
    if (n.isVirtual || n.bus == BUS_VIRTUAL) return false;
    if (n.phys.compare(0, std::strlen(thimsy::padd::kPhysPrefix), thimsy::padd::kPhysPrefix) == 0) return false;
    if (!n.props.count(INPUT_PROP_DIRECT) || !n.ev.count(EV_ABS)) return false;
    for (uint16_t a : {ABS_MT_SLOT, ABS_MT_TRACKING_ID, ABS_MT_POSITION_X, ABS_MT_POSITION_Y}) {
        if (!n.abs.count(a)) return false;
    }
    return !n.keys.count(BTN_SOUTH);   // a pad with a touch panel stays a pad (PadClass)
}

TouchTap::TouchTap(const SourceCaps& caps)
    : tap_(slopOf(caps, ABS_MT_POSITION_X), slopOf(caps, ABS_MT_POSITION_Y)) {}

int TouchTap::contacts() const {
    int n = 0;
    for (const auto& kv : seen_) n += kv.second.id >= 0;
    return n;
}

bool TouchTap::event(const SourceEvent& e) {
    if (e.type == EV_SYN && e.code == SYN_DROPPED) {
        dropped_ = true;
        tap_.cancel();
        return false;
    }
    if (e.type == EV_SYN && e.code == SYN_REPORT) {
        if (dropped_) {
            // The frames since the drop are lost: start from no contacts, the gesture spoilt, and
            // take the panel's slots again from the next frames.
            dropped_ = false;
            now_.clear();
            seen_.clear();
            slot_ = 0;
            return false;
        }
        return frame(e.timeNs / 1000000);
    }
    if (dropped_ || e.type != EV_ABS) return false;
    switch (e.code) {
        case ABS_MT_SLOT:
            slot_ = e.value;
            break;
        case ABS_MT_TRACKING_ID:
            now_[slot_].id = e.value < 0 ? -1 : e.value;
            break;
        case ABS_MT_POSITION_X:
            now_[slot_].x = e.value;
            break;
        case ABS_MT_POSITION_Y:
            now_[slot_].y = e.value;
            break;
        default:
            break;
    }
    return false;
}

// One frame, as Android's InputReader cuts it into MotionEvents: lifts first, then landings, then
// moves. A slot whose tracking id changed within the frame is a lift and a landing.
bool TouchTap::frame(int64_t tMs) {
    int down = contacts();
    bool tapped = false;
    for (const auto& kv : seen_) {
        if (kv.second.id < 0) continue;
        if (now_[kv.first].id != kv.second.id) {
            down--;
            tapped = tap_.up(kv.second.id, tMs, down) || tapped;
        }
    }
    for (const auto& kv : now_) {
        if (kv.second.id < 0) continue;
        auto it = seen_.find(kv.first);
        const bool fresh = it == seen_.end() || it->second.id != kv.second.id;
        Slot s = kv.second;
        if (fresh) {
            down++;
            tap_.down(s.id, s.x, s.y, tMs, down);
        } else if (s.x != it->second.x || s.y != it->second.y) {
            tap_.move(s.id, s.x, s.y);
        }
    }
    // now_ keeps every slot (a slot the frame did not touch keeps its contact and position, as evdev
    // sends only what changed); the next frame is compared with this one.
    seen_ = now_;
    return tapped;
}

}  // namespace padd
