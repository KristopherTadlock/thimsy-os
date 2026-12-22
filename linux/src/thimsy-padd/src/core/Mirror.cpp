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
    // The trigger gate: each side's primary axis as mergedRoutes picks it (ABS_Z/ABS_RZ when
    // the pad has ABS_RX, else ABS_BRAKE/ABS_GAS), and whether the pad has its key.
    const bool rx = caps_.abs.count(ABS_RX) > 0;
    const uint16_t primary[2] = {static_cast<uint16_t>(rx ? ABS_Z : ABS_BRAKE),
                                 static_cast<uint16_t>(rx ? ABS_RZ : ABS_GAS)};
    const uint16_t keyCode[2] = {BTN_TL2, BTN_TR2};
    TriggerSide sides[2];
    const uint16_t secondary[2] = {ABS_BRAKE, ABS_GAS};
    for (int t = 0; t < 2; ++t) {
        auto it = caps_.abs.find(primary[t]);
        if (it == caps_.abs.end()) {
            it = caps_.abs.find(secondary[t]);
            if (it == caps_.abs.end()) continue;
            triggerAxis_[t] = secondary[t];
        } else {
            triggerAxis_[t] = primary[t];
            // ABS_BRAKE/ABS_GAS beside ABS_Z/ABS_RZ; on a pad without ABS_RX they are the
            // primary axes themselves, with no other.
            auto it2 = secondary[t] != primary[t] ? caps_.abs.find(secondary[t]) : caps_.abs.end();
            if (it2 != caps_.abs.end()) {
                triggerAxis2_[t] = secondary[t];
                triggerRange2_[t] = resolveRange(Calibration{}, &it2->second, false, true);
            }
        }
        triggerRange_[t] = resolveRange(Calibration{}, &it->second, false, true);
        sides[t].present = true;
        sides[t].hasKey = caps_.keys.count(keyCode[t]) > 0;
        sides[t].keyCode = keyCode[t];
    }
    gate_.configure(sides[0], sides[1]);
    xform_.setDevice(caps_.keys, axes, codes_);
}

std::vector<int32_t> Mirror::neutral() const {
    std::vector<int32_t> v;
    v.reserve(slots_.size());
    for (const Slot& s : slots_) v.push_back(s.neutral);
    return v;
}

bool Mirror::triggerHeldBack(int t) const {
    return gate_.blocked(t) || withheld_.count(gate_.keyCode(t)) > 0;
}

int Mirror::triggerSideOf(uint16_t code) const {
    if (!isTriggerOf(code, caps_)) return -1;
    return (code == ABS_Z || code == ABS_BRAKE) ? 0 : 1;
}

void Mirror::triggerMoved(int t, uint16_t code, int32_t raw, bool adopt) {
    if (triggerAxis_[t] == code) triggerValue_[t] = scaleTrigger(triggerRange_[t], raw);
    else if (triggerAxis2_[t] == code) triggerValue2_[t] = scaleTrigger(triggerRange2_[t], raw);
    else return;
    const int v = std::max(triggerValue_[t], triggerValue2_[t]);
    if (adopt) gate_.adopt(t, v);
    else gate_.onAxis(t, v, nullptr);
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
        if (!caps_.abs.count(ev.code)) return;
        abs_[ev.code] = ev.value;
        const int t = triggerSideOf(ev.code);
        if (t >= 0) triggerMoved(t, ev.code, ev.value, false);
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
        if (it == slotIndex_.end()) continue;
        const int t = triggerSideOf(a.first);
        // A trigger the chord has reads at its rest value, in the pad's own range; so does one
        // whose L2/R2 key (real or synthetic) the hook keeps, until that key is let go: a
        // chord press that came in the same batch as the function button, or a Custom Button
        // Action's rule on L2/R2.
        v[it->second] = (t >= 0 && triggerHeldBack(t)) ? slots_[it->second].neutral : a.second;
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
    // A synthetic trigger key (core/TriggerGate.h): the hook's only, never a slot.
    for (int t = 0; t < 2; ++t) {
        if (gate_.syntheticDown(t)) now.insert(gate_.keyCode(t));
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
    for (int t = 0; t < 2; ++t) {
        // Held when the mirror takes the pad: held from before, unseen by the hook, as an
        // adopted key is. A resync's value is an ordinary move.
        bool moved = false;
        for (int axis : {triggerAxis_[t], triggerAxis2_[t]}) {
            if (axis < 0) continue;
            auto it = abs.find(static_cast<uint16_t>(axis));
            if (it == abs.end()) continue;
            if (axis == triggerAxis_[t]) triggerValue_[t] = scaleTrigger(triggerRange_[t], it->second);
            else triggerValue2_[t] = scaleTrigger(triggerRange2_[t], it->second);
            moved = true;
        }
        if (!moved) continue;
        const int v = std::max(triggerValue_[t], triggerValue2_[t]);
        if (adopt) gate_.adopt(t, v);
        else gate_.onAxis(t, v, nullptr);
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
    // The synthetic trigger keys are let go with the rest: noteEdges' difference is the
    // release the hook hears, so a lost pad never leaves L2/R2 held in Chords.
    gate_.releaseKeys(nullptr);
    for (int t = 0; t < 2; ++t) {
        triggerValue_[t] = triggerValue2_[t] = 0;
        gate_.onAxis(t, 0, nullptr);
    }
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

void Mirror::setTriggerChord(bool on, std::vector<OutEvent>* out) {
    if (on == gate_.chord()) return;
    gate_.setChord(on, nullptr);
    // A trigger whose L2/R2 key the hook keeps was not the game's as the chord began: the chord's.
    for (int t = 0; on && t < 2; ++t) {
        if (gate_.present(t) && withheld_.count(gate_.keyCode(t))) gate_.claim(t);
    }
    flush(out);  // the axes it took go to rest, or come back, in one batch
}

int32_t Mirror::shown(uint16_t type, uint16_t code) const {
    auto it = slotIndex_.find({type, code});
    if (it == slotIndex_.end()) return INT32_MIN;
    return (intercept_ ? shownTap_ : shownLive_)[it->second];
}

}  // namespace padd
