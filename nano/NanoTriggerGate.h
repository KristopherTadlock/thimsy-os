/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Analog triggers: the one point where a pull is a press, and what a trigger pulled during a hotkey chord
 * does (docs/linux/design/parity-10-padd-triggers.md; HOTKEYS.md item 7, the owner's decision of
 * 2026-12-16). thimsy-padd's core/TriggerGate and Nano's NanoTriggerKeys.h use it (OA-72, OA-73), and
 * gammapad can take it in place of its own gate after the AOSP job (TODO.md).
 *
 * Dual-licensed (Apache-2.0 OR MIT) so the MIT thimsy-padd may compile it (decision I5). Written from
 * padd's gate and the documented rules. Header only, plain C++17, no kernel or Android headers, no global
 * state. Held to test/fixtures/triggergate/cases.json by Nano's NanoTriggerGate_test and padd's
 * trigger_gate_test.
 */
#pragma once

#include <algorithm>
#include <cstdint>

namespace nanotrig {

// The press and release points of an axis from MIN to MAX: a pull of at least pressPoint (half the travel)
// presses, a value below releasePoint (three eighths) lets go.
constexpr int pressPoint(int min, int max) {
    return (int)(min + ((int64_t)max - min + 1) / 2);
}
constexpr int releasePoint(int min, int max) {
    return (int)(min + ((int64_t)max - min + 1) * 3 / 8);
}

// Whether a trigger is pressed at VALUE, pressed before or not (DOWN).
constexpr bool pressed(bool down, int value, int press, int release) {
    return down ? value >= release : value >= press;
}

// The two triggers of one pad (0 left, 1 right), each on a scale from 0 to its max.
//
// A side with no key of its own (keySent false: an axis alone) sends a key edge for the hotkey layer at the
// press point and at the release point. While a trigger chord is on (setChord: the function button, or the
// chord button, held over a game) a trigger the chord took reads 0 for the game. One already held when the
// chord started stays the game's until it is let go; from then on the chord has it. One still pulled when
// the chord ends stays held back until it is let go, so the game never sees the tail of a hotkey pull.
class ChordGate {
public:
    struct SideConfig {
        bool present = false;   // the pad has this trigger axis
        bool keySent = false;   // and sends a key for it itself: no edge is made
        int max = 255;          // the axis at full pull (0 at rest)
    };
    // What one call changed: a side's key edge (+1 pressed, -1 let go, 0 none).
    struct Edges {
        int side[2] = {0, 0};
    };

    // Clears both sides' state and the chord.
    void configure(const SideConfig& left, const SideConfig& right) {
        mSide[0] = Side();
        mSide[1] = Side();
        mSide[0].cfg = left;
        mSide[1].cfg = right;
        mChord = false;
    }

    // Side T's axis reads VALUE. output(t) is then what games see. Nothing for a side the pad lacks.
    Edges onAxis(int t, int value) {
        Edges e;
        Side& s = side(t);
        if (!s.cfg.present) return e;
        s.value = std::max(0, std::min(s.cfg.max, value));
        const int release = releasePoint(0, s.cfg.max);
        s.held = pressed(s.held, s.value, pressPoint(0, s.cfg.max), release);
        if (s.value < release) {
            s.quiet = false;
            if (s.passThrough) {
                s.passThrough = false;       // let go during the chord: from here the chord has it
                if (mChord) s.blocked = true;
            } else if (!mChord) {
                s.blocked = false;           // the tail of a chord's pull, let go at last
            }
        }
        if (!s.cfg.keySent && !s.quiet && s.held != s.keyDown) {
            s.keyDown = s.held;
            e.side[index(t)] = s.held ? 1 : -1;
        }
        return e;
    }

    // The chord starts or ends. Compare output() before and after for what games see change.
    void setChord(bool on) {
        if (on == mChord) return;
        mChord = on;
        for (Side& s : mSide) {
            if (!s.cfg.present) continue;
            if (on) {
                // Held from before, and the game's then (not still held back from an earlier chord): the
                // game's until let go. Anything else is the chord's.
                s.passThrough = s.held && !s.blocked;
                s.blocked = !s.passThrough;
            } else {
                s.passThrough = false;
                s.blocked = s.blocked && s.value >= releasePoint(0, s.cfg.max);
            }
        }
    }

    // Just after the chord came on: side T was not the game's then (its key was the hotkey layer's), so it
    // is the chord's, not let through as held from before. Nothing for a side not let through.
    void claim(int t) {
        Side& s = side(t);
        if (!s.cfg.present || !mChord || !s.passThrough) return;
        s.passThrough = false;
        s.blocked = true;
    }

    // A trigger at VALUE when its pad is taken: held from before if it is pressed (a chord already on lets
    // it through until it is let go), and its key is not sent until it is let go and pulled again.
    void adopt(int t, int value) {
        Side& s = side(t);
        if (!s.cfg.present) return;
        s.value = std::max(0, std::min(s.cfg.max, value));
        s.held = s.value >= pressPoint(0, s.cfg.max);
        s.keyDown = false;
        s.quiet = s.held;
        s.passThrough = mChord && s.held;
        s.blocked = mChord && !s.passThrough;
    }

    // The pad went away: the keys still down are let go, and not sent again until their trigger is let go
    // and pulled again.
    Edges releaseKeys() {
        Edges e;
        for (int t = 0; t < 2; ++t) {
            Side& s = mSide[t];
            if (!s.keyDown) continue;
            s.keyDown = false;
            s.quiet = true;
            e.side[t] = -1;
        }
        return e;
    }

    bool chord() const { return mChord; }
    bool present(int t) const { return side(t).cfg.present; }
    // Games do not see this trigger's value now.
    bool blocked(int t) const { return side(t).blocked; }
    // Its key edge is down now.
    bool keyDown(int t) const { return side(t).keyDown; }
    // The value games see for it now.
    int output(int t) const { return side(t).blocked ? 0 : side(t).value; }

private:
    struct Side {
        SideConfig cfg;
        int value = 0;             // the last value, 0 to max
        bool held = false;         // past the press point, until below the release point
        bool blocked = false;      // the chord, or its tail, has it
        bool passThrough = false;  // held when the chord started: the game's until let go
        bool keyDown = false;
        bool quiet = false;        // adopted or taken back: no key until let go
    };
    static int index(int t) { return t == 1 ? 1 : 0; }
    Side& side(int t) { return mSide[index(t)]; }
    const Side& side(int t) const { return mSide[index(t)]; }

    Side mSide[2];
    bool mChord = false;
};

}  // namespace nanotrig
