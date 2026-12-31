// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Browser Mode (CU-BROWSER): player 1's pad drives the browser in front, as gammapad's
// BrowserMode does on Android (nano/ps3xmb/buttonmap/browser.json is the table):
//   A Enter (cursor mode: left click), B Back (KEY_BACK), X Refresh (Ctrl+R; cursor: right
//   click), Y block ads on/off (Ctrl+Shift+B; Cog has no bookmarks), Select+Y a phone's or a
//   computer's pages (Ctrl+Shift+M; CU-BROWSER-SPEED), L1/R1 previous/next tab (Ctrl+Shift+Tab/Ctrl+Tab),
//   L3 close tab (Ctrl+W), R3 new tab (Ctrl+T), R2/L2 left/right click, left stick scroll, right
//   stick cursor, d-pad arrows (cursor mode: move the cursor), Start address bar (Ctrl+L),
//   Select nothing on its own (it shows Cog's tab bar while held, KEY_F13),
//   Select+L1/R1 close/new tab, Select+d-pad scroll, Select+A cursor mode on/off. On a low-memory
//   device (NanoLowMem.h's rule, read by the daemon) the tab outputs are silent: one page only.
//   Select + X is Refresh in cursor mode too.
//
// That is the layout for two sticks. A device that lacks one has another (nano/NanoBrowserPad.h, CU-BROWSER-PADS), in
// cursor mode from the start of each browser: with one stick, that stick is the cursor and the d-pad scrolls (with
// Select: arrows); with none, the d-pad is the cursor and L2/R2 scroll up and down while held. An external controller
// used as player 1 has the layout for two; the layout changes with the pad in hand (use).
//
//   Mouse Mode is off while this runs (Router). Cursor mode stays as it was left when the menu opens over
//   the browser or another program comes to the front, as on Android; Router has the banner said.
//
// Speeds and dead zones are gammapad's BrowserMode's own, not Mouse Mode's rows: the constants in
// BrowserMode.cpp.
//
// The hotkey combo (hkcombo::resolve; Off by default, L3 + R3 or Start + Select), as gammapad's
// BrowserMode::onButton has it: the hotkey layer upstream (core/Chords.h) sees the combo's buttons
// and, over the browser, lets the two through to here, where they only must not act (Chords::setBrowser).
// Start or a stick click
// that is not one of the combo's acts on its press; one that is waits for its release and is
// dropped when the other is pressed meanwhile, however long after: no timer decides (CU-HOTKEY-HOLD-2).
// Both of the combo's buttons down: the chord. What either was
// waiting to do is dropped, every output held is let go, and nothing pressed until both are up
// does anything; a trigger pulled then, or held into it, clicks nothing until it has been let go, and
// a Select held into it is nothing until it is pressed again.
//
// Pure, like MouseMode: Thimsy Gamepad's output events in (Router::emitPad), keys on Thimsy Keys
// and pointer/wheel on Thimsy Virtual Mouse out. A switch either way is clean: turning on lets
// the pad go of what it takes, turning off releases every output it holds, and a button, trigger or
// d-pad held across a switch is dropped until let go. A stick held across it moves on at once.
#pragma once

#include <linux/input.h>   // BTN_SELECT in selectHeld

#include <cstdint>
#include <map>
#include <set>
#include <vector>

#include "NanoBrowserPad.h"
#include "NanoHotkeyCombo.h"
#include "core/Merger.h"

namespace padd {

class BrowserMode {
 public:
    static constexpr int64_t kTickNs = 16000000;   // the pointer's step, as Mouse Mode's

    // own: the layout of the device's own pad, in use until an external controller is.
    void configure(const Layout& layout, android::browserpad::Layout own, bool lowMemory);
    void setLowMemory(bool low) { lowMemory_ = low; }
    // The hotkey combo in effect (Chords' config().combo), and whether Start + Select is one beside it
    // (Chords::startSelectToo); a change drops a chord in progress.
    void setCombo(const android::hkcombo::Combo& combo, bool startSelectToo);

    // Every key Browser Mode can send on Thimsy Keys (io/UinputSink.cpp's thimsyKeysSetup declares
    // them all: uinput drops a code the device did not declare).
    static const std::set<uint16_t>& outputKeys();

    bool active() const { return active_; }
    bool cursorMode() const { return cursor(); }
    // The layout in use.
    android::browserpad::Layout padLayout() const { return use_; }
    // A browser has just been started: a layout for a device that lacks a stick begins in cursor mode again.
    void opened() { cursor_[1] = true; }
    // Thimsy Gamepad's events that one of player 1's pads caused, before filter() gets them. True when they say
    // that the player uses it: a press, or a stick past half way. The layout is then that pad's, unless something
    // is still held.
    bool use(bool external, const std::vector<OutEvent>& evs);
    // Select + A since the last call: true once per switch (cursorMode() is the new state).
    bool takeCursorToggle() { const bool t = cursorToggled_; cursorToggled_ = false; return t; }
    void setActive(bool on, int64_t nowNs, std::vector<OutEvent>* out);

    // Thimsy Gamepad's events, about to be written: what Browser Mode takes is consumed and
    // turned into keys/clicks; everything else passes. State is followed on or off.
    void filter(std::vector<OutEvent>* evs, int64_t nowNs);
    // The pointer/scroll step when one is due.
    void tick(int64_t nowNs, std::vector<OutEvent>* out);
    int64_t nextDeadlineNs() const;

 private:
    struct Axis { int32_t min = 0, max = 0, rest = 0, value = 0; bool trigger = false; };
    static double partOf(const Axis& a);   // how far a stick's axis is over, -1 to 1
    double stickPart(uint16_t code) const;
    // Nothing of the pad is held or pushed past half way.
    bool idle() const;
    // Cursor mode of the layout in use: a device's own and an external controller's are kept apart.
    bool cursor() const { return cursor_[use_ == android::browserpad::Layout::Two ? 0 : 1]; }
    android::browserpad::DpadUse dpadUse() const {
        return android::browserpad::dpadUse(use_, cursor(), selectHeld());
    }
    // L2 or R2 (BTN_ or ABS_ code: source) went down or up: a click, or the wheel where triggers scroll.
    void trigger(bool left, uint16_t source, bool down, int64_t nowNs, std::vector<OutEvent>* out);
    int triggerScroll() const { return (scroll_[1].empty() ? 0 : 1) - (scroll_[0].empty() ? 0 : 1); }
    // The trigger is at or above the point where it lets go.
    bool triggerPulled(const Axis& a) const;
    void setHat(int x, int y, int64_t nowNs);
    bool held(uint16_t code) const { return held_.count(code) && !suppressed_.count(code); }
    // Held, and not the chord's.
    bool ours(uint16_t code) const { return held(code) && !chordDown_.count(code); }
    // Select as Browser Mode's (tab bar, scroll, its chords).
    bool selectHeld() const { return ours(BTN_SELECT); }
    // The hotkey combo this button is one of, null for none.
    const android::hkcombo::Combo* comboOf(uint16_t code) const;
    void startChord(const android::hkcombo::Combo& combo, std::vector<OutEvent>* out);
    void releaseOutputs(std::vector<OutEvent>* out);
    void thumbShortcut(uint16_t code, std::vector<OutEvent>* out);
    void keyOut(uint16_t code, int value, std::vector<OutEvent>* out);
    void chord(uint16_t code, bool shift, std::vector<OutEvent>* out);   // Ctrl(+Shift)+code tap
    void setClick(uint16_t button, uint16_t source, bool down, std::vector<OutEvent>* out);
    void press(uint16_t code, int64_t nowNs, std::vector<OutEvent>* out);
    void release(uint16_t code, int64_t nowNs, std::vector<OutEvent>* out);
    void hatChanged(std::vector<OutEvent>* out);
    // The held d-pad may do something else now: it starts slowly again (browserpad::useRestarts).
    void useChanged(int64_t nowNs);
    bool moving() const;

    bool active_ = false;
    bool cursor_[2] = {false, true};   // for two sticks, and where one is missing
    bool cursorToggled_ = false;
    android::browserpad::Layout own_ = android::browserpad::Layout::Two;
    android::browserpad::Layout use_ = android::browserpad::Layout::Two;
    bool lowMemory_ = false;
    std::set<uint16_t> keys_;        // pad keys present
    std::map<uint16_t, Axis> axes_;
    std::set<uint16_t> held_;        // pad keys held now
    std::set<uint16_t> suppressed_;  // held across a switch
    std::set<uint16_t> triggerDown_;
    std::set<uint16_t> triggerLatched_;
    std::map<uint16_t, std::set<uint16_t>> clicks_;   // BTN_LEFT/RIGHT -> sources
    std::set<uint16_t> scroll_[2];   // L2 and R2 as the wheel, up and down: what holds each
    int64_t scrollSince_ = 0;        // when that direction began
    std::set<uint16_t> keysOut_;     // Thimsy Keys held by us
    android::hkcombo::Combo combo_;
    bool startSelectToo_ = false;    // Start + Select is a combo as well
    bool startArmed_ = false;        // Start as the combo's: Ctrl+L on its release
    bool thumbArmed_[2] = {false, false};   // L3/R3 as the combo's: the shortcut on release
    bool chord_ = false;             // both of the combo's buttons went down together
    android::hkcombo::Combo chordCombo_;   // which two
    std::set<uint16_t> chordDown_;   // pressed during the chord (its two among them): no action
    int hatX_ = 0, hatY_ = 0;        // d-pad state as arrows/scroll/cursor see it
    int64_t hatSince_ = 0;           // the pointer and scroll speed up from here (browserpad::rampRestarts)
    android::browserpad::DpadUse hatUse_ = android::browserpad::DpadUse::Arrows;   // what it did at the last event
    int wheelX_ = 0, wheelY_ = 0;    // the way the d-pad and L2/R2 scrolled at the last step
    int64_t nextStep_ = -1;
    double fx_ = 0, fy_ = 0, fw_ = 0, fh_ = 0;
};

}  // namespace padd
