// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/TriggerGate.h"

#include <algorithm>

namespace padd {

void TriggerGate::configure(TriggerSide left, TriggerSide right) {
    sides_[0] = Side{};
    sides_[1] = Side{};
    sides_[0].cfg = left;
    sides_[1].cfg = right;
    chord_ = false;
}

int TriggerGate::onAxis(int t, int v255, std::vector<KeyEdge>* edges, bool* drop) {
    Side& s = side(t);
    if (!s.cfg.present) {
        if (drop) *drop = false;
        return v255;
    }
    s.value = std::max(0, std::min(255, v255));
    if (s.value >= kTriggerPress) {
        s.held = true;
    } else if (s.value < kTriggerRelease) {
        s.held = false;
        s.suppressed = false;
        if (s.passThrough) {
            // Let go during the chord: from here the chord has it.
            s.passThrough = false;
            if (chord_) s.blocked = true;
        } else if (!chord_) {
            s.blocked = false;  // the tail of a chord's pull, let go at last
        }
    }
    if (!s.cfg.hasKey && !s.suppressed) {
        if (s.held && !s.syntheticDown) {
            s.syntheticDown = true;
            if (edges) edges->push_back({s.cfg.keyCode, true});
        } else if (!s.held && s.syntheticDown) {
            s.syntheticDown = false;
            if (edges) edges->push_back({s.cfg.keyCode, false});
        }
    }
    if (drop) *drop = s.blocked;
    return output(t);
}

void TriggerGate::setChord(bool on, std::vector<std::pair<int, int>>* outputs) {
    if (on == chord_) return;
    const int before[2] = {output(0), output(1)};
    chord_ = on;
    for (int t = 0; t < 2; ++t) {
        Side& s = side(t);
        if (!s.cfg.present) continue;
        if (on) {
            // Held from before, and the game's then (not still held back from an earlier
            // chord): it stays the game's until let go. Anything else is the chord's.
            s.passThrough = s.held && !s.blocked;
            s.blocked = !s.passThrough;
        } else {
            s.passThrough = false;
            // Still pulled past the release point: held back until let go, so the game
            // never sees the tail of the chord's pull.
            s.blocked = s.blocked && s.value >= kTriggerRelease;
        }
        if (outputs && output(t) != before[t]) outputs->push_back({t, output(t)});
    }
}

void TriggerGate::reset() {
    chord_ = false;
    for (Side& s : sides_) {
        s.passThrough = false;
        s.blocked = s.blocked && s.value >= kTriggerRelease;
        if (s.syntheticDown) {
            s.syntheticDown = false;
            s.suppressed = true;
        }
    }
}

void TriggerGate::releaseKeys(std::vector<KeyEdge>* edges) {
    for (Side& s : sides_) {
        if (!s.syntheticDown) continue;
        s.syntheticDown = false;
        s.suppressed = true;
        if (edges) edges->push_back({s.cfg.keyCode, false});
    }
}

void TriggerGate::adopt(int t, int v255) {
    Side& s = side(t);
    if (!s.cfg.present) return;
    s.value = std::max(0, std::min(255, v255));
    s.held = s.value >= kTriggerPress;
    s.syntheticDown = false;
    s.suppressed = s.held;
    s.passThrough = chord_ && s.held;
    s.blocked = chord_ && !s.passThrough;
}

}  // namespace padd
