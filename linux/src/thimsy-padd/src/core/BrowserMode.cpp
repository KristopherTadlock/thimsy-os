// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/BrowserMode.h"

#include <linux/input.h>

#include <algorithm>
#include <cmath>

namespace padd {

namespace {
// The pad inputs Browser Mode takes (by position, after ABXY Swap, as MouseMode reads them).
constexpr uint16_t kKeys[] = {BTN_SOUTH, BTN_EAST, BTN_WEST, BTN_NORTH, BTN_TL, BTN_TR, BTN_TL2,
                              BTN_TR2, BTN_THUMBL, BTN_THUMBR, BTN_SELECT, BTN_START,
                              BTN_DPAD_UP, BTN_DPAD_DOWN, BTN_DPAD_LEFT, BTN_DPAD_RIGHT};
constexpr uint16_t kAxes[] = {ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_HAT0X, ABS_HAT0Y, ABS_Z, ABS_RZ};
bool isDpadKey(uint16_t c) { return c >= BTN_DPAD_UP && c <= BTN_DPAD_RIGHT; }
constexpr double kTriggerDown = 0.5;
constexpr double kTriggerUp = 0.4;
}  // namespace

void BrowserMode::configure(const Layout& layout, bool rightStick, bool lowMemory) {
    keys_.clear();
    axes_.clear();
    rightStick_ = rightStick;
    lowMemory_ = lowMemory;
    for (uint16_t k : kKeys)
        if (layout.padKeys.count(k)) keys_.insert(k);
    for (uint16_t a : kAxes) {
        auto it = layout.padAbs.find(a);
        if (it == layout.padAbs.end()) continue;
        Axis x;
        x.min = it->second.min;
        x.max = it->second.max;
        x.trigger = a == ABS_Z || a == ABS_RZ;
        x.rest = x.trigger ? x.min : (x.min <= 0 && x.max >= 0) ? 0 : x.min + (x.max - x.min) / 2;
        x.value = x.rest;
        axes_[a] = x;
    }
}

double BrowserMode::stickPart(uint16_t code) const {
    auto it = axes_.find(code);
    if (it == axes_.end()) return 0;
    const Axis& a = it->second;
    const double half = a.value >= a.rest ? a.max - a.rest : a.rest - a.min;
    if (half <= 0) return 0;
    return std::max(-1.0, std::min(1.0, double(a.value - a.rest) / half));
}

double BrowserMode::triggerPart(uint16_t code) const {
    auto it = axes_.find(code);
    if (it == axes_.end() || it->second.max <= it->second.min) return 0;
    return std::max(0.0, std::min(1.0, double(it->second.value - it->second.min) /
                                           double(it->second.max - it->second.min)));
}

void BrowserMode::keyOut(uint16_t code, int value, std::vector<OutEvent>* out) {
    if (value) keysOut_.insert(code);
    else keysOut_.erase(code);
    out->push_back(OutEvent{Dev::Keys, EV_KEY, code, value});
}

void BrowserMode::chord(uint16_t code, bool shift, std::vector<OutEvent>* out) {
    out->push_back(OutEvent{Dev::Keys, EV_KEY, KEY_LEFTCTRL, 1});
    if (shift) out->push_back(OutEvent{Dev::Keys, EV_KEY, KEY_LEFTSHIFT, 1});
    out->push_back(OutEvent{Dev::Keys, EV_KEY, code, 1});
    out->push_back(OutEvent{Dev::Keys, EV_KEY, code, 0});
    if (shift) out->push_back(OutEvent{Dev::Keys, EV_KEY, KEY_LEFTSHIFT, 0});
    out->push_back(OutEvent{Dev::Keys, EV_KEY, KEY_LEFTCTRL, 0});
    out->push_back(OutEvent{Dev::Keys, EV_SYN, SYN_REPORT, 0});
}

void BrowserMode::setClick(uint16_t button, uint16_t source, bool down, std::vector<OutEvent>* out) {
    std::set<uint16_t>& by = clicks_[button];
    const bool was = !by.empty();
    if (down) by.insert(source);
    else by.erase(source);
    if (was != !by.empty()) {
        out->push_back(OutEvent{Dev::Mouse, EV_KEY, button, by.empty() ? 0 : 1});
        out->push_back(OutEvent{Dev::Mouse, EV_SYN, SYN_REPORT, 0});
    }
}

const std::set<uint16_t>& BrowserMode::outputKeys() {
    static const std::set<uint16_t> keys = {KEY_ENTER, KEY_BACK, KEY_LEFTCTRL, KEY_LEFTSHIFT, KEY_TAB,
                                            KEY_R, KEY_L, KEY_T, KEY_W, KEY_F13,
                                            KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT};
    return keys;
}

void BrowserMode::setCombo(const android::hkcombo::Combo& combo) {
    if (combo == combo_) return;
    combo_ = combo;
    // A chord or an armed stick click made with the old combo is dropped (hkcombo::step's rule).
    chord_ = false;
    chordDown_.clear();
    thumbArmed_[0] = thumbArmed_[1] = false;
}

void BrowserMode::hatChanged(std::vector<OutEvent>* out) {
    // Arrows follow the hat/d-pad unless cursor mode, Select (scroll) or the chord owns it.
    const bool arrows = active_ && !cursor_ && !chord_ && !selectHeld();
    const struct { int dir; uint16_t key; } kArrows[] = {
        {hatY_ < 0, KEY_UP}, {hatY_ > 0, KEY_DOWN}, {hatX_ < 0, KEY_LEFT}, {hatX_ > 0, KEY_RIGHT}};
    for (const auto& a : kArrows) {
        const bool want = arrows && a.dir;
        if (want && !keysOut_.count(a.key)) keyOut(a.key, 1, out);
        if (!want && keysOut_.count(a.key)) keyOut(a.key, 0, out);
    }
    if (!out->empty() && out->back().dev == Dev::Keys && out->back().type == EV_KEY)
        out->push_back(OutEvent{Dev::Keys, EV_SYN, SYN_REPORT, 0});
}

// Every key and click held lets go (gammapad's releaseOutputs).
void BrowserMode::releaseOutputs(std::vector<OutEvent>* out) {
    bool keys = false, mouse = false;
    for (uint16_t k : keysOut_) { out->push_back(OutEvent{Dev::Keys, EV_KEY, k, 0}); keys = true; }
    keysOut_.clear();
    if (keys) out->push_back(OutEvent{Dev::Keys, EV_SYN, SYN_REPORT, 0});
    for (auto& b : clicks_) {
        if (b.second.empty()) continue;
        b.second.clear();
        out->push_back(OutEvent{Dev::Mouse, EV_KEY, b.first, 0});
        mouse = true;
    }
    if (mouse) out->push_back(OutEvent{Dev::Mouse, EV_SYN, SYN_REPORT, 0});
}

// Both of the combo's buttons are down: the hotkey layer's (system hotkeys, hold to quit) until both
// are let go. What they were waiting to do on release is dropped (gammapad's startChord).
void BrowserMode::startChord(std::vector<OutEvent>* out) {
    chord_ = true;
    chordDown_.insert(static_cast<uint16_t>(combo_.linuxCode(0)));
    chordDown_.insert(static_cast<uint16_t>(combo_.linuxCode(1)));
    startArmed_ = false;
    thumbArmed_[0] = thumbArmed_[1] = false;
    releaseOutputs(out);
}

void BrowserMode::thumbShortcut(uint16_t code, std::vector<OutEvent>* out) {
    if (!lowMemory_) chord(code == BTN_THUMBL ? KEY_W : KEY_T, false, out);
}

void BrowserMode::press(uint16_t code, int64_t nowNs, std::vector<OutEvent>* out) {
    if (chord_) {   // pressed while the chord is held: the hotkey layer's, not the browser's
        chordDown_.insert(code);
        if (isDpadKey(code)) hatChanged(out);
        return;
    }
    if (isDpadKey(code)) {
        hatChanged(out);
        return;
    }
    // The combo's second button: the chord. Start + Select chord whenever both are down; a pair with
    // a stick click only when the second comes within hkcombo::kWindowMs of the first.
    const int slot = combo_.slotOfLinux(code);
    bool partnerPressed = false;   // the partner is held, too late for the chord: no shortcut either
    if (slot >= 0) {
        const uint16_t partner = static_cast<uint16_t>(combo_.linuxCode(1 - slot));
        const bool partnerThumb = partner == BTN_THUMBL || partner == BTN_THUMBR;
        bool partnerDown = partner == BTN_START    ? startArmed_
                           : partner == BTN_SELECT ? selectHeld()
                           : partnerThumb && thumbArmed_[partner == BTN_THUMBL ? 0 : 1];
        if (partnerDown && partnerThumb) {
            const int p = partner == BTN_THUMBL ? 0 : 1;
            partnerDown = nowNs - thumbAt_[p] <= android::hkcombo::kWindowMs * 1000000;
            if (!partnerDown) {
                thumbArmed_[p] = false;   // neither stick click's shortcut fires on its release
                partnerPressed = true;
            }
        }
        if (partnerDown) {
            startChord(out);
            hatChanged(out);
            return;
        }
    }
    const bool select = selectHeld();
    switch (code) {
        case BTN_SOUTH:   // A
            if (select) {   // Select+A: cursor mode on/off
                cursor_ = !cursor_;
                hatChanged(out);
            } else if (cursor_) setClick(BTN_LEFT, code, true, out);
            else { keyOut(KEY_ENTER, 1, out); out->push_back(OutEvent{Dev::Keys, EV_SYN, SYN_REPORT, 0}); }
            break;
        case BTN_EAST:    // B: Back (Cog: page back, else close tab, else quit)
            keyOut(KEY_BACK, 1, out);
            out->push_back(OutEvent{Dev::Keys, EV_SYN, SYN_REPORT, 0});
            break;
        case BTN_WEST:    // X
            if (cursor_) setClick(BTN_RIGHT, code, true, out);
            else chord(KEY_R, false, out);
            break;
        case BTN_NORTH:   // Y: no bookmarks in Cog
            break;
        case BTN_TL:
            if (!lowMemory_) chord(select ? KEY_W : KEY_TAB, !select, out);
            break;
        case BTN_TR:
            if (!lowMemory_) chord(select ? KEY_T : KEY_TAB, false, out);
            break;
        case BTN_THUMBL:
        case BTN_THUMBR: {
            const int i = code == BTN_THUMBL ? 0 : 1;
            if (slot < 0) {   // not the combo's: on the press
                thumbShortcut(code, out);
                break;
            }
            // One of the combo's: on the release, unless the other one was pressed meanwhile.
            thumbArmed_[i] = !partnerPressed;
            thumbAt_[i] = nowNs;
            break;
        }
        case BTN_TR2: setClick(BTN_LEFT, code, true, out); break;
        case BTN_TL2: setClick(BTN_RIGHT, code, true, out); break;
        case BTN_START: startArmed_ = true; break;   // Ctrl+L on the release
        case BTN_SELECT:
            keyOut(KEY_F13, 1, out);   // Cog shows its tab bar while Select is held
            out->push_back(OutEvent{Dev::Keys, EV_SYN, SYN_REPORT, 0});
            hatChanged(out);
            break;
        default:
            break;
    }
}

void BrowserMode::release(uint16_t code, std::vector<OutEvent>* out) {
    if (chordDown_.erase(code)) {   // the chord's: no action
        if (chord_ && !chordDown_.count(static_cast<uint16_t>(combo_.linuxCode(0))) &&
            !chordDown_.count(static_cast<uint16_t>(combo_.linuxCode(1)))) {
            chord_ = false;   // both of the combo's are up
        }
        hatChanged(out);
        return;
    }
    switch (code) {
        case BTN_SOUTH:
            setClick(BTN_LEFT, code, false, out);
            if (keysOut_.count(KEY_ENTER)) {
                keyOut(KEY_ENTER, 0, out);
                out->push_back(OutEvent{Dev::Keys, EV_SYN, SYN_REPORT, 0});
            }
            break;
        case BTN_EAST:
            if (keysOut_.count(KEY_BACK)) {
                keyOut(KEY_BACK, 0, out);
                out->push_back(OutEvent{Dev::Keys, EV_SYN, SYN_REPORT, 0});
            }
            break;
        case BTN_WEST: setClick(BTN_RIGHT, code, false, out); break;
        case BTN_THUMBL:
        case BTN_THUMBR: {
            const int i = code == BTN_THUMBL ? 0 : 1;
            if (thumbArmed_[i]) {
                thumbArmed_[i] = false;
                thumbShortcut(code, out);
            }
            break;
        }
        case BTN_TR2: setClick(BTN_LEFT, code, false, out); break;
        case BTN_TL2: setClick(BTN_RIGHT, code, false, out); break;
        case BTN_START:
            if (startArmed_) {
                startArmed_ = false;
                chord(KEY_L, false, out);
            }
            break;
        case BTN_SELECT:
            if (keysOut_.count(KEY_F13)) {
                keyOut(KEY_F13, 0, out);
                out->push_back(OutEvent{Dev::Keys, EV_SYN, SYN_REPORT, 0});
            }
            hatChanged(out);
            break;
        default:
            if (isDpadKey(code)) hatChanged(out);
            break;
    }
}

void BrowserMode::setActive(bool on, int64_t nowNs, std::vector<OutEvent>* out) {
    if (on == active_) return;
    active_ = on;
    fx_ = fy_ = fw_ = fh_ = 0;
    startArmed_ = chord_ = false;
    thumbArmed_[0] = thumbArmed_[1] = false;
    chordDown_.clear();
    if (on) {
        bool padOut = false;
        for (uint16_t k : held_)
            if (suppressed_.insert(k).second) {
                out->push_back(OutEvent{Dev::Pad, EV_KEY, k, 0});
                padOut = true;
            }
        for (auto& a : axes_) {
            if (a.second.trigger && triggerPart(a.first) >= kTriggerUp) triggerLatched_.insert(a.first);
            if (a.second.value == a.second.rest) continue;
            out->push_back(OutEvent{Dev::Pad, EV_ABS, a.first, a.second.rest});
            padOut = true;
        }
        if (padOut) out->push_back(OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0});
        nextStep_ = moving() ? nowNs : -1;
        return;
    }
    cursor_ = false;
    releaseOutputs(out);
    triggerDown_.clear();
    triggerLatched_.clear();
    for (uint16_t k : held_) suppressed_.insert(k);
    bool padOut = false;
    for (auto& a : axes_) {
        if (a.second.value == a.second.rest) continue;
        out->push_back(OutEvent{Dev::Pad, EV_ABS, a.first, a.second.value});
        padOut = true;
    }
    if (padOut) out->push_back(OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0});
    nextStep_ = -1;
}

bool BrowserMode::moving() const {
    if (!active_) return false;
    if (hatX_ || hatY_) return true;
    auto beyond = [this](uint16_t x, uint16_t y) {
        return std::hypot(stickPart(x), stickPart(y)) > kDeadZone;
    };
    return beyond(ABS_RX, ABS_RY) || beyond(ABS_X, ABS_Y);
}

void BrowserMode::filter(std::vector<OutEvent>* evs, int64_t nowNs) {
    std::vector<OutEvent> kept;
    std::vector<OutEvent> made;
    bool tagPending = false;
    OutEvent tag;
    for (const OutEvent& e : *evs) {
        if (e.dev != Dev::Pad) { kept.push_back(e); continue; }
        if (e.type == EV_MSC && e.code == MSC_SERIAL) {
            if (tagPending) kept.push_back(tag);
            tag = e;
            tagPending = true;
            continue;
        }
        if (e.type == EV_SYN) {
            if (tagPending) { kept.push_back(tag); tagPending = false; }
            kept.push_back(e);
            continue;
        }
        const bool takeKey = e.type == EV_KEY && keys_.count(e.code);
        const bool takeAxis = e.type == EV_ABS && axes_.count(e.code);
        if (!takeKey && !takeAxis) {
            if (tagPending) { kept.push_back(tag); tagPending = false; }
            kept.push_back(e);
            continue;
        }
        if (active_) {
            tagPending = false;   // the face tag of a consumed button goes with it
        } else if (tagPending) {   // off: the button passes, its face tag still before it
            kept.push_back(tag);
            tagPending = false;
        }
        if (takeKey) {
            if (e.value) {
                const bool fresh = held_.insert(e.code).second;
                if (active_ && fresh && !suppressed_.count(e.code)) {
                    if (isDpadKey(e.code)) {
                        if (e.code == BTN_DPAD_LEFT) hatX_ = -1;
                        if (e.code == BTN_DPAD_RIGHT) hatX_ = 1;
                        if (e.code == BTN_DPAD_UP) hatY_ = -1;
                        if (e.code == BTN_DPAD_DOWN) hatY_ = 1;
                    }
                    press(e.code, nowNs, &made);
                }
            } else {
                held_.erase(e.code);
                const bool wasSuppressed = suppressed_.erase(e.code) > 0;
                if (isDpadKey(e.code)) {
                    if (e.code == BTN_DPAD_LEFT && hatX_ < 0) hatX_ = 0;
                    if (e.code == BTN_DPAD_RIGHT && hatX_ > 0) hatX_ = 0;
                    if (e.code == BTN_DPAD_UP && hatY_ < 0) hatY_ = 0;
                    if (e.code == BTN_DPAD_DOWN && hatY_ > 0) hatY_ = 0;
                }
                if (active_ && !wasSuppressed) release(e.code, &made);
            }
        } else {
            axes_[e.code].value = e.value;
            if (e.code == ABS_HAT0X) hatX_ = e.value < 0 ? -1 : e.value > 0 ? 1 : 0;
            if (e.code == ABS_HAT0Y) hatY_ = e.value < 0 ? -1 : e.value > 0 ? 1 : 0;
            if (active_ && (e.code == ABS_HAT0X || e.code == ABS_HAT0Y)) hatChanged(&made);
            if (active_ && !chord_ && axes_[e.code].trigger) {
                const double part = triggerPart(e.code);
                const uint16_t button = e.code == ABS_RZ ? BTN_LEFT : BTN_RIGHT;
                if (triggerLatched_.count(e.code)) {
                    if (part < kTriggerUp) triggerLatched_.erase(e.code);
                } else if (!triggerDown_.count(e.code) && part >= kTriggerDown) {
                    triggerDown_.insert(e.code);
                    setClick(button, e.code, true, &made);
                } else if (triggerDown_.count(e.code) && part < kTriggerUp) {
                    triggerDown_.erase(e.code);
                    setClick(button, e.code, false, &made);
                }
            }
        }
        if (!active_) kept.push_back(e);
    }
    if (tagPending) kept.push_back(tag);
    if (active_ && moving() && nextStep_ < 0) nextStep_ = nowNs;
    kept.insert(kept.end(), made.begin(), made.end());
    *evs = std::move(kept);
}

void BrowserMode::tick(int64_t nowNs, std::vector<OutEvent>* out) {
    if (!active_ || nextStep_ < 0 || nowNs < nextStep_) return;
    nextStep_ = nowNs + kTickNs;
    if (chord_) {   // the hotkey layer's while the chord is held: no pointer or scroll
        fx_ = fy_ = fw_ = fh_ = 0;
        if (!moving()) nextStep_ = -1;
        return;
    }
    // Cursor: right stick (left where there is none), d-pad in cursor mode.
    const uint16_t cx = rightStick_ ? ABS_RX : ABS_X;
    const uint16_t cy = rightStick_ ? ABS_RY : ABS_Y;
    double dx = stickPart(cx), dy = stickPart(cy);
    const double mag = std::hypot(dx, dy);
    if (mag <= kDeadZone) dx = dy = 0;
    else { dx *= mag; dy *= mag; }   // squared response, as Mouse Mode
    fx_ += dx * cfg_.stickSpeed;
    fy_ += dy * cfg_.stickSpeed;
    if (cursor_ && (hatX_ || hatY_)) {
        fx_ += hatX_ * cfg_.dpadSpeed;
        fy_ += hatY_ * cfg_.dpadSpeed;
    }
    // Scroll: left stick (where the right moves the cursor), Select+d-pad.
    double sx = 0, sy = 0;
    if (rightStick_) {
        sx = stickPart(ABS_X);
        sy = stickPart(ABS_Y);
        if (std::hypot(sx, sy) <= kDeadZone) sx = sy = 0;
    }
    if (selectHeld() && (hatX_ || hatY_)) { sx = hatX_; sy = hatY_; }
    fw_ += -sy * cfg_.scrollSpeed * (double(kTickNs) / 1e9);
    fh_ += sx * cfg_.scrollSpeed * (double(kTickNs) / 1e9);
    const int ix = (int)fx_, iy = (int)fy_, iw = (int)fw_, ih = (int)fh_;
    fx_ -= ix; fy_ -= iy; fw_ -= iw; fh_ -= ih;
    if (ix) out->push_back(OutEvent{Dev::Mouse, EV_REL, REL_X, ix});
    if (iy) out->push_back(OutEvent{Dev::Mouse, EV_REL, REL_Y, iy});
    if (iw) out->push_back(OutEvent{Dev::Mouse, EV_REL, REL_WHEEL, iw});
    if (ih) out->push_back(OutEvent{Dev::Mouse, EV_REL, REL_HWHEEL, ih});
    if (!out->empty()) out->push_back(OutEvent{Dev::Mouse, EV_SYN, SYN_REPORT, 0});
    if (!moving()) nextStep_ = -1;
}

int64_t BrowserMode::nextDeadlineNs() const { return active_ ? nextStep_ : -1; }

}  // namespace padd
