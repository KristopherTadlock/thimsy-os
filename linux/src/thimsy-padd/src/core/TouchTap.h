// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The two-finger tap over a game (W40-D3d, docs/linux/DECISIONS.md CU-W40-D3-7; FEATURE-GAPS Q-18):
// one touchscreen's events in, a finished tap out. Android's rule, nano/NanoTwoFingerTap.h, is the
// gesture; this is what Linux adds, the evdev decoding: a multitouch Type-B panel (ABS_MT_SLOT,
// ABS_MT_TRACKING_ID, ABS_MT_POSITION_X and _Y) read frame by frame, each SYN_REPORT handing the
// frame's lifts, landings and moves to the rule in that order, as Android's InputReader turns a frame
// into MotionEvents. A SYN_DROPPED spoils the gesture (ACTION_CANCEL) and the frames are skipped
// until the next SYN_REPORT; after that the panel's contacts are what the frames say again.
//
// padd only watches the panel: it is opened, never grabbed or hidden, so the game reads every touch,
// as Android's pointer listener only watches (core/Router.h's twoFingerTap decides whether a tap
// opens the menu).
#pragma once

#include <cstdint>
#include <map>

#include "NanoTwoFingerTap.h"
#include "core/Merger.h"
#include "core/PadClass.h"
#include "core/PadSpec.h"

namespace padd {

// Whether a node is a touchscreen padd watches for the two-finger tap: real hardware (not uinput, not
// BUS_VIRTUAL, no padd phys), a direct-touch device (INPUT_PROP_DIRECT) with Type-B multitouch
// (ABS_MT_SLOT, ABS_MT_TRACKING_ID, ABS_MT_POSITION_X, ABS_MT_POSITION_Y). A pad is never one.
bool isTouchscreenNode(const NodeClassInput& n);

class TouchTap {
 public:
    // The slop from the panel's position axes (twofinger::slopUnits).
    explicit TouchTap(const SourceCaps& caps);

    // One event of the panel; true when it ends a two-finger tap (at the frame's SYN_REPORT).
    bool event(const SourceEvent& e);

    // The contacts down now (tests).
    int contacts() const;

 private:
    struct Slot {
        int id = -1;          // tracking id; -1: no contact
        int32_t x = 0, y = 0;
    };
    bool frame(int64_t tMs);

    android::twofinger::Tap tap_;
    int slot_ = 0;
    bool dropped_ = false;
    std::map<int, Slot> now_;    // by slot, as the events so far leave them
    std::map<int, Slot> seen_;   // by slot, as the last SYN_REPORT left them
};

}  // namespace padd
