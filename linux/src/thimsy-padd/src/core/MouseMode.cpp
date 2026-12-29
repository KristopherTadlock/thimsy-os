// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/MouseMode.h"

#include <linux/input.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <iterator>

#include "thimsy/padd_protocol.h"

namespace padd {

namespace {

namespace pp = thimsy::padd;

int intIn(const std::string& v, int lo, int hi, int dflt) {
    if (v.empty()) return dflt;
    char* end = nullptr;
    errno = 0;
    const long n = std::strtol(v.c_str(), &end, 10);
    if (errno != 0 || end == v.c_str() || *end != '\0' || n < lo || n > hi) return dflt;
    return static_cast<int>(n);
}

// What a face button holds down, by its position: the bottom one the left mouse button, the top one the right,
// the right one Back. gammapad's own numbers name the top button BTN_Y and the left one BTN_X; in
// gamepad.rst's, which Thimsy Gamepad has, they are BTN_NORTH and BTN_WEST (nano/NanoPadTransform.h).
struct Held {
    Dev dev;
    uint16_t code;  // 0: nothing
};
Held heldBy(uint16_t key) {
    switch (key) {
        case BTN_SOUTH: return {Dev::Mouse, BTN_LEFT};
        case BTN_NORTH: return {Dev::Mouse, BTN_RIGHT};
        case BTN_EAST: return {Dev::Keys, KEY_BACK};
        default: return {Dev::Mouse, 0};
    }
}
constexpr uint16_t kBoostKey = BTN_WEST;  // the left face button

// Held together they open RetroArch's menu, which reads them from the pad (gammapad: TriggerGate.h kMenuButtons).
constexpr uint16_t kMenuButtons[] = {BTN_TL, BTN_TR, BTN_START, BTN_SELECT};

void send(const Held& h, int32_t value, std::vector<OutEvent>* out) {
    out->push_back(OutEvent{h.dev, EV_KEY, h.code, value});
    out->push_back(OutEvent{h.dev, EV_SYN, SYN_REPORT, 0});
}

}  // namespace

MouseConfig mouseConfigFrom(const std::function<std::string(const std::string&)>& get) {
    MouseConfig c;
    c.stickSpeed = intIn(get(pp::kMouseStickSpeedKey), 1, 100, c.stickSpeed);
    c.dpadSpeed = intIn(get(pp::kMouseDpadSpeedKey), 1, 100, c.dpadSpeed);
    c.boost = intIn(get(pp::kMouseBoostKey), 10, 100, c.boost);
    c.scrollSpeed = intIn(get(pp::kMouseScrollSpeedKey), 1, 100, c.scrollSpeed);
    return c;
}

bool mouseWanted(const std::string& value) { return value == "1" || value == "true"; }

void MouseMode::configure(const Layout& layout, int back) {
    axes_.clear();
    keys_ = layout.padKeys;
    if (back >= 0) keys_.erase(static_cast<uint16_t>(back));
    for (const auto& [code, info] : layout.padAbs) {
        Axis x;
        x.min = info.min;
        x.max = info.max;
        // As the merger rests them (core/Merger.cpp): a trigger at its minimum, a stick or hat at 0.
        const bool trigger = code == ABS_Z || code == ABS_RZ;
        x.rest = trigger ? x.min : (x.min <= 0 && x.max >= 0) ? 0 : x.min + (x.max - x.min) / 2;
        x.value = x.rest;
        axes_[code] = x;
    }
}

double MouseMode::stickPart(uint16_t code) const {
    auto it = axes_.find(code);
    if (it == axes_.end()) return 0;
    const Axis& a = it->second;
    const double half = (a.value >= a.rest ? a.max - a.rest : a.rest - a.min);
    if (half <= 0) return 0;
    return std::max(-1.0, std::min(1.0, double(a.value - a.rest) / half));
}

bool MouseMode::pushed(uint16_t x, uint16_t y, double deadZone) const {
    return std::fabs(stickPart(x)) > deadZone || std::fabs(stickPart(y)) > deadZone;
}

bool MouseMode::down(uint16_t key) const { return held_.count(key) > 0 && suppressed_.count(key) == 0; }

bool MouseMode::lastOfFour(uint16_t key) const {
    const auto isHeld = [this](uint16_t k) { return held_.count(k) > 0; };
    return std::find(std::begin(kMenuButtons), std::end(kMenuButtons), key) != std::end(kMenuButtons) &&
           std::all_of(std::begin(kMenuButtons), std::end(kMenuButtons), isHeld);
}

int MouseMode::dpad(uint16_t hat, uint16_t less, uint16_t more) const {
    const double h = stickPart(hat);
    const int v = (h > 0 ? 1 : h < 0 ? -1 : 0) + (down(more) ? 1 : 0) - (down(less) ? 1 : 0);
    return std::max(-1, std::min(1, v));
}

bool MouseMode::moving() const {
    if (!active_) return false;
    return pushed(ABS_X, ABS_Y, kPointerDeadZone) || pushed(ABS_RX, ABS_RY, kWheelDeadZone) ||
           dpad(ABS_HAT0X, BTN_DPAD_LEFT, BTN_DPAD_RIGHT) != 0 || dpad(ABS_HAT0Y, BTN_DPAD_UP, BTN_DPAD_DOWN) != 0;
}

void MouseMode::setActive(bool on, int64_t nowNs, std::vector<OutEvent>* out) {
    if (on == active_) return;
    active_ = on;
    fx_ = fy_ = fw_ = fh_ = 0;
    bool padOut = false;
    if (on) {
        // The game lets go of everything it has; a key held does nothing here until it is let go.
        for (uint16_t k : held_) {
            if (suppressed_.insert(k).second) {
                out->push_back(OutEvent{Dev::Pad, EV_KEY, k, 0});
                padOut = true;
            }
        }
        for (auto& a : axes_) {
            if (a.second.value == a.second.rest) continue;
            out->push_back(OutEvent{Dev::Pad, EV_ABS, a.first, a.second.rest});
            padOut = true;
        }
        if (padOut) out->push_back(OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0});
        nextStep_ = moving() ? nowNs : -1;
        return;
    }
    for (uint16_t k : pressed_) send(heldBy(k), 0, out);
    pressed_.clear();
    // The game never saw these pressed (but for the four it was given): their releases are dropped. The axes are
    // the game's again.
    for (uint16_t k : held_) {
        if (given_.count(k) == 0) suppressed_.insert(k);
    }
    given_.clear();
    for (auto& a : axes_) {
        if (a.second.value == a.second.rest) continue;
        out->push_back(OutEvent{Dev::Pad, EV_ABS, a.first, a.second.value});
        padOut = true;
    }
    if (padOut) out->push_back(OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0});
    nextStep_ = -1;
}

void MouseMode::filter(std::vector<OutEvent>* evs, int64_t nowNs) {
    std::vector<OutEvent> kept;
    std::vector<OutEvent> made;
    kept.reserve(evs->size());
    bool keptSinceSyn = false;
    bool tagPending = false;
    OutEvent tag;
    for (const OutEvent& e : *evs) {
        if (e.dev != Dev::Pad) {
            kept.push_back(e);
            continue;
        }
        if (e.type == EV_MSC && e.code == MSC_SERIAL) {
            if (tagPending) {
                kept.push_back(tag);
                keptSinceSyn = true;
            }
            tag = e;
            tagPending = true;
            continue;
        }
        if (e.type == EV_SYN) {
            if (tagPending) {
                kept.push_back(tag);
                keptSinceSyn = true;
                tagPending = false;
            }
            if (e.code != SYN_REPORT || keptSinceSyn) kept.push_back(e);
            keptSinceSyn = false;
            continue;
        }
        bool pass = true;
        if (e.type == EV_KEY && keys_.count(e.code)) {
            pass = !active_;
            if (e.value == 1) {
                // The merger sends a press only for a key that was up, so one still suppressed was let go where
                // filter() could not see it (Browser Mode dropped the release).
                suppressed_.erase(e.code);
                held_.insert(e.code);
                const Held h = heldBy(e.code);
                if (active_ && h.code != 0 && pressed_.insert(e.code).second) send(h, 1, &made);
                if (active_ && lastOfFour(e.code)) {
                    for (uint16_t k : kMenuButtons) {
                        suppressed_.erase(k);
                        if (given_.insert(k).second && k != e.code) kept.push_back(OutEvent{Dev::Pad, EV_KEY, k, 1});
                    }
                    pass = true;
                }
            } else if (e.value == 0) {
                held_.erase(e.code);
                if (suppressed_.erase(e.code)) pass = false;
                if (given_.erase(e.code)) pass = true;
                if (pressed_.erase(e.code)) send(heldBy(e.code), 0, &made);
            }
        } else if (e.type == EV_ABS) {
            auto a = axes_.find(e.code);
            if (a != axes_.end()) {
                a->second.value = e.value;
                pass = !active_;
            }
        }
        if (tagPending) {
            if (pass) {
                kept.push_back(tag);
                keptSinceSyn = true;
            }
            tagPending = false;
        }
        if (pass) {
            kept.push_back(e);
            keptSinceSyn = true;
        }
    }
    if (tagPending) kept.push_back(tag);
    kept.insert(kept.end(), made.begin(), made.end());
    evs->swap(kept);
    if (active_ && nextStep_ < 0 && moving()) nextStep_ = nowNs;
}

void MouseMode::follow(const std::vector<OutEvent>& evs) {
    for (const OutEvent& e : evs) {
        if (e.dev != Dev::Pad) continue;
        if (e.type == EV_KEY && keys_.count(e.code)) {
            if (e.value != 0) {
                held_.insert(e.code);
            } else {
                held_.erase(e.code);
                suppressed_.erase(e.code);
            }
        } else if (e.type == EV_ABS) {
            auto it = axes_.find(e.code);
            if (it != axes_.end()) it->second.value = e.value;
        }
    }
}

void MouseMode::comboKeys(const std::vector<KeyEdge>& edges, bool allowed, int64_t nowNs) {
    bool pressed = false;  // Select or R1, in this report
    for (const KeyEdge& e : edges) {
        if (e.code == BTN_SELECT) selectHeld_ = e.down;
        else if (e.code == BTN_TR) r1Held_ = e.down;
        else {
            if (e.code == BTN_START) startHeld_ = e.down;
            continue;
        }
        pressed = pressed || e.down;
    }
    // With Start held too the pair is the hotkey combo's or RetroArch's own (L1 + R1 + Start + Select).
    if (!selectHeld_ || !r1Held_ || startHeld_ || !allowed) {
        comboSince_ = -1;
        comboFired_ = false;
    } else if (pressed) {
        // Only a press starts the hold: with both held since before it was allowed (in the Quick Menu, at the
        // home), another button's edge does not.
        comboSince_ = nowNs;
        comboFired_ = false;
    }
}

void MouseMode::keysGone(const std::set<uint16_t>& codes) {
    if (codes.count(BTN_SELECT)) selectHeld_ = false;
    if (codes.count(BTN_TR)) r1Held_ = false;
    if (codes.count(BTN_START)) startHeld_ = false;
    if (selectHeld_ && r1Held_) return;
    comboSince_ = -1;
    comboFired_ = false;
}

bool MouseMode::takeToggle(int64_t nowNs) {
    if (comboSince_ < 0 || comboFired_ || nowNs - comboSince_ < kComboNs) return false;
    comboFired_ = true;
    return true;
}

void MouseMode::tick(int64_t nowNs, std::vector<OutEvent>* out) {
    if (!active_ || nextStep_ < 0 || nowNs < nextStep_) return;
    double dx = 0, dy = 0, dw = 0, dh = 0;
    if (pushed(ABS_X, ABS_Y, kPointerDeadZone)) {
        // The square of the tilt from the centre, not from the dead zone's edge: from there the smallest
        // push would take seconds to move one pixel.
        const double x = stickPart(ABS_X), y = stickPart(ABS_Y);
        const double r = std::hypot(x, y);
        dx += cfg_.stickSpeed * r * x;
        dy += cfg_.stickSpeed * r * y;
    }
    dx += dpad(ABS_HAT0X, BTN_DPAD_LEFT, BTN_DPAD_RIGHT) * cfg_.dpadSpeed;
    dy += dpad(ABS_HAT0Y, BTN_DPAD_UP, BTN_DPAD_DOWN) * cfg_.dpadSpeed;
    if (down(kBoostKey)) {
        dx *= cfg_.boost / 10.0;
        dy *= cfg_.boost / 10.0;
    }
    const double sx = stickPart(ABS_RX), sy = stickPart(ABS_RY);
    const double full = cfg_.scrollSpeed / 10.0;
    if (std::fabs(sy) > kWheelDeadZone) dw -= full * sy;  // the stick pushed up scrolls up
    if (std::fabs(sx) > kWheelDeadZone) dh += full * sx;
    fx_ += dx;
    fy_ += dy;
    fw_ += dw;
    fh_ += dh;
    const int ix = static_cast<int>(std::trunc(fx_));
    const int iy = static_cast<int>(std::trunc(fy_));
    const int iw = static_cast<int>(std::trunc(fw_));
    const int ih = static_cast<int>(std::trunc(fh_));
    fx_ -= ix;
    fy_ -= iy;
    fw_ -= iw;
    fh_ -= ih;
    bool any = false;
    auto rel = [&](uint16_t code, int v) {
        if (!v) return;
        out->push_back(OutEvent{Dev::Mouse, EV_REL, code, v});
        any = true;
    };
    rel(REL_X, ix);
    rel(REL_Y, iy);
    rel(REL_WHEEL, iw);
    rel(REL_HWHEEL, ih);
    if (any) out->push_back(OutEvent{Dev::Mouse, EV_SYN, SYN_REPORT, 0});
    if (moving()) {
        nextStep_ += kTickNs;
        if (nextStep_ <= nowNs) nextStep_ = nowNs + kTickNs;
    } else {
        nextStep_ = -1;
        fx_ = fy_ = fw_ = fh_ = 0;
    }
}

int64_t MouseMode::nextDeadlineNs() const {
    int64_t next = nextStep_;
    if (comboSince_ >= 0 && !comboFired_) {
        const int64_t at = comboSince_ + kComboNs;
        if (next < 0 || at < next) next = at;
    }
    return next;
}

}  // namespace padd
