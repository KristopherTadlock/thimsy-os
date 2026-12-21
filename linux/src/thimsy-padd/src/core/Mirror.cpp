// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Mirror.h"

#include <linux/input.h>

#include <algorithm>

namespace padd {
namespace {

// A trigger of an external pad: ABS_GAS, ABS_BRAKE, and ABS_Z and ABS_RZ when the pad has ABS_RX.
bool isTriggerOf(uint16_t code, const SourceCaps& caps) {
    return code == ABS_GAS || code == ABS_BRAKE || ((code == ABS_Z || code == ABS_RZ) && caps.abs.count(ABS_RX) > 0);
}

}  // namespace

int32_t restValue(uint16_t code, const AbsInfo& a, const SourceCaps& caps) {
    if (code >= ABS_HAT0X && code <= ABS_HAT3Y) return std::max(a.min, std::min(a.max, 0));
    if (isTriggerOf(code, caps)) return a.min;
    int64_t sum = static_cast<int64_t>(a.min) + a.max + 1;
    return static_cast<int32_t>(sum >= 0 ? sum / 2 : -((-sum + 1) / 2));  // floor(sum / 2)
}

Mirror::Mirror(const SourceCaps& caps, int faceTag, android::bmap::PadCodes codes)
    : caps_(caps), faceTag_(faceTag), codes_(codes) {
    for (uint16_t k : caps_.keys) slots_.push_back({EV_KEY, k, 0});
    for (const auto& a : caps_.abs) slots_.push_back({EV_ABS, a.first, restValue(a.first, a.second, caps_)});
    for (size_t i = 0; i < slots_.size(); ++i) slotIndex_[{slots_[i].type, slots_[i].code}] = i;
    shownLive_ = neutral();
    shownTap_ = neutral();
    // The output stage reads the pad by position: its keys through its code family, its axes as
    // gammapad's space names them (core/Xform.h's positionalAxis).
    std::map<uint16_t, XformAxis> axes;
    for (const auto& a : caps_.abs) {
        XformAxis x;
        x.min = a.second.min;
        x.max = a.second.max;
        x.rest = restValue(a.first, a.second, caps_);
        x.trigger = isTriggerOf(a.first, caps_);
        x.rule = positionalAxis(a.first, caps_);
        axes[a.first] = x;
    }
    xform_.setDevice(caps_.keys, axes, codes_);
}

std::vector<int32_t> Mirror::neutral() const {
    std::vector<int32_t> v;
    v.reserve(slots_.size());
    for (const Slot& s : slots_) v.push_back(s.neutral);
    return v;
}

void Mirror::apply(const SourceEvent& ev) {
    if (ev.type == EV_KEY) {
        if (!caps_.keys.count(ev.code)) return;
        if (ev.value == 1) {
            held_.insert(ev.code);
        } else if (ev.value == 0) {
            held_.erase(ev.code);
            suppressed_.erase(ev.code);
            adopted_.erase(ev.code);
        }
        // 2 is autorepeat: the held state already says it.
    } else if (ev.type == EV_ABS) {
        if (caps_.abs.count(ev.code)) abs_[ev.code] = ev.value;
    }
}

std::vector<int32_t> Mirror::desired() const {
    std::vector<int32_t> v = neutral();
    for (uint16_t k : held_) {
        if (suppressed_.count(k) || withheld_.count(k)) continue;
        auto it = slotIndex_.find({EV_KEY, k});
        if (it != slotIndex_.end()) v[it->second] = 1;
    }
    for (const auto& a : abs_) {
        auto it = slotIndex_.find({EV_ABS, a.first});
        if (it != slotIndex_.end()) v[it->second] = a.second;
    }
    if (swap_) {
        // By position, in the pad's codes: bottom with right, top with left.
        namespace bmap = android::bmap;
        for (bmap::Phys p : {bmap::Phys::South, bmap::Phys::North}) {
            const int a = bmap::evdevOf(codes_, p);
            const int b = bmap::evdevOf(codes_, bmap::swappedPhys(p));
            if (a < 0 || b < 0) continue;
            auto ia = slotIndex_.find({EV_KEY, static_cast<uint16_t>(a)});
            auto ib = slotIndex_.find({EV_KEY, static_cast<uint16_t>(b)});
            if (ia != slotIndex_.end() && ib != slotIndex_.end()) std::swap(v[ia->second], v[ib->second]);
        }
    }
    return v;
}

void Mirror::noteEdges() {
    // The hook's view: what is held, less what was held when the mirror took the pad (adopted_).
    std::set<uint16_t> now;
    for (uint16_t c : held_) {
        if (!adopted_.count(c)) now.insert(c);
    }
    std::vector<KeyEdge> edges;
    for (uint16_t c : physical_) {
        if (!now.count(c)) edges.push_back({c, false});
    }
    for (uint16_t c : now) {
        if (!physical_.count(c)) edges.push_back({c, true});
    }
    physical_ = std::move(now);
    if (edges.empty()) return;
    std::set<uint16_t> keep = hook_ ? hook_(edges) : std::set<uint16_t>{};
    for (const KeyEdge& e : edges) {
        if (!e.down) {
            withheld_.erase(e.code);
        } else if (keep.count(e.code)) {
            withheld_.insert(e.code);
        }
    }
}

void Mirror::emitTo(const std::vector<int32_t>& target, bool tap, std::vector<OutEvent>* out) {
    std::vector<int32_t>& shown = tap ? shownTap_ : shownLive_;
    Dev dev = tap ? Dev::Tap : Dev::Pad;
    bool changed = false;
    for (size_t i = 0; i < slots_.size(); ++i) {
        if (shown[i] == target[i]) continue;
        shown[i] = target[i];
        if (faceTag_ != 0 && slots_[i].type == EV_KEY && android::bmap::isFaceCode(codes_, slots_[i].code)) {
            out->push_back({dev, EV_MSC, MSC_SERIAL, faceTag_});
        }
        out->push_back({dev, slots_[i].type, slots_[i].code, target[i]});
        changed = true;
    }
    if (changed) out->push_back({dev, EV_SYN, SYN_REPORT, 0});
}

void Mirror::flush(std::vector<OutEvent>* out) {
    noteEdges();
    std::vector<int32_t> target = desired();
    if (xform_.active()) transform(&target);
    emitTo(target, intercept_, out);
}

void Mirror::transform(std::vector<int32_t>* v) {
    std::set<uint16_t> keys;
    std::map<uint16_t, int32_t> axes;
    for (size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].type == EV_KEY) {
            if ((*v)[i] != 0) keys.insert(slots_[i].code);
        } else {
            axes[slots_[i].code] = (*v)[i];
        }
    }
    xform_.apply(&keys, &axes, nowNs_);
    for (size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].type == EV_KEY) {
            (*v)[i] = keys.count(slots_[i].code) ? 1 : 0;
        } else {
            auto a = axes.find(slots_[i].code);
            (*v)[i] = a == axes.end() ? slots_[i].neutral : a->second;
        }
    }
}

void Mirror::setXform(const android::padxform::Config& c, std::vector<OutEvent>* out) {
    if (xform_.setConfig(c)) flush(out);
}

void Mirror::process(const SourceEvent& ev, std::vector<OutEvent>* out) {
    if (ev.type == EV_SYN && ev.code == SYN_DROPPED) {
        pending_.clear();
        dropping_ = true;
        return;
    }
    if (dropping_) {
        if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
            dropping_ = false;
            needsSync_ = true;
        }
        return;
    }
    if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
        for (const SourceEvent& e : pending_) apply(e);
        pending_.clear();
        if (ev.timeNs != 0) nowNs_ = ev.timeNs;
        flush(out);
        return;
    }
    if (ev.type == EV_KEY || ev.type == EV_ABS) pending_.push_back(ev);
}

void Mirror::sync(const std::set<uint16_t>& keysDown, const std::map<uint16_t, int32_t>& abs,
                  std::vector<OutEvent>* out, bool adopt) {
    pending_.clear();
    dropping_ = false;
    needsSync_ = false;
    for (auto it = held_.begin(); it != held_.end();) {
        if (!keysDown.count(*it)) {
            suppressed_.erase(*it);
            adopted_.erase(*it);
            it = held_.erase(it);
        } else {
            ++it;
        }
    }
    for (uint16_t k : keysDown) {
        if (caps_.keys.count(k)) held_.insert(k);
    }
    for (const auto& a : abs) {
        if (caps_.abs.count(a.first)) abs_[a.first] = a.second;
    }
    if (adopt) {
        // The pad's place changed with these held (an unmerge, a reassignment, the Merge Controllers row
        // pressed on this pad): the device it left let them go, and they are no press here, to the
        // game or the hotkey layer, until they are released and pressed again. Axes go on as they are.
        for (uint16_t k : held_) {
            suppressed_.insert(k);
            adopted_.insert(k);
        }
    }
    flush(out);
}

void Mirror::drop(std::vector<OutEvent>* out) {
    pending_.clear();
    dropping_ = false;
    needsSync_ = false;
    held_.clear();
    suppressed_.clear();
    adopted_.clear();
    abs_.clear();
    flush(out);
}

void Mirror::setIntercept(bool on, std::vector<OutEvent>* out) {
    if (on == intercept_) return;
    emitTo(neutral(), intercept_, out);  // the stream being left: all released, at rest
    intercept_ = on;
    for (uint16_t k : held_) suppressed_.insert(k);
    flush(out);  // the stream taking over: axes where they are, held buttons not pressed
}

void Mirror::releaseHeld(std::vector<OutEvent>* out) {
    emitTo(neutral(), intercept_, out);  // all released, at rest
    for (uint16_t k : held_) suppressed_.insert(k);
    flush(out);  // axes where they are, held buttons not pressed
}

void Mirror::setSwap(bool on, std::vector<OutEvent>* out) {
    if (on == swap_) return;
    swap_ = on;
    flush(out);
}

int32_t Mirror::shown(uint16_t type, uint16_t code) const {
    auto it = slotIndex_.find({type, code});
    if (it == slotIndex_.end()) return INT32_MIN;
    return (intercept_ ? shownTap_ : shownLive_)[it->second];
}

}  // namespace padd
