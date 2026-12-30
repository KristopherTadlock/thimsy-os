/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * The sticks and the d-pad's hat during a hotkey chord (HOTKEYS.md; docs/linux/DECISIONS.md
 * CU-HOTKEY-HOLD-5). The owner, 2026-12-30: "Executing a hotkey should not push control to the game or
 * app." The hotkey layers hear keys only, so what an axis does during a chord is decided where the axes
 * pass: thimsy-padd's Merger and gammapad's output. The triggers have NanoTriggerGate.h.
 *
 * Dual-licensed (Apache-2.0 OR MIT) so the MIT thimsy-padd may compile it (decision I5). Header only,
 * plain C++17, no global state. Held to test/fixtures/devkeys/cases.json's "chord_axes" by Nano's
 * NanoHotkeyCombo_test and padd's shared_cases_test.
 */
#pragma once

#include <cstdint>
#include <cstdlib>

namespace nanochord {

// How far off its rest a control is, in thousandths of its way. The hat is 0 or 1000.
constexpr int kMovedAt = 250;   // from here on it is moved
constexpr int kRestBelow = 187;  // moved, it counts as let go below this

// One axis's part of it: value from min to max, resting at rest.
inline int deflection(int32_t value, int32_t rest, int32_t min, int32_t max) {
    const int64_t d = (int64_t)value - rest;
    const int64_t way = d < 0 ? (int64_t)rest - min : (int64_t)max - rest;
    if (way <= 0) return 0;
    const int64_t part = (d < 0 ? -d : d) * 1000 / way;
    return part > 1000 ? 1000 : (int)part;
}

// One control: a stick (the larger of its two axes' deflections) or the hat. While the chord is on, a control
// at rest is the chord's and reads rest for the game. One already moved when the chord began stays the
// game's until it is let go; from then on the chord has it. One still moved as the chord ends stays held
// back until it is let go, so the game never sees the tail.
class ChordAxis {
public:
    void setChord(bool on) {
        if (on == mChord) return;
        mChord = on;
        if (on) mBlocked = mBlocked || !mMoved;
        else mBlocked = mBlocked && mMoved;
    }
    // The control is this far off its rest now.
    void update(int deflected) {
        mMoved = mMoved ? deflected >= kRestBelow : deflected >= kMovedAt;
        if (!mMoved) mBlocked = mChord;
    }
    // The game sees it at rest now.
    bool blocked() const { return mBlocked; }
    // Another reader takes over (a menu): what was held back is forgotten. The chord stays as it is.
    void forget() { mBlocked = false; }

private:
    bool mChord = false;
    bool mMoved = false;
    bool mBlocked = false;
};

}  // namespace nanochord
