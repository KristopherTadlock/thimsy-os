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
// The controls are those of gammapad's MouseMode.cpp, each button by its position (gamepad.rst's codes, after
// ABXY Swap):
//   - the left stick moves the pointer (Stick Speed, px per 16 ms at full tilt, by the square of the tilt),
//     and so does the d-pad (D-Pad Speed), on the RG ARC the only pointer there is;
//   - the right stick scrolls (Scroll Speed, tenths of a wheel notch per 16 ms at full tilt). Without one
//     nothing scrolls: Android has no other way either;
//   - the bottom face button is the left mouse button and the top one the right, each held to drag;
//   - the right face button is Back: KEY_BACK on Thimsy Keys, held as long as it is, as Browser Mode's;
//   - the left face button held makes the pointer Boost times as fast (1.5x to 4x), not the wheel.
// The RG ARC's own buttons come here as an Xbox pad's of their letters (facesByPrint): A, Y, B and X.
// Nothing else of Thimsy Gamepad reaches the game while it is on, but L1, R1, Start and Select once all four
// are held, as on Android: RetroArch opens its menu by them (over an emulator whose menu padd opens,
// core/Chords keeps the last of them back). What does not come through here as a pad event works on: the
// function button and every hotkey (the merger's key hook hears them first), volume and the taps on Thimsy
// Keys, a gamepad button a Custom Button Action taps (Router::tapPad: it is the game's, as on Android), and the
// menu's tap. The device's own Back button is not one of these controls and still goes to the game (configure).
//
// Pure: Thimsy Gamepad's output events in (Router::emitPad), what the game and the mouse get out, and
// the motion on a 16 ms tick while something moves. A switch in either direction is clean for the
// game: turning on lets go of what it holds and centres its axes; turning off lets the mouse and Back go
// and gives the game the axes as they are now, and a key held across a switch is dropped until it is let go.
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
    // Dead zones, of each axis' half range (gammapad's).
    static constexpr double kPointerDeadZone = 4096.0 / 32767.0;
    static constexpr double kWheelDeadZone = 6000.0 / 32767.0;

    // Thimsy Gamepad's layout (its keys and its axes' ranges). back: the code the device's own Back button has
    // there (PadSpec::back; -1: it has none), which is let through.
    void configure(const Layout& layout, int back = -1);
    void setConfig(const MouseConfig& c) { cfg_ = c; }
    const MouseConfig& config() const { return cfg_; }

    bool active() const { return active_; }
    // Turns it on or off. Out: on, the game's releases and centred axes (Dev::Pad); off, the releases of the
    // mouse (Dev::Mouse) and Back (Dev::Keys) and the game's axes as they are now. Nothing when it does not change.
    void setActive(bool on, int64_t nowNs, std::vector<OutEvent>* out);

    // Thimsy Gamepad's events, about to be written: what it consumes is taken out (with a face
    // button's source tag and a report left empty), and what its buttons do is added (Dev::Mouse, Dev::Keys).
    // Every other device's events pass. The state of what it consumes is followed on or off.
    void filter(std::vector<OutEvent>* evs, int64_t nowNs);
    // Thimsy Gamepad's events that are no press for Mouse Mode (Browser Mode takes them before filter() can see
    // them, or the pad's settings change with the mode): only what is held and where the axes are is followed,
    // so Mouse Mode knows the pad as it is when it next turns on or off.
    void follow(const std::vector<OutEvent>& evs);

    // Player 1's key edges (the key hook's): the combo. allowed: Controller Bindings on and a game in
    // front, with no menu of Nano's over it. The press that completes the combo must be one that is allowed.
    // Start held as well is no combo of Mouse Mode's: Start + Select + R1 saves, and with L1 it is RetroArch's.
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

 private:
    struct Axis {
        int32_t min = 0, max = 0, rest = 0;
        int32_t value = 0;
    };
    double stickPart(uint16_t code) const;   // -1..1, from rest
    bool pushed(uint16_t x, uint16_t y, double deadZone) const;  // a stick, on either axis
    bool down(uint16_t key) const;           // held, and pressed since the last switch
    bool lastOfFour(uint16_t key) const;     // key, just pressed, is one of L1, R1, Start and Select, and all are held
    int dpad(uint16_t hat, uint16_t less, uint16_t more) const;  // -1, 0 or 1, from its hat or its keys
    bool moving() const;

    MouseConfig cfg_;
    bool active_ = false;
    std::map<uint16_t, Axis> axes_;    // Thimsy Gamepad's axes
    std::set<uint16_t> keys_;          // its keys, but for the device's own Back
    std::set<uint16_t> held_;          // keys held now
    std::set<uint16_t> suppressed_;    // held across a switch: dropped until let go
    std::set<uint16_t> pressed_;       // keys holding down a mouse button or Back
    std::set<uint16_t> given_;         // of L1, R1, Start and Select, those the game has while it is on
    int64_t nextStep_ = -1;
    double fx_ = 0, fy_ = 0, fw_ = 0, fh_ = 0;  // fractions carried between steps
    // The combo.
    bool selectHeld_ = false, r1Held_ = false, startHeld_ = false;
    int64_t comboSince_ = -1;
    bool comboFired_ = false;
};

}  // namespace padd
