// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Merger.h"

#include "core/TriggerGate.h"

#include <linux/input.h>

#include <algorithm>
#include <climits>
#include <iterator>

#include "core/PadSlots.h"

namespace padd {
namespace {

AbsInfo outRange(int32_t min, int32_t max) {
    AbsInfo a;
    a.min = min;
    a.max = max;
    return a;
}

bool isTriggerOut(uint16_t code) { return code == ABS_Z || code == ABS_RZ; }

const uint16_t kStandardButtons[] = {BTN_SOUTH,  BTN_EAST,  BTN_NORTH, BTN_WEST,   BTN_TL,
                                     BTN_TR,     BTN_TL2,   BTN_TR2,   BTN_SELECT, BTN_START,
                                     BTN_MODE,   BTN_THUMBL, BTN_THUMBR};

// The buttons of a pad that only has a joystick's codes, from BTN_TRIGGER (0x120) up: the order of the common
// USB pads (0079:0006 and its like: top, right, bottom, left, L1, R1, L2, R2, Select, Start, L3, R3).
// *(guess for any one pad: only one named in Devices to Capture comes here; docs/linux/controls.md C-14)*
const uint16_t kJoystickOrder[] = {BTN_NORTH, BTN_EAST, BTN_SOUTH,  BTN_WEST,  BTN_TL,     BTN_TR,
                                   BTN_TL2,   BTN_TR2,  BTN_SELECT, BTN_START, BTN_THUMBL, BTN_THUMBR};

int inputSourceOf(const PadSpec& spec) {
    for (size_t i = 0; i < spec.sources.size(); ++i) {
        if (spec.sources[i].role != Role::Rumble) return static_cast<int>(i);
    }
    return -1;
}

}  // namespace

bool isFaceButton(uint16_t code) {
    return code == BTN_SOUTH || code == BTN_EAST || code == BTN_NORTH || code == BTN_WEST;
}

uint16_t swappedFace(uint16_t code) {
    switch (code) {
        case BTN_SOUTH: return BTN_EAST;
        case BTN_EAST: return BTN_SOUTH;
        case BTN_NORTH: return BTN_WEST;
        case BTN_WEST: return BTN_NORTH;
        default: return code;
    }
}

Layout computeLayout(const PadSpec& spec, const std::vector<std::optional<SourceCaps>>& caps, bool mergeRoom) {
    Layout l;
    l.padAbs[ABS_X] = outRange(kStickMin, kStickMax);
    l.padAbs[ABS_Y] = outRange(kStickMin, kStickMax);
    bool hat = false;
    auto addTarget = [&](const Target& t) {
        switch (t.kind) {
            case TargetKind::PadKey: l.padKeys.insert(t.code); break;
            case TargetKind::KeysKey: l.keysKeys.insert(t.code); break;
            case TargetKind::Hat: hat = true; break;
        }
    };
    for (const ButtonMap& b : spec.buttons) addTarget(b.to);
    if (spec.passThrough) {
        int s = inputSourceOf(spec);
        const SourceCaps* c = (s >= 0 && s < static_cast<int>(caps.size()) && caps[s]) ? &*caps[s] : nullptr;
        if (c) {
            for (uint16_t k : c->keys) addTarget(targetFor(k));
            if (c->abs.count(ABS_HAT0X) || c->abs.count(ABS_HAT0Y)) hat = true;
        } else {
            for (uint16_t k : kStandardButtons) l.padKeys.insert(k);
            hat = true;
        }
    }
    for (const AxisMap& a : spec.axes) {
        l.padAbs[a.to] = a.trigger ? outRange(kTriggerMin, kTriggerMax) : outRange(kStickMin, kStickMax);
    }
    l.ff = spec.rumbleSource >= 0;
    if (mergeRoom) {
        // Room for external pads (player slots): uinput cannot add capabilities once the
        // device stands, so the pad has the standard set from the start, as gammapad's virtual pad
        // has. An analog trigger of a member becomes TL2/TR2 at half travel unless device.json
        // gives the pad trigger axes (mergedRoutes).
        for (uint16_t k : kStandardButtons) l.padKeys.insert(k);
        if (!l.padAbs.count(ABS_RX)) l.padAbs[ABS_RX] = outRange(kStickMin, kStickMax);
        if (!l.padAbs.count(ABS_RY)) l.padAbs[ABS_RY] = outRange(kStickMin, kStickMax);
        hat = true;
        l.ff = true;
    }
    if (hat) {
        l.padAbs[ABS_HAT0X] = outRange(kHatMin, kHatMax);
        l.padAbs[ABS_HAT0Y] = outRange(kHatMin, kHatMax);
    }
    return l;
}

MergedRoutes mergedRoutes(const SourceCaps& caps, const Layout& layout, int source, android::bmap::PadCodes codes) {
    namespace bmap = android::bmap;
    MergedRoutes r;
    const auto firstPad = caps.keys.lower_bound(BTN_GAMEPAD);
    const bool joystick = firstPad == caps.keys.end() || *firstPad > BTN_THUMBR;
    for (uint16_t k : caps.keys) {
        if (k >= BTN_DPAD_UP && k <= BTN_DPAD_RIGHT) {
            r.buttons.push_back({k, Target{TargetKind::Hat, k}});
            continue;
        }
        // By position (OA-76 Q10): the gamepad.rst code of the button's place on this pad.
        uint16_t to = k;
        const bmap::Phys p = bmap::physOf(codes, k);
        const int standard = p == bmap::Phys::kCount ? -1 : bmap::standardEvdevOf(p);
        if (standard >= 0) {
            to = static_cast<uint16_t>(standard);
        } else if (codes != bmap::PadCodes::Standard && bmap::standardPhysOf(k) != bmap::Phys::kCount) {
            continue;  // gamepad.rst's code for a place this pad has elsewhere: 317 is a HORIPAD S's Capture, not L3
        } else if (joystick && k >= BTN_JOYSTICK && k < BTN_JOYSTICK + std::size(kJoystickOrder)) {
            to = kJoystickOrder[k - BTN_JOYSTICK];
        } else if (k == KEY_BACK) {
            to = BTN_SELECT;
        } else if (k == KEY_HOMEPAGE) {
            to = BTN_MODE;
        }
        if (layout.padKeys.count(to)) r.buttons.push_back({k, Target{TargetKind::PadKey, to}});
    }
    auto stick = [&](uint16_t from, uint16_t to) {
        if (!caps.abs.count(from) || !layout.padAbs.count(to)) return;
        AxisMap a;
        a.source = source;
        a.code = from;
        a.to = to;
        r.axes.push_back(a);
    };
    stick(ABS_X, ABS_X);
    stick(ABS_Y, ABS_Y);
    // A pad in DirectInput's order has its right stick on ABS_Z and ABS_RZ, whatever else it has. With ABS_RX and
    // ABS_RY too it has a DualShock 4's own report, and those are its triggers; one of them alone (a Saitek
    // Cyborg's fifth axis) is neither a stick nor a trigger of one side.
    const bool directInput = codes == bmap::PadCodes::DirectInput && caps.abs.count(ABS_Z) && caps.abs.count(ABS_RZ);
    const bool dualShock4 = directInput && caps.abs.count(ABS_RX) && caps.abs.count(ABS_RY);
    const bool rightStickRxRy = caps.abs.count(ABS_RX) > 0 && !directInput;
    if (rightStickRxRy) {
        stick(ABS_RX, ABS_RX);
        stick(ABS_RY, ABS_RY);
    } else if (caps.abs.count(ABS_Z) && caps.abs.count(ABS_RZ)) {
        stick(ABS_Z, ABS_RX);
        stick(ABS_RZ, ABS_RY);
    }
    // The triggers: left, then right.
    const uint16_t left = dualShock4 ? ABS_RX : rightStickRxRy ? ABS_Z : ABS_BRAKE;
    const uint16_t right = dualShock4 ? ABS_RY : rightStickRxRy ? ABS_RZ : ABS_GAS;
    auto trigger = [&](uint16_t from, uint16_t axisTo, uint16_t keyTo) {
        if (!caps.abs.count(from)) {
            if (!layout.padAbs.count(axisTo)) return;
            for (const auto& b : r.buttons) {
                if (b.second.kind == TargetKind::PadKey && b.second.code == keyTo) r.triggerAxes.push_back({b.first, axisTo});
            }
            return;
        }
        if (layout.padAbs.count(axisTo)) {
            AxisMap a;
            a.source = source;
            a.code = from;
            a.to = axisTo;
            a.trigger = true;
            r.axes.push_back(a);
        } else if (layout.padKeys.count(keyTo)) {
            r.triggerKeys.push_back({from, keyTo});
        }
    };
    trigger(left, ABS_Z, BTN_TL2);
    trigger(right, ABS_RZ, BTN_TR2);
    r.hat = caps.abs.count(ABS_HAT0X) && caps.abs.count(ABS_HAT0Y) && layout.padAbs.count(ABS_HAT0X);
    return r;
}

Merger::Merger(const PadSpec& spec, const std::vector<std::optional<SourceCaps>>& caps, bool mergeRoom)
    : spec_(spec), layout_(computeLayout(spec, caps, mergeRoom)), mergeRoom_(mergeRoom) {
    init(caps, true);
}

Merger::Merger(const Layout& layout) : layout_(layout), mergeRoom_(true) {
    layout_.keysKeys.clear();
    init({}, false);
}

void Merger::init(const std::vector<std::optional<SourceCaps>>& caps, bool gate) {
    for (uint16_t k : layout_.padKeys) slots_.push_back({Dev::Pad, EV_KEY, k, 0});
    for (const auto& a : layout_.padAbs) {
        int32_t rest = isTriggerOut(a.first) ? kTriggerMin : 0;
        slots_.push_back({Dev::Pad, EV_ABS, a.first, rest});
    }
    for (uint16_t k : layout_.keysKeys) slots_.push_back({Dev::Keys, EV_KEY, k, 0});
    for (size_t i = 0; i < slots_.size(); ++i) slotIndex_[{slots_[i].type, slots_[i].code}] = i;

    for (const ButtonMap& b : spec_.buttons) buttonRoutes_[{b.source, b.code}].push_back(b.to);
    for (const AxisMap& a : spec_.axes) {
        Axis ax;
        ax.map = a;
        const AbsInfo* node = nullptr;
        if (a.source < static_cast<int>(caps.size()) && caps[a.source]) {
            auto it = caps[a.source]->abs.find(a.code);
            if (it != caps[a.source]->abs.end()) node = &it->second;
        }
        ax.range = resolveRange(a.cal, node, a.invert, a.trigger);
        axes_.push_back(ax);
    }
    rebuildAxisRoutes();
    faceLayout_ = android::dpadaxis::facesOf(spec_.faceLayout);
    if (spec_.passThrough) passSource_ = inputSourceOf(spec_);

    sourceCount_ = specSources();
    pending_.resize(sourceCount_);
    dropping_.assign(sourceCount_, false);
    needsSync_.assign(sourceCount_, false);
    shownLive_ = neutral();
    shownTap_ = neutral();
    pressTagLive_.assign(slots_.size(), 0);
    pressTagTap_.assign(slots_.size(), 0);

    // The output stage sees the pad's own keys and axes (Thimsy Gamepad's codes are gamepad.rst's and
    // its axes already at their positions: its triggers are ABS_Z and ABS_RZ).
    std::map<uint16_t, XformAxis> axes;
    for (const auto& a : layout_.padAbs) {
        XformAxis x;
        x.min = a.second.min;
        x.max = a.second.max;
        x.trigger = isTriggerOut(a.first);
        x.rest = x.trigger ? kTriggerMin : 0;
        axes[a.first] = x;
    }
    xform_.setDevice(layout_.padKeys, axes, android::bmap::PadCodes::Standard);
    // The trigger gate over the output axes. hasKey is false on purpose: BTN_TL2/BTN_TR2 in
    // the layout (merge room declares them) is not driven by a trigger axis, so the synthetic
    // key is what fires the L2/R2 hotkeys from one; physicalKeys() unions it with a real key.
    gate_.reset(new TriggerGate());
    TriggerSide sides[2];
    const uint16_t axisCode[2] = {ABS_Z, ABS_RZ};
    const uint16_t keyCode[2] = {BTN_TL2, BTN_TR2};
    for (int t = 0; t < 2; ++t) {
        sides[t].present = gate && layout_.padAbs.count(axisCode[t]) > 0;
        sides[t].keyCode = keyCode[t];
    }
    gate_->configure(sides[0], sides[1]);
}

Merger::~Merger() = default;

void Merger::rebuildAxisRoutes() {
    axisRoutes_.clear();
    outputs_.clear();
    for (size_t i = 0; i < axes_.size(); ++i) {
        axisRoutes_[{axes_[i].map.source, axes_[i].map.code}].push_back(i);
        auto it = slotIndex_.find({EV_ABS, axes_[i].map.to});
        if (it != slotIndex_.end()) outputs_[it->second].push_back(i);
    }
}

int32_t Merger::axisOut(const Axis& a) const {
    int32_t out = a.map.trigger ? scaleTrigger(a.range, *a.raw) : scaleStick(a.range, *a.raw);
    // The user calibration (cal_axis<N>): the built-in sticks only, and not while the wizard runs.
    if (!userCal_.empty() && !a.map.trigger && !calibrating_ && a.map.source < specSources()) {
        auto c = userCal_.find(a.map.to);
        if (c != userCal_.end()) out = android::padxform::applyUserCal(c->second, out);
    }
    return out;
}

void Merger::moveAxis(Axis* a, int32_t raw) {
    a->raw = raw;
    const int32_t out = axisOut(*a);
    if (!android::padslots::axisPast(out, a->from, a->map.trigger ? kTriggerMax : kStickMax)) return;
    a->from = out;
    a->moved = ++moves_;
}

std::vector<int32_t> Merger::neutral() const {
    std::vector<int32_t> v;
    v.reserve(slots_.size());
    for (const Slot& s : slots_) v.push_back(s.neutral);
    return v;
}

std::vector<Target> Merger::routesOf(const Input& in) const {
    auto it = buttonRoutes_.find(in);
    if (it != buttonRoutes_.end()) return it->second;
    if (passSource_ >= 0 && in.first == passSource_) {
        Target t = targetFor(in.second);
        bool present = t.kind == TargetKind::Hat ? slotIndex_.count({EV_ABS, ABS_HAT0X}) > 0
                                                 : slotIndex_.count({EV_KEY, t.code}) > 0;
        if (present) return {t};
    }
    return {};
}

bool Merger::routed(const Input& in) const { return !routesOf(in).empty(); }

void Merger::apply(const SourceEvent& ev) {
    if (ev.type == EV_KEY) {
        Input in{ev.source, ev.code};
        if (!routed(in)) return;
        if (ev.value == 1) {
            held_.insert(in);
        } else if (ev.value == 0) {
            held_.erase(in);
            suppressed_.erase(in);
            adopted_.erase(in);
        }
        // 2 is autorepeat: the held state already says it.
    } else if (ev.type == EV_ABS) {
        auto it = axisRoutes_.find({ev.source, ev.code});
        if (it != axisRoutes_.end()) {
            for (size_t i : it->second) moveAxis(&axes_[i], ev.value);
        }
        if (ev.source == passSource_ && (ev.code == ABS_HAT0X || ev.code == ABS_HAT0Y) &&
            slotIndex_.count({EV_ABS, ev.code})) {
            const int32_t dir = std::max(-1, std::min(1, ev.value));
            passHat_[ev.code] = dir;
            auto off = passHatOff_.find(ev.code);
            if (off != passHatOff_.end() && off->second != dir) passHatOff_.erase(off);
        }
        if (Member* m = memberAt(ev.source)) {
            if (m->hatRouted && (ev.code == ABS_HAT0X || ev.code == ABS_HAT0Y)) {
                m->hat[ev.code] = std::max(-1, std::min(1, ev.value));
            }
            // An analog trigger played as a key: a press at kTriggerPress, a release below
            // kTriggerRelease, held and suppressed like any button (its input code is above KEY_MAX).
            for (TriggerKey& t : m->triggers) {
                if (t.abs != ev.code) continue;
                const int32_t v = scaleTrigger(t.range, ev.value);
                const Input in{ev.source, static_cast<uint16_t>(kTriggerKeyBase + t.abs)};
                const bool down = nanotrig::pressed(t.down, v, kTriggerPress, kTriggerRelease);
                if (down == t.down) continue;
                t.down = down;
                if (down) {
                    held_.insert(in);
                } else {
                    held_.erase(in);
                    suppressed_.erase(in);
                    adopted_.erase(in);
                }
            }
        }
    }
}

// Which way each pad's d-pad points: by its own buttons that count (left with right is neither), else by its
// hat. The built-in controls are one pad, whichever of device.json's sources they are on.
void Merger::noteDpads() {
    std::vector<unsigned> held(members_.size() + 1, 0u);  // the built-in controls, then each member's place
    for (const Input& in : held_) {
        if (suppressed_.count(in)) continue;
        const size_t pad = in.first < specSources() ? 0 : static_cast<size_t>(in.first - specSources()) + 1;
        for (const Target& t : routesOf(in)) {
            if (t.kind == TargetKind::Hat) held[pad] |= 1u << (t.code - BTN_DPAD_UP);
        }
    }
    auto move = [this](Dpad* d, int32_t dir) {
        if (dir == d->dir) return;
        d->dir = dir;
        d->moved = ++moves_;
    };
    auto note = [&move](unsigned keys, const std::map<uint16_t, int32_t>& hat, const std::map<uint16_t, int32_t>& off,
                        Dpad* dpad) {
        auto down = [keys](int code) { return static_cast<int32_t>((keys >> (code - BTN_DPAD_UP)) & 1u); };
        const int32_t byKeys[2] = {down(BTN_DPAD_RIGHT) - down(BTN_DPAD_LEFT), down(BTN_DPAD_DOWN) - down(BTN_DPAD_UP)};
        const uint16_t axis[2] = {ABS_HAT0X, ABS_HAT0Y};
        for (int i = 0; i < 2; ++i) {
            int32_t dir = byKeys[i];
            auto h = hat.find(axis[i]);
            if (dir == 0 && h != hat.end() && !off.count(axis[i])) dir = h->second;
            move(&dpad[i], dir);
        }
    };
    const std::map<uint16_t, int32_t> none;
    note(held[0], passHat_, passHatOff_, dpad_);
    for (size_t k = 0; k < members_.size(); ++k) {
        if (members_[k].used) note(held[k + 1], members_[k].hat, none, members_[k].dpad);
    }
    if (dpadAxis_ != android::dpadaxis::Mode::Both) return;
    int32_t dir[2] = {0, 0};
    std::set<uint16_t> seen;  // one button on two nodes is one direction
    for (const Input& in : held_) {
        if (in.first >= specSources() || suppressed_.count(in)) continue;
        for (const Target& t : routesOf(in)) {
            int x = 0, y = 0;
            if (t.kind != TargetKind::PadKey || !android::dpadaxis::faceDirection(t.code, faceLayout_, &x, &y)) continue;
            if (!seen.insert(t.code).second) continue;
            dir[0] += x;
            dir[1] += y;
        }
    }
    move(&faces_[0], dir[0]);
    move(&faces_[1], dir[1]);
}

int32_t Merger::builtInDir(int i) const {
    const int32_t dir = dpad_[i].dir;
    if (dir == 0 || withheld_.empty()) return dir;
    const uint16_t code = i == 0 ? (dir < 0 ? BTN_DPAD_LEFT : BTN_DPAD_RIGHT) : (dir < 0 ? BTN_DPAD_UP : BTN_DPAD_DOWN);
    return withheld_.count(code) ? 0 : dir;
}

const Merger::Axis* Merger::bestAxis(const std::vector<size_t>& of, int32_t* value) const {
    // Where several pads drive one output, the one moved last wins, among those off their rest while there is
    // one (axisWins, gammapad's rule: player_slots_plan.md 7.4): a pad let go never holds back another's
    // stick, and one that lies idle, its stick resting a little off the middle, never takes it.
    const Axis* best = nullptr;
    for (size_t i : of) {
        const Axis& a = axes_[i];
        if (!a.raw) continue;
        const int32_t out = axisOut(a);
        if (best && !android::padslots::axisWins(out, a.moved, *value, best->moved,
                                                 a.map.trigger ? kTriggerMax : kStickMax)) {
            continue;
        }
        best = &a;
        *value = out;
    }
    return best;
}

android::padxform::Oriented Merger::orientedSticks() const {
    using android::dpadaxis::Mode;
    android::padxform::Oriented o;
    if (!oriented()) return o;
    // By the axis: a real stick there, a merged pad's or the device's own, keeps it when it moved last.
    auto push = [this](uint16_t abs, int32_t dir, uint64_t moved) {
        if (dir == 0) return 0;
        auto slot = slotIndex_.find({EV_ABS, abs});
        if (slot == slotIndex_.end()) return 0;
        auto of = outputs_.find(slot->second);
        int32_t value = 0;
        const Axis* a = of == outputs_.end() ? nullptr : bestAxis(of->second, &value);
        const bool wins = !a || android::padslots::axisWins(dir * kStickMax, moved, value, a->moved, kStickMax);
        return wins ? static_cast<int>(dir) : 0;
    };
    const bool right = dpadAxis_ == Mode::Right;
    int* const pad[2] = {right ? &o.rx : &o.x, right ? &o.ry : &o.y};
    const uint16_t abs[2] = {static_cast<uint16_t>(right ? ABS_RX : ABS_X), static_cast<uint16_t>(right ? ABS_RY : ABS_Y)};
    for (int i = 0; i < 2 && !dpadChord_.blocked(); ++i) *pad[i] = push(abs[i], builtInDir(i), dpad_[i].moved);
    if (dpadAxis_ == Mode::Both) {
        // A face button the hotkey layer (or a button action) keeps is no direction either.
        auto face = [this](int i) {
            const int32_t dir = faces_[i].dir;
            const uint16_t code = static_cast<uint16_t>(android::dpadaxis::faceAt(faceLayout_, i == 1, dir));
            return dir != 0 && withheld_.count(code) ? 0 : dir;
        };
        o.rx = push(ABS_RX, face(0), faces_[0].moved);
        o.ry = push(ABS_RY, face(1), faces_[1].moved);
    }
    return o;
}

std::vector<int32_t> Merger::desired(std::vector<int>* tags) const {
    std::vector<int32_t> v = neutral();
    if (tags) tags->assign(slots_.size(), 0);
    auto set = [&](uint16_t type, uint16_t code, int32_t value) {
        auto it = slotIndex_.find({type, code});
        if (it != slotIndex_.end()) v[it->second] = value;
    };
    const bool byPrint = printed_ && !intercept_;  // Nano's menus read the tap by its tag
    for (const Input& in : held_) {
        if (suppressed_.count(in)) continue;
        for (const Target& t : routesOf(in)) {
            if (t.kind == TargetKind::Hat) continue;  // noteDpads
            if (t.kind == TargetKind::PadKey && faceIsStick(in.first, t.code)) continue;  // orientedSticks
            if (!(t.kind == TargetKind::PadKey && withheld_.count(t.code))) {
                const bool exchange = byPrint && in.first < specSources() &&
                                      (printedXy_ || t.code == BTN_SOUTH || t.code == BTN_EAST);
                const uint16_t code = exchange ? swappedFace(t.code) : t.code;
                set(EV_KEY, code, 1);
                // The face button's tag: a member's own, unless a built-in source holds the same button
                // too (held_ is ordered by source, and the members' indexes come last).
                if (tags && t.kind == TargetKind::PadKey && isFaceButton(code)) {
                    auto it = slotIndex_.find({EV_KEY, code});
                    if (it != slotIndex_.end() && (*tags)[it->second] == 0) {
                        const Member* m = memberAt(in.first);
                        (*tags)[it->second] = m ? m->tag : faceTag_;
                    }
                }
            }
        }
    }
    if (!intercept_) {
        for (uint16_t code : tapped_) set(EV_KEY, code, 1);
    }
    // The d-pad, across and down each by itself: of the pads that hold a direction, the last to have moved.
    // The built-in one is none while it is a stick (orientedSticks).
    for (int i = 0; i < 2; ++i) {
        const Dpad builtIn{oriented() ? 0 : builtInDir(i), dpad_[i].moved};
        const Dpad* best = &builtIn;
        for (const Member& m : members_) {
            const Dpad& d = m.dpad[i];
            if (android::padslots::axisWins(d.dir, d.moved, best->dir, best->moved, kHatMax)) best = &d;
        }
        set(EV_ABS, i == 0 ? ABS_HAT0X : ABS_HAT0Y, best->dir);
    }
    for (const auto& o : outputs_) {
        int32_t value = 0;
        if (bestAxis(o.second, &value)) v[o.first] = value;
    }
    for (size_t k = 0; k < members_.size(); ++k) {
        for (const auto& t : members_[k].triggerAxes) {
            const Input in{specSources() + static_cast<int>(k), t.first};
            const uint16_t key = t.second == ABS_Z ? BTN_TL2 : BTN_TR2;
            if (held_.count(in) && !suppressed_.count(in) && !withheld_.count(key)) set(EV_ABS, t.second, kTriggerMax);
        }
    }
    if (swap_) {
        // Pairwise, and only where the pad has both buttons of a pair.
        for (uint16_t a : {static_cast<uint16_t>(BTN_SOUTH), static_cast<uint16_t>(BTN_NORTH)}) {
            auto ia = slotIndex_.find({EV_KEY, a});
            auto ib = slotIndex_.find({EV_KEY, swappedFace(a)});
            if (ia != slotIndex_.end() && ib != slotIndex_.end()) {
                std::swap(v[ia->second], v[ib->second]);
                if (tags) std::swap((*tags)[ia->second], (*tags)[ib->second]);
            }
        }
    }
    return v;
}

std::set<uint16_t> Merger::physicalKeys() const {
    std::set<uint16_t> keys;
    for (int t = 0; t < 2; ++t) {
        if (gate_->syntheticDown(t)) keys.insert(gate_->keyCode(t));
    }
    for (const Input& in : held_) {
        if (adopted_.count(in)) continue;  // held when its pad came: no press the hook hears
        for (const Target& t : routesOf(in)) {
            if (t.kind == TargetKind::PadKey) keys.insert(t.code);
            if (dpadKeys_ && t.kind == TargetKind::Hat && in.first < specSources()) keys.insert(t.code);
        }
    }
    if (dpadKeys_) {
        for (const auto& h : passHat_) {
            if (h.second == 0) continue;
            const bool across = h.first == ABS_HAT0X;
            keys.insert(across ? (h.second < 0 ? BTN_DPAD_LEFT : BTN_DPAD_RIGHT)
                               : (h.second < 0 ? BTN_DPAD_UP : BTN_DPAD_DOWN));
        }
    }
    return keys;
}

void Merger::noteEdges() {
    std::set<uint16_t> now = physicalKeys();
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

void Merger::emitTo(const std::vector<int32_t>& target, const std::vector<int>* tags, bool tap,
                    std::vector<OutEvent>* out) {
    std::vector<int32_t>& shown = tap ? shownTap_ : shownLive_;
    std::vector<int>& pressTag = tap ? pressTagTap_ : pressTagLive_;
    bool padChanged = false, keysChanged = false;
    // Pad slots come before keyboard slots, so one pass keeps each device's events together.
    for (Dev dev : {Dev::Pad, Dev::Keys}) {
        for (size_t i = 0; i < slots_.size(); ++i) {
            if (slots_[i].dev != dev || shown[i] == target[i]) continue;
            shown[i] = target[i];
            if (faceTag_ != 0 && dev == Dev::Pad && slots_[i].type == EV_KEY && isFaceButton(slots_[i].code)) {
                // A press carries its source's tag; its release the tag it went down with.
                int tag = faceTag_;
                if (target[i] != 0) {
                    if (tags && (*tags)[i] != 0) tag = (*tags)[i];
                    pressTag[i] = tag;
                } else if (pressTag[i] != 0) {
                    tag = pressTag[i];
                    pressTag[i] = 0;
                }
                out->push_back({tap ? Dev::Tap : dev, EV_MSC, MSC_SERIAL, tag});
            }
            out->push_back({tap ? Dev::Tap : dev, slots_[i].type, slots_[i].code, target[i]});
            (dev == Dev::Pad ? padChanged : keysChanged) = true;
        }
        if (!tap && dev == Dev::Pad && padChanged) out->push_back({Dev::Pad, EV_SYN, SYN_REPORT, 0});
        if (!tap && dev == Dev::Keys && keysChanged) out->push_back({Dev::Keys, EV_SYN, SYN_REPORT, 0});
    }
    if (tap && (padChanged || keysChanged)) out->push_back({Dev::Tap, EV_SYN, SYN_REPORT, 0});
}

void Merger::gateUpdate(const std::vector<int32_t>& raw) {
    const uint16_t axisCode[2] = {ABS_Z, ABS_RZ};
    for (int t = 0; t < 2; ++t) {
        if (!gate_->present(t)) continue;
        auto it = slotIndex_.find({EV_ABS, axisCode[t]});
        if (it == slotIndex_.end()) continue;
        if (gateAdopt_[t]) {
            gateAdopt_[t] = false;
            gate_->adopt(t, raw[it->second]);
        } else {
            gate_->onAxis(t, raw[it->second], nullptr);
        }
    }
}

void Merger::gateApply(std::vector<int32_t>* target) const {
    const uint16_t axisCode[2] = {ABS_Z, ABS_RZ};
    for (int t = 0; t < 2; ++t) {
        // The chord has it, or the hook keeps its L2/R2 key (the synthetic one or a real
        // BTN_TL2/BTN_TR2) until let go: a chord press in the function button's own batch,
        // or a Custom Button Action's rule. Either way the game reads it at rest.
        if (!gate_->present(t)) continue;
        if (!gate_->blocked(t) && !withheld_.count(gate_->keyCode(t))) continue;
        auto it = slotIndex_.find({EV_ABS, axisCode[t]});
        if (it != slotIndex_.end()) (*target)[it->second] = slots_[it->second].neutral;
    }
}

void Merger::axesApply(std::vector<int32_t>* target) {
    static constexpr uint16_t kControls[3][2] = {{ABS_X, ABS_Y}, {ABS_RX, ABS_RY}, {ABS_HAT0X, ABS_HAT0Y}};
    for (int c = 0; c < 3; ++c) {
        int far = 0;
        for (uint16_t code : kControls[c]) {
            auto it = slotIndex_.find({EV_ABS, code});
            if (it == slotIndex_.end()) continue;
            const AbsInfo& range = layout_.padAbs.at(code);
            far = std::max(far, nanochord::deflection((*target)[it->second], slots_[it->second].neutral, range.min,
                                                      range.max));
        }
        chordAxes_[c].update(far);
        if (!chordAxes_[c].blocked()) continue;
        for (uint16_t code : kControls[c]) {
            auto it = slotIndex_.find({EV_ABS, code});
            if (it != slotIndex_.end()) (*target)[it->second] = slots_[it->second].neutral;
        }
    }
    dpadChord_.update(dpad_[0].dir != 0 || dpad_[1].dir != 0 ? 1000 : 0);
}

void Merger::setTapped(uint16_t code, bool down, std::vector<OutEvent>* out) {
    if (down ? intercept_ || !tapped_.insert(code).second : tapped_.erase(code) == 0) return;
    flush(out);
}

void Merger::flush(std::vector<OutEvent>* out) {
    noteDpads();  // behind a gate too, so the order they moved in is right as it opens
    if (gated_) return;  // the members' state is kept (held_, the axes) and shown as the gate opens
    std::vector<int> tags;
    std::vector<int32_t> target;
    if (gate_->present(0) || gate_->present(1)) {
        // The gate reads the raw outputs and its synthetic keys join this batch's edges, so
        // desired() runs again after noteEdges() for the withholding they brought.
        gateUpdate(desired());
        noteEdges();
        target = desired(&tags);
        gateApply(&target);
    } else {
        noteEdges();
        target = desired(&tags);
    }
    // The hook has heard the d-pad (noteEdges) before a chord holds it back here.
    if (!intercept_) axesApply(&target);
    xform_.setOriented(orientedSticks());
    if (xform_.active() && !calibrating_) transform(&target, &tags);
    for (size_t i : blockedSlots_) target[i] = slots_[i].neutral;
    emitTo(target, &tags, intercept_, out);
}

void Merger::transform(std::vector<int32_t>* v, std::vector<int>* tags) {
    std::set<uint16_t> keys;
    std::map<uint16_t, int32_t> axes;
    for (size_t i = 0; i < slots_.size(); ++i) {
        const Slot& s = slots_[i];
        if (s.dev != Dev::Pad) continue;
        if (s.type == EV_KEY) {
            if ((*v)[i] != 0) keys.insert(s.code);
        } else if (s.type == EV_ABS) {
            axes[s.code] = (*v)[i];
        }
    }
    std::map<uint16_t, uint16_t> origin;
    xform_.apply(&keys, &axes, nowNs_, &origin);
    const std::vector<int> before = *tags;
    for (size_t i = 0; i < slots_.size(); ++i) {
        const Slot& s = slots_[i];
        if (s.dev != Dev::Pad) continue;
        if (s.type == EV_KEY) {
            (*v)[i] = keys.count(s.code) ? 1 : 0;
            // A face button carries the tag of the key it came from (0: the pad's own).
            int tag = 0;
            auto o = (*v)[i] && isFaceButton(s.code) ? origin.find(s.code) : origin.end();
            if (o != origin.end()) {
                auto from = slotIndex_.find({EV_KEY, o->second});
                if (from != slotIndex_.end()) tag = before[from->second];
            }
            (*tags)[i] = tag;
        } else if (s.type == EV_ABS) {
            auto a = axes.find(s.code);
            (*v)[i] = a == axes.end() ? s.neutral : a->second;
        }
    }
}

void Merger::suppressHeld() {
    for (const Input& in : held_) suppressed_.insert(in);
    // A hat goes on where it is, but not into a stick: what was held in the menu is no push in the game.
    if (dpadAxis_ != android::dpadaxis::Mode::Dpad) suppressPassHat();
}

void Merger::suppressPassHat() {
    for (const auto& h : passHat_) {
        if (h.second != 0) passHatOff_[h.first] = h.second;
    }
}

void Merger::process(const SourceEvent& ev, std::vector<OutEvent>* out) {
    if (!validSource(ev.source)) return;
    if (ev.source >= specSources() && !isMember(ev.source)) return;
    size_t s = static_cast<size_t>(ev.source);
    if (ev.type == EV_SYN && ev.code == SYN_DROPPED) {
        pending_[s].clear();
        dropping_[s] = true;
        return;
    }
    if (dropping_[s]) {
        if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
            dropping_[s] = false;
            needsSync_[s] = true;
        }
        return;
    }
    if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
        for (const SourceEvent& e : pending_[s]) apply(e);
        pending_[s].clear();
        if (ev.timeNs != 0) nowNs_ = ev.timeNs;
        flush(out);
        return;
    }
    if (ev.type == EV_KEY || ev.type == EV_ABS) pending_[s].push_back(ev);
}

bool Merger::needsSync(int source) const { return validSource(source) && needsSync_[source]; }

void Merger::syncSource(int source, const std::set<uint16_t>& keysDown,
                        const std::map<uint16_t, int32_t>& abs, std::vector<OutEvent>* out, bool adopt) {
    if (!validSource(source)) return;
    if (source >= specSources() && !isMember(source)) return;
    pending_[source].clear();
    dropping_[source] = false;
    needsSync_[source] = false;
    // A trigger played as a key is not among keysDown: its axis's value below says whether it is still held,
    // by the same two points as ever, so one held stays held, and stays suppressed or adopted if it was.
    for (auto it = held_.begin(); it != held_.end();) {
        if (it->first == source && it->second < kTriggerKeyBase && !keysDown.count(it->second)) {
            suppressed_.erase(*it);
            adopted_.erase(*it);
            it = held_.erase(it);
        } else {
            ++it;
        }
    }
    for (uint16_t code : keysDown) {
        Input in{source, code};
        if (routed(in)) held_.insert(in);
    }
    for (const auto& a : abs) apply({source, EV_ABS, a.first, a.second, 0});
    if (adopt && isMember(source)) {
        // A trigger axis held as the pad attaches counts as held from before (flush's
        // gateUpdate adopts it), where this member is the one driving that output.
        for (const Axis& a : axes_) {
            if (a.map.source != source || !a.raw) continue;
            if (a.map.to == ABS_Z) gateAdopt_[0] = true;
            if (a.map.to == ABS_RZ) gateAdopt_[1] = true;
        }
    }
    if (adopt) {
        // The pad's place changed with these held (merge turned on, a reassignment made with this pad
        // in the External Controllers sub-section): the device it left let them go, and they are no press here, to the
        // game or the hotkey layer, until they are released and pressed again. Axes go on as they are.
        for (const Input& in : held_) {
            if (in.first != source) continue;
            suppressed_.insert(in);
            adopted_.insert(in);
        }
    }
    flush(out);
}

void Merger::attachSource(int source, const SourceCaps& caps) {
    for (Axis& a : axes_) {
        if (a.map.source != source) continue;
        auto it = caps.abs.find(a.map.code);
        a.range = resolveRange(a.map.cal, it == caps.abs.end() ? nullptr : &it->second, a.map.invert,
                               a.map.trigger);
    }
}

void Merger::dropSource(int source, std::vector<OutEvent>* out, std::set<uint16_t>* gone) {
    if (!validSource(source)) return;
    pending_[source].clear();
    dropping_[source] = false;
    needsSync_[source] = false;
    for (auto it = held_.begin(); it != held_.end();) {
        if (it->first == source) {
            suppressed_.erase(*it);
            adopted_.erase(*it);
            it = held_.erase(it);
        } else {
            ++it;
        }
    }
    for (Axis& a : axes_) {
        if (a.map.source != source) continue;
        a.raw.reset();
        a.from = 0;
        a.moved = 0;
    }
    if (source == passSource_) {
        passHat_.clear();
        passHatOff_.clear();
    }
    if (Member* m = memberAt(source)) {
        m->hat.clear();
        for (TriggerKey& t : m->triggers) t.down = false;
    }
    if (gone) {
        // The source went, not its keys: the pad keys only it held leave the hook's view without a
        // release edge (no tap of a function button held as its pad went), and are reported here. The
        // gate first: a trigger axis that went with the source gives up its L2/R2 key too.
        gateUpdate(desired());
        const std::set<uint16_t> now = physicalKeys();
        for (uint16_t c : physical_) {
            if (now.count(c)) continue;
            gone->insert(c);
            withheld_.erase(c);
        }
        physical_ = now;
    }
    flush(out);
}

int Merger::memberCount() const {
    return static_cast<int>(std::count_if(members_.begin(), members_.end(), [](const Member& m) { return m.used; }));
}

int Merger::attachMember(const SourceCaps& caps, int faceTag, android::bmap::PadCodes codes) {
    if (!mergeRoom_) return -1;
    size_t k = 0;
    while (k < members_.size() && members_[k].used) ++k;
    if (k == members_.size()) {
        members_.emplace_back();
        sourceCount_ = specSources() + static_cast<int>(members_.size());
        pending_.resize(sourceCount_);
        dropping_.resize(sourceCount_, false);
        needsSync_.resize(sourceCount_, false);
    }
    const int m = specSources() + static_cast<int>(k);
    Member& member = members_[k];
    member = Member{};
    member.used = true;
    member.tag = faceTag;
    const MergedRoutes r = mergedRoutes(caps, layout_, m, codes);
    for (const auto& b : r.buttons) buttonRoutes_[{m, b.first}].push_back(b.second);
    for (const AxisMap& a : r.axes) {
        Axis ax;
        ax.map = a;
        auto it = caps.abs.find(a.code);
        ax.range = resolveRange(a.cal, it == caps.abs.end() ? nullptr : &it->second, a.invert, a.trigger);
        axes_.push_back(ax);
    }
    rebuildAxisRoutes();
    for (const auto& t : r.triggerKeys) {
        TriggerKey key;
        key.abs = t.first;
        auto it = caps.abs.find(t.first);
        key.range = resolveRange(Calibration{}, it == caps.abs.end() ? nullptr : &it->second, false, true);
        member.triggers.push_back(key);
        buttonRoutes_[{m, static_cast<uint16_t>(kTriggerKeyBase + t.first)}].push_back(
                Target{TargetKind::PadKey, t.second});
    }
    member.hatRouted = r.hat;
    member.triggerAxes = r.triggerAxes;
    pending_[m].clear();
    dropping_[m] = false;
    needsSync_[m] = false;
    return m;
}

void Merger::detachMember(int m, std::vector<OutEvent>* out, std::set<uint16_t>* gone) {
    if (!isMember(m)) return;
    dropSource(m, out, gone);  // what it held let go, its axes at rest, while its routes still say where
    for (auto it = buttonRoutes_.begin(); it != buttonRoutes_.end();) {
        it = it->first.first == m ? buttonRoutes_.erase(it) : std::next(it);
    }
    axes_.erase(std::remove_if(axes_.begin(), axes_.end(), [m](const Axis& a) { return a.map.source == m; }),
                axes_.end());
    rebuildAxisRoutes();
    members_[m - specSources()] = Member{};
}

void Merger::setGated(bool on, std::vector<OutEvent>* out) {
    if (on == gated_) return;
    if (on) {
        emitTo(neutral(), nullptr, intercept_, out);  // all released, centred
        gated_ = true;
        return;
    }
    gated_ = false;
    suppressHeld();
    xform_.reset();
    flush(out);  // axes where they are, held buttons not pressed
}

void Merger::setBlockedKeys(const std::set<uint16_t>& codes) {
    blockedSlots_.clear();
    for (size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].type == EV_KEY && codes.count(slots_[i].code)) blockedSlots_.push_back(i);
    }
}

void Merger::setIntercept(bool on, std::vector<OutEvent>* out) {
    if (on == intercept_) return;
    emitTo(neutral(), nullptr, intercept_, out);  // the stream being left: all released, centred
    intercept_ = on;
    tapped_.clear();
    for (nanochord::ChordAxis& c : chordAxes_) c.forget();
    dpadChord_.forget();
    suppressHeld();
    flush(out);  // the stream taking over: axes where they are, held buttons not pressed
}

void Merger::releaseHeld(std::vector<OutEvent>* out) {
    tapped_.clear();
    emitTo(neutral(), nullptr, intercept_, out);  // all released, centred
    suppressHeld();
    flush(out);  // axes where they are, held buttons not pressed
}

void Merger::setSwap(bool on, std::vector<OutEvent>* out) {
    if (on == swap_) return;
    swap_ = on;
    flush(out);
}

void Merger::setPrinted(bool on, bool xy, std::vector<OutEvent>* out) {
    xy = xy && on;
    if (on == printed_ && xy == printedXy_) return;
    printed_ = on;
    printedXy_ = xy;
    if (intercept_) return;  // the tap has them as before; the switch back suppresses what is held
    for (const Input& in : held_) {
        if (in.first >= specSources()) continue;
        for (const Target& t : routesOf(in)) {
            if (t.kind == TargetKind::PadKey && isFaceButton(t.code)) suppressed_.insert(in);
        }
    }
    flush(out);
}

void Merger::setDpadAxis(android::dpadaxis::Mode mode, std::vector<OutEvent>* out) {
    using android::dpadaxis::Mode;
    if (mode == dpadAxis_) return;
    const bool faces = mode == Mode::Both || dpadAxis_ == Mode::Both;
    dpadAxis_ = mode;
    faces_[0] = faces_[1] = Dpad{};
    if (intercept_) return;  // the tap has the real pad; the switch back suppresses what is held
    for (const Input& in : held_) {
        if (in.first >= specSources()) continue;
        for (const Target& t : routesOf(in)) {
            if (t.kind == TargetKind::Hat || (faces && t.kind == TargetKind::PadKey && isFaceButton(t.code))) {
                suppressed_.insert(in);
            }
        }
    }
    suppressPassHat();
    flush(out);
}

void Merger::setTriggerChord(bool on, std::vector<OutEvent>* out) {
    if (on == gate_->chord()) return;
    gate_->setChord(on, nullptr);
    // A trigger whose L2/R2 key the hook keeps was not the game's as the chord began: the chord's.
    for (int t = 0; on && t < 2; ++t) {
        if (gate_->present(t) && withheld_.count(gate_->keyCode(t))) gate_->claim(t);
    }
    for (nanochord::ChordAxis& c : chordAxes_) c.setChord(on);
    dpadChord_.setChord(on);
    flush(out);  // the axes it took go to rest, or come back, in one batch
}

void Merger::setXform(const android::padxform::Config& c, std::vector<OutEvent>* out) {
    const bool calChanged = !(userCal_ == c.userCal);
    userCal_ = c.userCal;
    const bool changed = xform_.setConfig(c);
    if (changed || calChanged) flush(out);
}

void Merger::setCalibrating(bool on, std::vector<OutEvent>* out) {
    if (on == calibrating_) return;
    calibrating_ = on;
    xform_.reset();
    flush(out);
}

void Merger::setFaceTag(int tag) {
    faceTag_ = tag;
    layout_.msc = tag != 0;
}

int32_t Merger::shown(uint16_t type, uint16_t code) const {
    auto it = slotIndex_.find({type, code});
    if (it == slotIndex_.end()) return INT32_MIN;
    return (intercept_ ? shownTap_ : shownLive_)[it->second];
}

}  // namespace padd
