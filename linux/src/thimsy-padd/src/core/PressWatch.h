// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Which of a pad's own events is a press, for the External Controllers sub-section's "press a button to
// find it" (sys.thimsy.padd.pressed; player_slots_plan.md 10.4 and 19). It reads the pad's events before
// ABXY Swap, remaps, the menu and the player gate, so a controller is found whichever player it is, a
// waiting one too. What counts is gammapad's own rule (core/PadSlots.h's countedKeyPress, countedHat and
// triggerCrossed): a button, a new direction of the d-pad, an analog trigger pulled past half; never a
// stick, a release or autorepeat, nor the handheld's function, volume and power keys. Pure, and asked only
// while identify is on.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

#include "NanoPadStandard.h"
#include "core/Calibrate.h"
#include "core/PadSpec.h"

namespace padd {

class PressWatch {
 public:
    PressWatch() = default;
    // An external pad: its codes by position, as a player's device takes them (core/Merger.h's mergedRoutes).
    static PressWatch external(const SourceCaps& caps, android::bmap::PadCodes codes);
    // One of the built-in pad's sources, by device.json. Its function button never counts.
    static PressWatch builtIn(const PadSpec& spec, int source, const std::optional<SourceCaps>& caps);

    // One event of the node: true when it is a press.
    bool event(uint16_t type, uint16_t code, int32_t value);
    // Forgets what is held (identify turned on or off).
    void reset();

 private:
    struct Trigger {
        AxisRange range;
        bool held = false;
    };
    std::map<uint16_t, Target> keys_;       // the node's key -> the gamepad.rst button or d-pad direction
    std::map<uint16_t, Trigger> triggers_;  // its analog triggers
    int hatX_ = 0, hatY_ = 0, hatDir_ = 4;  // 4: centred (core/PadSlots.h's hatDirection)
    bool hat_ = false;
};

}  // namespace padd
