// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// padd's half of Start+Select LED (docs/linux/DECISIONS.md CU-RGB-LED-7 and CU-RGB-LED-12): while
// persist.gammaos.startselectled is "1", padd publishes sys.thimsy.padd.startselect, "1" while Start
// and Select are held together on one pad and "0" after, which thimsy-session's Leds module flashes
// the LEDs on. Pure: key edges come in, the value to write goes out.
//
// Its input is the key hook's edges (core/Merger.h's KeyHook), each batch with its controller, as the
// hotkey layer gets them: Thimsy Gamepad's by position (BTN_START, BTN_SELECT), a mirror's in its own
// codes. Every code family padd mirrors (gamepad.rst, xpad, 045e:02e0) sends BTN_START and
// BTN_SELECT for those two buttons, so the codes are read as they come.
//
// The cost: a look at each key edge, and a store write only when the answer changes. With the
// setting off nothing is written at all; turning it off while the chord is held writes "0" once.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/Merger.h"

namespace padd {

class StartSelect {
 public:
    // persist.gammaos.startselectled is "1" (Android's getInt reads 0 or 1; Nano stores "0" or "1").
    static bool enabledValue(const std::string& v) { return v == "1"; }

    void setEnabled(bool on) { enabled_ = on; }
    bool enabled() const { return enabled_; }
    // One batch of key edges from one controller.
    void keys(int controller, const std::vector<KeyEdge>& edges);
    // Some of a controller's keys went without a release (the merged pad left Thimsy Gamepad).
    void keysGone(int controller, const std::set<uint16_t>& codes);
    // Start and Select are held together on one pad.
    bool together() const;
    // The value to write to sys.thimsy.padd.startselect when it differs from the last one taken:
    // "1" when the setting is on and the chord is held, "0" when that ends. False: nothing to write.
    // A "0" is written only after a "1": with the setting off the key is never touched.
    bool take(std::string* value);

 private:
    bool enabled_ = false;
    bool published_ = false;                  // the last value taken was "1"
    std::map<int, std::set<uint16_t>> held_;  // controller -> BTN_START, BTN_SELECT held
};

}  // namespace padd
