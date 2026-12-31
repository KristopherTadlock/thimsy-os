// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/BrowserMode.h"

#include <linux/input.h>

#include <algorithm>
#include <cmath>

#include "NanoTriggerGate.h"   // where a pull is a press, as the hotkey layer's and gammapad's

namespace padd {

namespace bp = android::browserpad;

namespace {
// The pad inputs Browser Mode takes (by position, after ABXY Swap, as MouseMode reads them).
constexpr uint16_t kKeys[] = {BTN_SOUTH, BTN_EAST, BTN_WEST, BTN_NORTH, BTN_TL, BTN_TR, BTN_TL2,
                              BTN_TR2, BTN_THUMBL, BTN_THUMBR, BTN_SELECT, BTN_START,
                              BTN_DPAD_UP, BTN_DPAD_DOWN, BTN_DPAD_LEFT, BTN_DPAD_RIGHT};
constexpr uint16_t kAxes[] = {ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_HAT0X, ABS_HAT0Y, ABS_Z, ABS_RZ};
bool isDpadKey(uint16_t c) { return c >= BTN_DPAD_UP && c <= BTN_DPAD_RIGHT; }
// gammapad's BrowserMode.cpp: sticks as a part of full travel, speeds per 16 ms tick (kTickNs).
constexpr double kCursorDeadZone = 4096.0 / 32767.0;   // of the stick, round
constexpr double kScrollDeadZone = 6000.0 / 32767.0;   // of each axis
constexpr double kCursorSpeed = 12.0;                  // pixels, right stick fully over
constexpr double kScrollSpeed = 0.5;                   // wheel steps, left stick fully over
// The d-pad (cursor mode, Select + d-pad) and L2/R2 as the wheel speed up from min to max (browserpad::ramp).
constexpr double kDpadCursorMin = 2.0, kDpadCursorMax = 12.0;
constexpr double kDpadScrollMin = 0.15, kDpadScrollMax = 0.5;
constexpr double kUsed = 0.5;   // of a stick's travel: the player uses that pad
int sign(int32_t v) { return v < 0 ? -1 : v > 0 ? 1 : 0; }
}  // namespace

void BrowserMode::configure(const Layout& layout, bp::Layout own, bool lowMemory) {
    keys_.clear();
    axes_.clear();
    own_ = use_ = own;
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
    return it == axes_.end() ? 0 : partOf(it->second);
}

double BrowserMode::partOf(const Axis& a) {
    const double half = a.value >= a.rest ? a.max - a.rest : a.rest - a.min;
    if (half <= 0) return 0;
    return std::max(-1.0, std::min(1.0, double(a.value - a.rest) / half));
}

bool BrowserMode::triggerPulled(const Axis& a) const {
    return a.trigger && a.max > a.min && a.value >= nanotrig::releasePoint(a.min, a.max);
}

bool BrowserMode::idle() const {
    if (!held_.empty() || hatX_ || hatY_) return false;
    for (const auto& a : axes_) {
        if (a.second.trigger ? triggerPulled(a.second) : std::fabs(stickPart(a.first)) >= kUsed) return false;
    }
    return true;
}

bool BrowserMode::use(bool external, const std::vector<OutEvent>& evs) {
    const bool used = std::any_of(evs.begin(), evs.end(), [this](const OutEvent& e) {
        if (e.dev != Dev::Pad) return false;
        if (e.type == EV_KEY) return e.value == 1 && keys_.count(e.code) > 0;
        const auto a = e.type == EV_ABS ? axes_.find(e.code) : axes_.end();
        if (a == axes_.end()) return false;
        if (e.code == ABS_HAT0X || e.code == ABS_HAT0Y) return e.value != 0;
        Axis now = a->second;
        now.value = e.value;
        return now.trigger ? now.value >= nanotrig::pressPoint(now.min, now.max) : std::fabs(partOf(now)) >= kUsed;
    });
    if (!used) return false;
    // Player 1's external controller has two sticks for all that is known of it.
    const bp::Layout next = external ? bp::Layout::Two : own_;
    if (next != use_ && idle()) use_ = next;
    return true;
}

void BrowserMode::setHat(int x, int y, int64_t nowNs) {
    if (x == hatX_ && y == hatY_) return;
    if (bp::rampRestarts(use_, hatX_, hatY_, x, y)) hatSince_ = nowNs;
    hatX_ = x;
    hatY_ = y;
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

void BrowserMode::trigger(bool left, uint16_t source, bool down, int64_t nowNs, std::vector<OutEvent>* out) {
    if (!bp::triggersScroll(use_)) {
        setClick(left ? BTN_RIGHT : BTN_LEFT, source, down, out);
        return;
    }
    const int was = triggerScroll();
    std::set<uint16_t>& by = scroll_[left ? 0 : 1];
    if (down) by.insert(source);
    else by.erase(source);
    if (triggerScroll() != was) scrollSince_ = nowNs;
}

const std::set<uint16_t>& BrowserMode::outputKeys() {
    static const std::set<uint16_t> keys = {KEY_ENTER, KEY_BACK, KEY_LEFTCTRL, KEY_LEFTSHIFT, KEY_TAB,
                                            KEY_R, KEY_L, KEY_T, KEY_W, KEY_B, KEY_M, KEY_F13,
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

void BrowserMode::useChanged(int64_t nowNs) {
    const bp::DpadUse now = chord_ ? bp::DpadUse::Arrows : dpadUse();
    if (bp::useRestarts(use_, hatUse_, now)) hatSince_ = nowNs;
    hatUse_ = now;
}

void BrowserMode::hatChanged(std::vector<OutEvent>* out) {
    // Arrows follow the hat/d-pad unless the cursor, the wheel or the chord owns it.
    const bool arrows = active_ && !chord_ && dpadUse() == bp::DpadUse::Arrows;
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
    scroll_[0].clear();
    scroll_[1].clear();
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
    // A Select held from before (the stick clicks' combo) lets the tab bar go below, so it is no
    // modifier either until it is pressed again.
    if (ours(BTN_SELECT)) chordDown_.insert(BTN_SELECT);
    chord_ = true;
    chordDown_.insert(static_cast<uint16_t>(combo_.linuxCode(0)));
    chordDown_.insert(static_cast<uint16_t>(combo_.linuxCode(1)));
    startArmed_ = false;
    thumbArmed_[0] = thumbArmed_[1] = false;
    // A trigger held into it: its click is let go below, and the next one waits for a new pull.
    for (const auto& a : axes_)
        if (triggerPulled(a.second)) triggerLatched_.insert(a.first);
    triggerDown_.clear();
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
        // By what is held, as the hotkey layer has it (hkcombo::step), not by what still waits for its
        // release: after a pair that came too late, one pressed again while the other stays down is
        // the chord, or nothing, but never a tab closed.
        bool partnerDown = ours(partner);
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
                bool& mode = cursor_[use_ == bp::Layout::Two ? 0 : 1];
                mode = !mode;
                cursorToggled_ = true;
                hatChanged(out);
            } else if (cursor()) setClick(BTN_LEFT, code, true, out);
            else { keyOut(KEY_ENTER, 1, out); out->push_back(OutEvent{Dev::Keys, EV_SYN, SYN_REPORT, 0}); }
            break;
        case BTN_EAST:    // B: Back (Cog: page back, else close tab, else quit)
            keyOut(KEY_BACK, 1, out);
            out->push_back(OutEvent{Dev::Keys, EV_SYN, SYN_REPORT, 0});
            break;
        case BTN_WEST:    // X
            if (cursor() && !(select && bp::selectReloads(use_))) setClick(BTN_RIGHT, code, true, out);
            else chord(KEY_R, false, out);
            break;
        case BTN_NORTH:   // Y: no bookmarks in Cog; block ads, or with Select a phone's or a computer's pages
            chord(select ? KEY_M : KEY_B, true, out);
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
        case BTN_TR2:
        case BTN_TL2: trigger(code == BTN_TL2, code, true, nowNs, out); break;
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

void BrowserMode::release(uint16_t code, int64_t nowNs, std::vector<OutEvent>* out) {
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
        case BTN_TR2:
        case BTN_TL2: trigger(code == BTN_TL2, code, false, nowNs, out); break;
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
    wheelX_ = wheelY_ = 0;
    startArmed_ = chord_ = false;
    thumbArmed_[0] = thumbArmed_[1] = false;
    chordDown_.clear();
    if (on) {
        hatX_ = hatY_ = 0;   // a d-pad held into it does nothing until it moves
        bool padOut = false;
        for (uint16_t k : held_)
            if (suppressed_.insert(k).second) {
                out->push_back(OutEvent{Dev::Pad, EV_KEY, k, 0});
                padOut = true;
            }
        for (auto& a : axes_) {
            if (triggerPulled(a.second)) triggerLatched_.insert(a.first);
            if (a.second.value == a.second.rest) continue;
            out->push_back(OutEvent{Dev::Pad, EV_ABS, a.first, a.second.rest});
            padOut = true;
        }
        if (padOut) out->push_back(OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0});
        nextStep_ = moving() ? nowNs : -1;
        return;
    }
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

// Whether a tick would move or scroll anything.
bool BrowserMode::moving() const {
    if (!active_ || chord_) return false;
    if ((hatX_ || hatY_) && dpadUse() != bp::DpadUse::Arrows) return true;
    if (triggerScroll()) return true;
    if (std::hypot(stickPart(ABS_RX), stickPart(ABS_RY)) > kCursorDeadZone) return true;
    const double lx = stickPart(ABS_X), ly = stickPart(ABS_Y);
    if (bp::leftStickPoints(use_)) return std::hypot(lx, ly) > kCursorDeadZone;
    return std::fabs(lx) > kScrollDeadZone || std::fabs(ly) > kScrollDeadZone;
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
                        if (e.code == BTN_DPAD_LEFT) setHat(-1, hatY_, nowNs);
                        if (e.code == BTN_DPAD_RIGHT) setHat(1, hatY_, nowNs);
                        if (e.code == BTN_DPAD_UP) setHat(hatX_, -1, nowNs);
                        if (e.code == BTN_DPAD_DOWN) setHat(hatX_, 1, nowNs);
                    }
                    press(e.code, nowNs, &made);
                }
            } else {
                held_.erase(e.code);
                const bool wasSuppressed = suppressed_.erase(e.code) > 0;
                if (isDpadKey(e.code)) {
                    if (e.code == BTN_DPAD_LEFT && hatX_ < 0) setHat(0, hatY_, nowNs);
                    if (e.code == BTN_DPAD_RIGHT && hatX_ > 0) setHat(0, hatY_, nowNs);
                    if (e.code == BTN_DPAD_UP && hatY_ < 0) setHat(hatX_, 0, nowNs);
                    if (e.code == BTN_DPAD_DOWN && hatY_ > 0) setHat(hatX_, 0, nowNs);
                }
                if (active_ && !wasSuppressed) release(e.code, nowNs, &made);
            }
        } else {
            Axis& axis = axes_[e.code];
            axis.value = e.value;
            if (e.code == ABS_HAT0X) setHat(sign(e.value), hatY_, nowNs);
            if (e.code == ABS_HAT0Y) setHat(hatX_, sign(e.value), nowNs);
            if (active_ && (e.code == ABS_HAT0X || e.code == ABS_HAT0Y)) hatChanged(&made);
            if (active_ && axis.trigger) {
                const bool was = triggerDown_.count(e.code) > 0;
                if (chord_ || triggerLatched_.count(e.code)) {
                    // The hotkey layer's pull (during the chord), or one held since a chord or a switch:
                    // no click until it has been let go.
                    if (triggerPulled(axis)) triggerLatched_.insert(e.code);
                    else triggerLatched_.erase(e.code);
                } else if (nanotrig::pressed(was, e.value, nanotrig::pressPoint(axis.min, axis.max),
                                             nanotrig::releasePoint(axis.min, axis.max)) != was) {
                    if (was) triggerDown_.erase(e.code);
                    else triggerDown_.insert(e.code);
                    trigger(e.code == ABS_Z, e.code, !was, nowNs, &made);
                }
            }
        }
        if (!active_) kept.push_back(e);
    }
    if (tagPending) kept.push_back(tag);
    useChanged(nowNs);
    if (active_ && moving() && nextStep_ < 0) nextStep_ = nowNs;
    kept.insert(kept.end(), made.begin(), made.end());
    *evs = std::move(kept);
}

void BrowserMode::tick(int64_t nowNs, std::vector<OutEvent>* out) {
    if (!active_ || nextStep_ < 0 || nowNs < nextStep_) return;
    nextStep_ = nowNs + kTickNs;
    if (chord_) {   // the hotkey layer's while the chord is held: no pointer or scroll
        fx_ = fy_ = fw_ = fh_ = 0;
        wheelX_ = wheelY_ = 0;
        nextStep_ = -1;   // filter() starts the steps again
        return;
    }
    // The cursor: the right stick, on a square curve for precision near the centre. On a device whose one
    // stick is the left, that one too.
    double dx = 0, dy = 0, sx = 0, sy = 0;
    const auto point = [&](uint16_t x, uint16_t y) {
        const double px = stickPart(x), py = stickPart(y);
        const double mag = std::hypot(px, py);
        if (mag <= kCursorDeadZone) return;
        dx += px * mag * kCursorSpeed;
        dy += py * mag * kCursorSpeed;
    };
    point(ABS_RX, ABS_RY);
    if (bp::leftStickPoints(use_)) point(ABS_X, ABS_Y);
    // The wheel: the left stick, where it is not the cursor's, on the same curve per axis.
    if (!bp::leftStickPoints(use_)) {
        const double wx = stickPart(ABS_X), wy = stickPart(ABS_Y);
        if (std::fabs(wx) > kScrollDeadZone) sx = wx * std::fabs(wx) * kScrollSpeed;
        if (std::fabs(wy) > kScrollDeadZone) sy = wy * std::fabs(wy) * kScrollSpeed;
    }
    // The d-pad as the cursor or the wheel (dpadUse), and L2/R2 as the wheel, faster the longer they are held.
    const auto speedAt = [&](double min, double max, int64_t since) {
        return min + (max - min) * bp::ramp(double(nowNs - since) / 1e6);
    };
    int wheelX = 0, wheelY = triggerScroll();
    if (wheelY) sy += wheelY * speedAt(kDpadScrollMin, kDpadScrollMax, scrollSince_);
    if (hatX_ || hatY_) {
        const bp::DpadUse what = dpadUse();
        if (what == bp::DpadUse::Scroll) {
            const double speed = speedAt(kDpadScrollMin, kDpadScrollMax, hatSince_);
            sx += hatX_ * speed;
            sy += hatY_ * speed;
            wheelX = hatX_;
            if (hatY_) wheelY = hatY_;
        } else if (what == bp::DpadUse::Pointer) {
            const double speed = speedAt(kDpadCursorMin, kDpadCursorMax, hatSince_) * bp::diagonal(use_, hatX_, hatY_);
            dx += hatX_ * speed;
            dy += hatY_ * speed;
        }
    }
    fx_ += dx;
    fy_ += dy;
    // A direction that stopped keeps no part of a step for the next time.
    fw_ = sy == 0 ? 0 : fw_ - sy;
    fh_ = sx == 0 ? 0 : fh_ + sx;
    if (bp::stepsAtOnce(use_, wheelY_, wheelY)) fw_ = -wheelY;
    if (bp::stepsAtOnce(use_, wheelX_, wheelX)) fh_ = wheelX;
    wheelX_ = wheelX;
    wheelY_ = wheelY;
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
