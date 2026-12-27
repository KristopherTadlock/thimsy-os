/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// When the CPU Quick Menu takes over from the overlay (PLAN.md section 4.3). A game or emulator that
// wedges the GPU makes the overlay's next GL call block in the driver (NanoMenuRender.cpp's watchdog
// comment), so the Quick Menu never appears and the user cannot get out. nano-rescue watches the
// overlay's heartbeat (NanoRescueShm.h) and takes the Quick Menu over, drawn with the CPU, when:
//
//   - the CPU Quick Menu setting is on (persist.gammaos.nano.rescue.always) and a Quick Menu is
//     summoned: at once;
//   - the overlay cannot draw at all (GpuUnavailable), or is not running, when a summon comes or while it
//     is meant to be up: at once;
//   - a summon brings no frame within kSummonNoFrameMs; kRaiseCapMs while the overlay says a raise
//     is under way (Raising: a healthy raise takes 1 to 1.6 s on the Cube when its GPU working set
//     was dropped); kBuildCapMs while it says it is building (the first raise's XMB build, the wave
//     scene), and kSummonNoFrameMs more once a build ends (the window is measured from the summon,
//     so a long first build would otherwise leave none for the first frame). The overlay's GPU
//     uploads and every frame are GPU sections, so a wedged GPU still shows within kGpuOpMs whatever
//     the window;
//   - the overlay is meant to be up and one GPU section has run longer than kGpuOpMs;
//   - the function button has been held kHoldMs, no summon came and system_server does not answer a
//     binder ping (it is stuck too, so PhoneWindowManager raises nothing). A healthy system_server
//     answers the same hold itself (the Quick Menu on release, Home after 3 s), so the hold alone
//     never opens the CPU menu.
//
// A display change is a pause, not a stall (test 47: a monitor connected at the wake held the panel's
// frames for 1.5 s while its DisplayPort link trained, and the CPU menu opened on a panel that went
// off half a second later). A GPU section, or a summon's wait for its first frame, that starts within
// kDisplayChangeWindowMs of a display-change mark (the overlay's, NanoRescueShm.h markDisplayChange, or
// one nano-rescue saw itself: the displays changed, the screen came on) may take kDisplayChangeCapMs,
// counted from its own start, so a GPU locked during a monitor connect is still caught.
//
// Never while the screen is off or the first-boot setup runs. Once taken over, the CPU menu stays
// until the user closes it (latched): the UI is never swapped under someone using it.
//
// The clock is passed in (milliseconds, CLOCK_MONOTONIC), so the host tests drive it.
#pragma once

#include <stdint.h>

#include "NanoRescueShm.h"

namespace android {
namespace nanostall {

constexpr int64_t kSummonNoFrameMs = 800;
constexpr int64_t kGpuOpMs = 750;
constexpr int64_t kRaiseCapMs = 3000;
constexpr int64_t kBuildCapMs = 6000;
constexpr int64_t kHoldMs = 2000;
constexpr int64_t kDisplayChangeWindowMs = 2000;
constexpr int64_t kDisplayChangeCapMs = 5000;

enum class Verdict {
    None,
    Forced,          // the CPU Quick Menu setting
    Stall,           // a summon with no frame, or a GPU section stuck
    GpuUnavailable,  // the overlay cannot draw
    OverlayDead,     // the overlay is not running
    HoldNoSummon,    // the function button held, nothing raised
};

inline bool rescues(Verdict v) { return v != Verdict::None; }

// What nano-rescue knows besides the heartbeat, each tick.
struct Env {
    bool screenOn = true;
    bool setupActive = false;     // sys.gammaos.nano.setup_active
    bool forced = false;          // persist.gammaos.nano.rescue.always
    bool overlayAlive = true;     // the heartbeat's pid is a live process
    bool showOverlay = false;     // sys.gammaos.nano.show_overlay (the overlay is meant to be up)
    int64_t functionHeldMs = 0;   // how long the function button has been held now (0: not held)
    bool summonDuringHold = false;  // show_overlay changed since the hold began
    bool systemStuck = false;     // system_server did not answer nano-rescue's ping during the hold
    int64_t displayChangeMs = 0;  // the newest display-change mark (the clock's ms), 0 when none
};

// The summon codes nano-rescue answers (sys.gammaos.nano.qs_summon, NanoOverlayRaise.h).
constexpr int kSummonQuickMenu = 1;
constexpr int kSummonButtonMap = 3;

class Detector {
public:
    // A summon came: show_overlay went 0 -> 1, with this qs_summon code (0: the power-hold menu).
    // Returns a verdict that needs no waiting (Forced, GpuUnavailable, OverlayDead), else None and the
    // summon is watched by tick().
    Verdict onSummon(int64_t nowMs, int summon, const nanorescue::Snapshot& hb, const Env& env) {
        if (mLatched != Verdict::None) return Verdict::None;   // already up
        mSummonPending = true;
        mSummonMs = nowMs;
        mSummonCode = summon;
        mFrameAtSummon = hb.frameSeq;
        mBuildSeenMs = 0;
        if (!eligible(env)) return Verdict::None;
        Verdict v = Verdict::None;
        if (env.forced && summon == kSummonQuickMenu) v = Verdict::Forced;
        else if (!env.overlayAlive) v = Verdict::OverlayDead;
        else if (hb.state == nanorescue::OverlayState::GpuUnavailable) v = Verdict::GpuUnavailable;
        return latch(v);
    }

    // The summon went away (show_overlay back to 0) without a takeover.
    void onSummonCleared() { mSummonPending = false; }

    // Every ~50 ms while armed(), and on input.
    Verdict tick(int64_t nowMs, const nanorescue::Snapshot& hb, const Env& env) {
        if (mLatched != Verdict::None) return Verdict::None;
        if (!eligible(env)) {
            // The overlay draws nothing while the screen is off, so a summon's wait for its frame starts
            // when the screen is on: a home raised during the sleep is no stall at the wake.
            mSummonMs = nowMs;
            return Verdict::None;
        }
        // Function button held with nothing raised.
        if (env.functionHeldMs >= kHoldMs && !env.summonDuringHold && !env.showOverlay && env.systemStuck)
            return latch(Verdict::HoldNoSummon);
        if (!env.overlayAlive && (mSummonPending || env.showOverlay)) return latch(Verdict::OverlayDead);
        if ((mSummonPending || env.showOverlay) && hb.state == nanorescue::OverlayState::GpuUnavailable)
            return latch(Verdict::GpuUnavailable);
        // A GPU section stuck while the overlay is meant to be up (longer around a display change).
        if (env.showOverlay && hb.gpuOpStartNs != 0) {
            const int64_t startMs = (int64_t)(hb.gpuOpStartNs / 1000000ull);
            const int64_t cap = displayChanging(env, startMs) ? kDisplayChangeCapMs : kGpuOpMs;
            if (nowMs - startMs > cap) return latch(Verdict::Stall);
        }
        // A summon with no frame.
        if (mSummonPending) {
            if (hb.frameSeq != mFrameAtSummon) {
                mSummonPending = false;   // answered: the overlay drew
                return Verdict::None;
            }
            const int64_t waited = nowMs - mSummonMs;
            // How long the summon may go without a frame. A GPU section that sticks is caught above
            // (kGpuOpMs) whichever applies.
            if (hb.flags & nanorescue::kFlagBuilding) {
                mBuildSeenMs = nowMs;
                if (waited > kBuildCapMs) return latch(Verdict::Stall);
            } else {
                int64_t limit = (hb.flags & nanorescue::kFlagRaising) ? kRaiseCapMs : kSummonNoFrameMs;
                if (displayChanging(env, mSummonMs)) limit = limit > kDisplayChangeCapMs ? limit : kDisplayChangeCapMs;
                const bool buildJustEnded = mBuildSeenMs != 0 && nowMs - mBuildSeenMs <= kSummonNoFrameMs;
                if (waited > limit && !buildJustEnded) return latch(Verdict::Stall);
            }
        }
        return Verdict::None;
    }

    // Whether tick() needs calling (a summon is watched, or the overlay is meant to be up).
    bool armed(const Env& env) const {
        return mLatched == Verdict::None && (mSummonPending || env.showOverlay || env.functionHeldMs > 0);
    }

    // The CPU menu is up for this verdict until released.
    Verdict latched() const { return mLatched; }
    int summonCode() const { return mSummonCode; }

    // The user closed the CPU menu: watch afresh.
    void release() {
        mLatched = Verdict::None;
        mSummonPending = false;
        mSummonCode = 0;   // answered: a later stall with no summon is not for the controller view
    }

private:
    static bool eligible(const Env& env) { return env.screenOn && !env.setupActive; }

    // A wait that began at sinceMs overlaps a display change: a mark no older than the window before
    // it (marks after it, during the wait, count too).
    static bool displayChanging(const Env& env, int64_t sinceMs) {
        return env.displayChangeMs != 0 && env.displayChangeMs + kDisplayChangeWindowMs >= sinceMs;
    }

    Verdict latch(Verdict v) {
        if (v != Verdict::None) {
            mLatched = v;
            mSummonPending = false;
        }
        return v;
    }

    Verdict mLatched = Verdict::None;
    bool mSummonPending = false;
    int64_t mSummonMs = 0;
    int mSummonCode = 0;
    uint64_t mFrameAtSummon = 0;
    int64_t mBuildSeenMs = 0;   // the last tick that saw the overlay building (0: none since the summon)
};

}  // namespace nanostall
}  // namespace android
