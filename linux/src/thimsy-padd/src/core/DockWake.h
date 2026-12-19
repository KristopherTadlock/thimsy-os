// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// padd's dock wake (PADD-ACTIONS; docs/linux/DECISIONS.md CU-W40-D7-4; controls.md Q9): docked to a
// TV on outside power and asleep, a controller's button wakes the device, as nano-144's gammapad
// DockWake does under an app (OWNER_DECISIONS_43 fix-nanousb-6, fix-review3-1). At the home it
// arms too, except while Nano is in its own sleep loop (sys.gammaos.nano.screenoff is "1", set
// before Nano asks the session to sleep): that loop reads the buttons itself (its Dock seam) and
// a press padd swallowed would never reach it, so the screen would come on with Nano still parked
// in the loop. A session sleep at the home (the Power key) has no such loop: Nano is awake
// behind the blanked screen, and without padd no pad button woke it.
//
//   - armed: the session's sys.thimsy.dock.idle is "1" (its Doze module's docked doze) and either a
//     launch is in front (the stage's or the game's pid) or Nano is not in its own sleep loop;
//   - the press that counts is gammapad's isPadPress (nano/NanoRumbleRoute.h): a key going down or the
//     d-pad hat pushed, never a stick; at most one wake request per 2 s (nano/NanoDockWake.h's
//     PressGap, the shared rule), the session's request "wake";
//   - armed, the pads' events do not reach the game (it is stopped in the doze, and the press that
//     woke it is not a press for the game), except the releases of keys and hats pushed before, so
//     nothing is left held; a key or hat pushed while armed has its release (and repeats) dropped
//     after the wake too, so the game never sees half a press. Sticks and the rest are dropped while
//     armed and come back with their next move.
//
// Pure: events in, a verdict out. The Router asks for each source event, before the merger or a
// mirror sees it.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>

#include "NanoDockWake.h"

namespace padd {

class DockWake {
 public:
    enum class Verdict {
        Pass,     // the merger or the mirror takes it as usual
        Drop,     // nobody sees it
        Wake,     // nobody sees it, and the session's "wake" is asked for now
    };

    // The session's dock.idle value, whether a launch is in front, and whether Nano's own sleep
    // loop holds the screen off (sys.gammaos.nano.screenoff is "1").
    static bool armedFrom(const std::string& dockIdle, bool launch, bool nanoOwnSleep) {
        return dockIdle == "1" && (launch || !nanoOwnSleep);
    }

    void setArmed(bool armed) { armed_ = armed; }
    bool armed() const { return armed_; }

    // One source event of a pad (pad: the built-in source's number, or an external pad's id offset
    // by the caller, so the two never share one). nowMs: CLOCK_MONOTONIC ms.
    Verdict event(int pad, uint16_t type, uint16_t code, int32_t value, int64_t nowMs);
    // The pad went: what it pushed while armed is forgotten.
    void padGone(int pad) { pushed_.erase(pad); }
    // Keys and hats pushed while armed whose release has not come yet.
    bool pending() const;

 private:
    bool armed_ = false;
    android::dockwake::PressGap gap_;
    // pad -> (type << 16 | code) pushed while armed, release not seen yet.
    std::map<int, std::set<uint32_t>> pushed_;
};

}  // namespace padd
