// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/MouseMode.h"

#include <linux/input.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>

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

// The inputs Mouse Mode takes, when Thimsy Gamepad has them.
constexpr uint16_t kKeys[] = {BTN_SOUTH, BTN_WEST, BTN_TL2, BTN_TR2,
                              BTN_DPAD_UP, BTN_DPAD_DOWN, BTN_DPAD_LEFT, BTN_DPAD_RIGHT};
constexpr uint16_t kAxes[] = {ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_HAT0X, ABS_HAT0Y, ABS_Z, ABS_RZ};

bool isDpadKey(uint16_t code) { return code >= BTN_DPAD_UP && code <= BTN_DPAD_RIGHT; }
bool isHat(uint16_t code) { return code == ABS_HAT0X || code == ABS_HAT0Y; }
bool isTriggerAxis(uint16_t code) { return code == ABS_Z || code == ABS_RZ; }

// The mouse button an input holds: the bottom face button and R2 left, the left face button and L2
// right (the browser controls' A and R2, X and L2).
uint16_t buttonOf(uint16_t code) {
    switch (code) {
        case BTN_SOUTH:
        case BTN_TR2:
        case ABS_RZ: return BTN_LEFT;
        case BTN_WEST:
        case BTN_TL2:
        case ABS_Z: return BTN_RIGHT;
        default: return 0;
    }
}

constexpr double kTriggerDown = 0.5;  // a trigger axis clicks past half travel
constexpr double kTriggerUp = 0.4;    // and lets go under 40 %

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

void MouseMode::configure(const Layout& layout, bool rightStick) {
    axes_.clear();
    keys_.clear();
    rightStick_ = rightStick;
    for (uint16_t k : kKeys) {
        if (layout.padKeys.count(k)) keys_.insert(k);
    }
    for (uint16_t a : kAxes) {
        auto it = layout.padAbs.find(a);
        if (it == layout.padAbs.end()) continue;
        Axis x;
        x.min = it->second.min;
        x.max = it->second.max;
        x.trigger = isTriggerAxis(a);
        // As the merger rests them (core/Merger.cpp): a trigger at its minimum, a stick or hat at 0.
        x.rest = x.trigger ? x.min : (x.min <= 0 && x.max >= 0) ? 0 : x.min + (x.max - x.min) / 2;
        x.value = x.rest;
        axes_[a] = x;
    }
}

bool MouseMode::consumes(uint16_t type, uint16_t code) const {
    if (type == EV_KEY) return keys_.count(code) > 0;
    if (type == EV_ABS) return axes_.count(code) > 0;
    return false;
}

double MouseMode::stickPart(uint16_t code) const {
    auto it = axes_.find(code);
    if (it == axes_.end()) return 0;
    const Axis& a = it->second;
    const double half = (a.value >= a.rest ? a.max - a.rest : a.rest - a.min);
    if (half <= 0) return 0;
    return std::max(-1.0, std::min(1.0, double(a.value - a.rest) / half));
}

double MouseMode::triggerPart(uint16_t code) const {
    auto it = axes_.find(code);
    if (it == axes_.end() || it->second.max <= it->second.min) return 0;
    const Axis& a = it->second;
    return std::max(0.0, std::min(1.0, double(a.value - a.min) / double(a.max - a.min)));
}

bool MouseMode::pushed(uint16_t x, uint16_t y, double deadZone) const {
    return std::fabs(stickPart(x)) > deadZone || std::fabs(stickPart(y)) > deadZone;
}

bool MouseMode::dpadHeld() const {
    for (uint16_t k : held_) {
        if (isDpadKey(k) && !suppressed_.count(k)) return true;
    }
    return stickPart(ABS_HAT0X) != 0 || stickPart(ABS_HAT0Y) != 0;
}

void MouseMode::dpadChanged(int64_t nowNs) {
    if (!dpadHeld()) dpadSince_ = -1;
    else if (dpadSince_ < 0) dpadSince_ = nowNs;
}

bool MouseMode::moving() const {
    if (!active_) return false;
    return dpadHeld() || pushed(ABS_RX, ABS_RY, kPointerDeadZone) ||
           pushed(ABS_X, ABS_Y, rightStick_ ? kWheelDeadZone : kPointerDeadZone);
}

void MouseMode::setButton(uint16_t button, uint16_t source, bool down, std::vector<OutEvent>* out) {
    std::set<uint16_t>& by = buttons_[button];
    const bool was = !by.empty();
    if (down) by.insert(source);
    else by.erase(source);
    const bool now = !by.empty();
    if (was != now) out->push_back(OutEvent{Dev::Mouse, EV_KEY, button, now ? 1 : 0});
}

void MouseMode::clickFromKey(uint16_t code, bool down, std::vector<OutEvent>* out) {
    const uint16_t b = buttonOf(code);
    if (b) setButton(b, code, down, out);
}

void MouseMode::clickFromTrigger(uint16_t code, std::vector<OutEvent>* out) {
    const double part = triggerPart(code);
    if (triggerLatched_.count(code)) {
        if (part < kTriggerUp) triggerLatched_.erase(code);
        return;
    }
    const bool down = triggerDown_.count(code) > 0;
    if (!down && part >= kTriggerDown) {
        triggerDown_.insert(code);
        setButton(buttonOf(code), code, true, out);
    } else if (down && part < kTriggerUp) {
        triggerDown_.erase(code);
        setButton(buttonOf(code), code, false, out);
    }
}

void MouseMode::setActive(bool on, int64_t nowNs, std::vector<OutEvent>* out) {
    if (on == active_) return;
    active_ = on;
    fx_ = fy_ = fw_ = fh_ = 0;
    bool padOut = false;
    if (on) {
        // The game lets go of what Mouse Mode now takes; a key held stays the game's until let go.
        for (uint16_t k : held_) {
            if (suppressed_.insert(k).second) {
                out->push_back(OutEvent{Dev::Pad, EV_KEY, k, 0});
                padOut = true;
            }
        }
        for (auto& a : axes_) {
            if (a.second.trigger && triggerPart(a.first) >= kTriggerUp) triggerLatched_.insert(a.first);
            if (a.second.value == a.second.rest) continue;
            out->push_back(OutEvent{Dev::Pad, EV_ABS, a.first, a.second.rest});
            padOut = true;
        }
        if (padOut) out->push_back(OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0});
        dpadSince_ = -1;
        dpadChanged(nowNs);
        nextStep_ = moving() ? nowNs : -1;
        return;
    }
    bool mouseOut = false;
    for (auto& b : buttons_) {
        if (b.second.empty()) continue;
        b.second.clear();
        out->push_back(OutEvent{Dev::Mouse, EV_KEY, b.first, 0});
        mouseOut = true;
    }
    if (mouseOut) out->push_back(OutEvent{Dev::Mouse, EV_SYN, SYN_REPORT, 0});
    triggerDown_.clear();
    triggerLatched_.clear();
    // The game never saw these pressed: their releases are dropped. The axes are the game's again.
    for (uint16_t k : held_) suppressed_.insert(k);
    for (auto& a : axes_) {
        if (a.second.value == a.second.rest) continue;
        out->push_back(OutEvent{Dev::Pad, EV_ABS, a.first, a.second.value});
        padOut = true;
    }
    if (padOut) out->push_back(OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0});
    dpadSince_ = -1;
    nextStep_ = -1;
}

void MouseMode::filter(std::vector<OutEvent>* evs, int64_t nowNs) {
    std::vector<OutEvent> kept;
    std::vector<OutEvent> clicks;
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
            if (e.value != 0) {
                held_.insert(e.code);
                if (suppressed_.count(e.code)) pass = false;  // a repeat of a key held across a switch
                else if (active_) {
                    pass = false;
                    if (e.value == 1) clickFromKey(e.code, true, &clicks);
                }
            } else {
                held_.erase(e.code);
                if (suppressed_.erase(e.code)) pass = false;
                else if (active_) {
                    pass = false;
                    clickFromKey(e.code, false, &clicks);
                }
            }
            if (isDpadKey(e.code)) dpadChanged(nowNs);
        } else if (e.type == EV_ABS && axes_.count(e.code)) {
            Axis& a = axes_[e.code];
            a.value = e.value;
            if (active_) {
                pass = false;
                if (a.trigger) clickFromTrigger(e.code, &clicks);
                if (isHat(e.code)) dpadChanged(nowNs);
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
    if (!clicks.empty()) {
        kept.insert(kept.end(), clicks.begin(), clicks.end());
        kept.push_back(OutEvent{Dev::Mouse, EV_SYN, SYN_REPORT, 0});
    }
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
        else continue;
        pressed = pressed || e.down;
    }
    if (!selectHeld_ || !r1Held_ || !allowed) {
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
    auto pointer = [&](uint16_t xc, uint16_t yc) {
        if (!pushed(xc, yc, kPointerDeadZone)) return;
        // The square of the tilt from the centre, not from the dead zone's edge: from there the smallest
        // push would take seconds to move one pixel.
        const double x = stickPart(xc), y = stickPart(yc);
        const double r = std::hypot(x, y);
        dx += cfg_.stickSpeed * r * x;
        dy += cfg_.stickSpeed * r * y;
    };
    pointer(ABS_RX, ABS_RY);
    if (!rightStick_) pointer(ABS_X, ABS_Y);
    // The d-pad: its keys or its hat.
    int hx = 0, hy = 0;
    auto key = [this](uint16_t k) { return held_.count(k) && !suppressed_.count(k); };
    hx += (key(BTN_DPAD_RIGHT) ? 1 : 0) - (key(BTN_DPAD_LEFT) ? 1 : 0);
    hy += (key(BTN_DPAD_DOWN) ? 1 : 0) - (key(BTN_DPAD_UP) ? 1 : 0);
    if (stickPart(ABS_HAT0X) > 0) ++hx;
    if (stickPart(ABS_HAT0X) < 0) --hx;
    if (stickPart(ABS_HAT0Y) > 0) ++hy;
    if (stickPart(ABS_HAT0Y) < 0) --hy;
    hx = std::max(-1, std::min(1, hx));
    hy = std::max(-1, std::min(1, hy));
    if (hx || hy) {
        const double held = dpadSince_ < 0 ? 0 : double(nowNs - dpadSince_) / double(kBoostRampNs);
        const double factor = 1.0 + (cfg_.boost / 10.0 - 1.0) * std::min(1.0, std::max(0.0, held));
        dx += hx * cfg_.dpadSpeed * factor;
        dy += hy * cfg_.dpadSpeed * factor;
    }
    if (rightStick_) {
        const double x = stickPart(ABS_X), y = stickPart(ABS_Y);
        const double full = cfg_.scrollSpeed / 10.0;
        if (std::fabs(y) > kWheelDeadZone) dw -= full * y;  // the stick pushed up scrolls up
        if (std::fabs(x) > kWheelDeadZone) dh += full * x;
    }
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
