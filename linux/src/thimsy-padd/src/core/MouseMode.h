// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Mouse Mode (PADD-MOUSE; FEATURE-GAPS C-6; docs/linux/DECISIONS.md CU-PADD-MOUSE-1 to 6): player 1's
// controls drive a pointer, "Thimsy Virtual Mouse", as nano-144's gammapad does over an app. On Linux
// it is for a game that wants a mouse (a point-and-click port, a PC game).
//
// The switch is nano-144's: sys.gammaos.gamepad.mouse_active, which Nano's Control Center Mouse tile
// flips and the combo (Select + R1 held 2 s, the combo gammapad's MouseMode watches) toggles; padd
// writes it "0" when it starts with it on and when Controller Bindings goes off (gammapad's main and
// setAllowed). It acts only while a game is in front: at the home Nano reads the pad itself, and its
// guard (NanoMenu::mouseModeHomeGuard) turns the switch off there. The speeds are Nano's Mouse Mode
// rows (persist.gammaos.gamepad.mouse_*, the defaults and lists Nano offers).
//
// The controls are nano-144's browser controls' pointer half (README "Browser controls"; gammapad's
// own MouseMode.cpp is not in this repo):
//   - the right stick moves the pointer (Stick Speed, px per 16 ms at full tilt, by the square of the tilt);
//     on a device whose own pad has only a left stick, that one does too (a right stick is then a
//     controller's). A device with no stick (the RG ARC) has a controller's two, as Android has them;
//   - the d-pad moves it too (D-Pad Speed), faster the longer it is held, up to Boost (1.5x to 4x)
//     after 1 s (on a device with no stick also with D-Pad to Analog on: Router::builtInXform);
//   - the left stick scrolls (Scroll Speed, tenths of a wheel notch per 16 ms at full tilt), where it does
//     not move the pointer;
//   - the bottom face button and R2 are the left button, the left face button and L2 the right one
//     (each held to drag).
// Those inputs leave Thimsy Gamepad while it is on; every other button still reaches the game. The sticks'
// dead zones, their curve and Scroll Speed's unit are those of gammapad's MouseMode.cpp.
//
// Pure: Thimsy Gamepad's output events in (Router::emitPad), what the game and the mouse get out, and
// the motion on a 16 ms tick while something moves. A switch in either direction is clean for the
// game: turning on lets go of what it consumes and centres its axes; turning off gives the game the
// axes as they are now, and a key held across a switch is dropped until it is let go.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/Merger.h"

namespace padd {

// Nano's Mouse Mode rows, as the store has them; a value that is not a number, or out of range, is
// the default (the rows only offer the listed values).
struct MouseConfig {
    int stickSpeed = 12;   // persist.gammaos.gamepad.mouse_stick_speed: 4..30
    int dpadSpeed = 6;     // persist.gammaos.gamepad.mouse_dpad_speed: 2..20
    int boost = 20;        // persist.gammaos.gamepad.mouse_boost: tenths, 15..40 (1.5x..4x)
    int scrollSpeed = 4;   // persist.gammaos.gamepad.mouse_scroll_speed: 1..30
    bool operator==(const MouseConfig& o) const {
        return stickSpeed == o.stickSpeed && dpadSpeed == o.dpadSpeed && boost == o.boost &&
               scrollSpeed == o.scrollSpeed;
    }
};
MouseConfig mouseConfigFrom(const std::function<std::string(const std::string&)>& get);
// sys.gammaos.gamepad.mouse_active: on for "1" (gammapad's getBool reads "1" and "true").
bool mouseWanted(const std::string& value);

class MouseMode {
 public:
    static constexpr int64_t kTickNs = 16000000;        // the pointer's step
    static constexpr int64_t kComboNs = 2000000000;     // Select + R1 held
    static constexpr int64_t kBoostRampNs = 1000000000; // the d-pad reaches Boost
    // Dead zones, of each axis' half range (gammapad's).
    static constexpr double kPointerDeadZone = 4096.0 / 32767.0;
    static constexpr double kWheelDeadZone = 6000.0 / 32767.0;

    // Thimsy Gamepad's layout (its axes' ranges). rightStick: the right stick is the pointer and the left
    // one scrolls; false on a device whose own pad has only a left stick, which is the pointer as well.
    void configure(const Layout& layout, bool rightStick);
    void setConfig(const MouseConfig& c) { cfg_ = c; }
    const MouseConfig& config() const { return cfg_; }

    bool active() const { return active_; }
    // Turns it on or off. Out: on, the game's releases and centred axes (Dev::Pad); off, the mouse's
    // releases (Dev::Mouse) and the game's axes as they are now. Nothing when it does not change.
    void setActive(bool on, int64_t nowNs, std::vector<OutEvent>* out);

    // Thimsy Gamepad's events, about to be written: what it consumes is taken out (with a face
    // button's source tag and a report left empty), and the clicks it makes are added (Dev::Mouse).
    // Every other device's events pass. The state of what it consumes is followed on or off.
    void filter(std::vector<OutEvent>* evs, int64_t nowNs);
    // Thimsy Gamepad's events while Browser Mode takes them before filter() can see them: only what is held
    // and where the axes are is followed, so Mouse Mode knows the pad as it is when it comes on next.
    void follow(const std::vector<OutEvent>& evs);

    // Player 1's key edges (the key hook's): the combo. allowed: Controller Bindings on and a game in
    // front, with no menu of Nano's over it. The press that completes the combo must be one that is allowed.
    void comboKeys(const std::vector<KeyEdge>& edges, bool allowed, int64_t nowNs);
    // Keys that left without being let go (their pad went, or is another player's now): no longer held here,
    // so a new press of the other button does not finish the combo.
    void keysGone(const std::set<uint16_t>& codes);
    // The combo was held kComboNs: true once per hold (the caller toggles the switch).
    bool takeToggle(int64_t nowNs);

    // The pointer's step (Dev::Mouse) when one is due.
    void tick(int64_t nowNs, std::vector<OutEvent>* out);
    // The next step or the combo's time; -1 when nothing moves and no combo is held.
    int64_t nextDeadlineNs() const;

    // Whether Thimsy Gamepad's event is one Mouse Mode takes (layout permitting).
    bool consumes(uint16_t type, uint16_t code) const;

 private:
    struct Axis {
        int32_t min = 0, max = 0, rest = 0;
        int32_t value = 0;
        bool trigger = false;
    };
    double stickPart(uint16_t code) const;   // -1..1, from rest
    double triggerPart(uint16_t code) const; // 0..1
    bool pushed(uint16_t x, uint16_t y, double deadZone) const;  // a stick, on either axis
    void setButton(uint16_t button, uint16_t source, bool down, std::vector<OutEvent>* out);
    void clickFromKey(uint16_t code, bool down, std::vector<OutEvent>* out);
    void clickFromTrigger(uint16_t code, std::vector<OutEvent>* out);
    bool moving() const;
    void dpadChanged(int64_t nowNs);
    bool dpadHeld() const;

    MouseConfig cfg_;
    bool active_ = false;
    bool rightStick_ = true;
    std::map<uint16_t, Axis> axes_;    // the consumed axes Thimsy Gamepad has
    std::set<uint16_t> keys_;          // the consumed keys Thimsy Gamepad has
    std::set<uint16_t> held_;          // consumed keys held now
    std::set<uint16_t> suppressed_;    // held across a switch: dropped until let go
    std::set<uint16_t> triggerLatched_;// trigger axes pulled across a switch: no click until let go
    std::map<uint16_t, std::set<uint16_t>> buttons_;  // BTN_LEFT/BTN_RIGHT -> the inputs holding it
    std::set<uint16_t> triggerDown_;   // trigger axes past the click point
    int64_t dpadSince_ = -1;           // the d-pad pushed since (-1: not pushed)
    int64_t nextStep_ = -1;
    double fx_ = 0, fy_ = 0, fw_ = 0, fh_ = 0;  // fractions carried between steps
    // The combo.
    bool selectHeld_ = false, r1Held_ = false;
    int64_t comboSince_ = -1;
    bool comboFired_ = false;
};

}  // namespace padd
