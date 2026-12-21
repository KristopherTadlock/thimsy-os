// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Analog triggers during a hotkey chord (docs/linux/design/parity-10-padd-triggers.md;
// HOTKEYS.md item 7, the owner's decision of 2026-12-16). Pure: no I/O, no clock. Written from
// the documented rules of Android's gammapad TriggerGate, not copied: padd is MIT.
//
// One instance per padd device (a Mirror, the Merger), two triggers: 0 left, 1 right, on the
// 0..255 scale scaleTrigger gives. A side with no key of its own (an xpad pad's ABS_Z/ABS_RZ
// with no BTN_TL2/BTN_TR2) gets a synthetic key edge for the hotkey layer at half travel, let
// go below three eighths, so function + L2/R2 fires from it; the edge is the hook's only and
// is never declared or emitted to a game. While a trigger chord is on (core/Chords.h's
// triggerChord) a trigger the chord took reads 0 for the game. A trigger already held when
// the chord started stays the game's until it is let go below three eighths; from then on the
// chord has it. A trigger still pulled when the chord ends stays held back until it is let
// go, so the game never sees the tail of a hotkey pull.
#pragma once

#include <cstdint>
#include <utility>
#include <vector>

#include "core/Merger.h"  // KeyEdge, kTriggerPress, kTriggerRelease

namespace padd {

struct TriggerSide {
    bool present = false;   // the device has this trigger axis
    bool hasKey = false;    // and a real key for it (BTN_TL2/BTN_TR2): no synthetic edge then
    uint16_t keyCode = 0;   // the synthetic edge's code (BTN_TL2 / BTN_TR2)
};

class TriggerGate {
 public:
    // Clears every side's state and the chord.
    void configure(TriggerSide left, TriggerSide right);

    // The out-parameters below (edges, drop, outputs) may be null. padd's devices (Mirror,
    // Merger) pass null and read the state back in their own flush instead -- syntheticDown()
    // into the hook's key set, blocked() into the axis they write -- because a device emits the
    // difference between what it should show and what it showed, never single edges; the
    // out-parameters give the same answers edge by edge, for the gate's own tests.

    // A trigger's value on 0..255. Returns the value games see on the same scale (0 while the
    // chord has it); *drop, when given, is whether the value is held back. Appends a synthetic
    // KeyEdge when a side with no key of its own crosses a threshold.
    int onAxis(int t, int v255, std::vector<KeyEdge>* edges, bool* drop = nullptr);

    // The chord state from Chords. Appends (trigger, game value) for each output that
    // changes: a 0 for a trigger the chord takes, the raw value back for one it lets go.
    // There is no separate reset for lost input, as gammapad's TriggerGate has: the Router
    // turns the chord off here whenever Chords' triggerChord() goes false (a game ending, the
    // menu, a pad's keys gone), and a lost pad goes through releaseKeys (Mirror::drop).
    void setChord(bool on, std::vector<std::pair<int, int>>* outputs);

    // Just after the chord came on: trigger t was not the game's then, because the hotkey layer
    // keeps its L2/R2 key (a chord press in the function button's own report, which the Router
    // turns on only after that report; or a Custom Button Action's rule), so it is the chord's,
    // as any trigger not the game's at a chord's start is, and not let through as held from
    // before. Nothing for a side not let through, or with no chord.
    void claim(int t);

    // The pad went away: appends the release of each synthetic key still sent, and no synthetic
    // key is sent again until its trigger is let go and pulled afresh.
    void releaseKeys(std::vector<KeyEdge>* edges);

    // A trigger held when its device takes the pad (a Mirror's adopting sync, a merged pad
    // attaching): it counts as held from before, so a chord already on lets it through until
    // it is let go, and its synthetic key is unseen until it is released and pulled afresh.
    void adopt(int t, int v255);

    bool chord() const { return chord_; }
    bool present(int t) const { return side(t).cfg.present; }
    // The game is not seeing this trigger's value now.
    bool blocked(int t) const { return side(t).blocked; }
    // Its synthetic key is sent to the hotkey layer now.
    bool syntheticDown(int t) const { return side(t).syntheticDown; }
    uint16_t keyCode(int t) const { return side(t).cfg.keyCode; }
    // The value games see for it now, on 0..255.
    int output(int t) const { return side(t).blocked ? 0 : side(t).value; }

 private:
    struct Side {
        TriggerSide cfg;
        int value = 0;             // last value seen, 0..255
        bool held = false;         // past the press point, until below the release point
        bool blocked = false;      // the chord (or its tail) has it: games read 0
        bool passThrough = false;  // held when the chord started: the game's until let go
        bool syntheticDown = false;
        bool suppressed = false;   // adopted or taken back: no synthetic key until let go
    };
    Side& side(int t) { return sides_[t == 1 ? 1 : 0]; }
    const Side& side(int t) const { return sides_[t == 1 ? 1 : 0]; }

    Side sides_[2];
    bool chord_ = false;
};

}  // namespace padd
