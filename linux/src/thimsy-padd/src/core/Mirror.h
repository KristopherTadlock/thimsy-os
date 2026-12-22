// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// One external pad passed through to its own uinput device, the pad's mirror
// (docs/linux/controls.md 4.2 and 4.8). Pure: no I/O, no clock. Written in Merger's style: the
// pad's events are held until its SYN_REPORT, then the output is the difference between what the
// mirror should now show and what it last showed (keys by code, then axes by code), and one
// SYN_REPORT.
//
// The mirror has exactly the pad's keys and axes, with the pad's codes and ranges: each game's own
// mapping for that pad (SDL's, RetroArch's autoconfig) turns them into positions, as it did when
// the game read the pad itself. What padd adds is what every padd device gets:
//   - ABXY Swap by position on the output: bottom with right, top with left, in the pad's own codes
//     (its code family, core/PadClass.h's padCodesOf: 304 <-> 305 and 307 <-> 308 on gamepad.rst and
//     xpad pads alike; 306 <-> 307 on an Xbox One S pad's first Bluetooth firmware, whose 308 is LB);
//   - the face-button source tag (EV_MSC MSC_SERIAL) before each face button event (of its family);
//   - the hotkey layer's withholding (KeyHook, as Merger's);
//   - analog triggers in a hotkey chord (core/TriggerGate.h): a trigger axis the chord took,
//     or whose L2/R2 key (real or synthetic) the hook keeps, reads at rest for the game until
//     let go, and a trigger with no key of its own (an xpad pad's
//     ABS_Z/ABS_RZ) sends the hook a synthetic BTN_TL2/BTN_TR2 edge at half travel, so the
//     L2/R2 hotkeys fire from it; the mirror still declares exactly the pad's inputs, so the
//     synthetic key never reaches a game;
//   - intercept: turning it on releases every held output and centres every axis in one batch,
//     then the events go to the tap only; inputs held at either switch are suppressed until they
//     are released (as Merger::setIntercept);
//   - release on removal (drop), and a resync after SYN_DROPPED (needsSync, sync);
//   - a key held when the mirror takes the pad (its first sync, adopt) is no press: suppressed until
//     released, and unseen by the hotkey layer (a pad changing place is no press, controls.md 4.11).
//   - the pad settings' output stage (core/Xform.h; controls.md 11.8, P-48, P-49), after the swap and
//     the withholding: gammapad applies them to every pad it merges on Android, so padd applies them
//     to every mirror. The mirror declares exactly the pad's inputs (so each game's own mapping for
//     the pad still fits), and a target the pad lacks goes to its position's input where it has one,
//     else nowhere (nano/NanoPadTransform.h, step 9). The user calibration is the built-in sticks'
//     only (P-47).
// Autorepeat (value 2), EV_MSC (MSC_SCAN) and every other event type are dropped.
#pragma once

#include <climits>
#include <cstdint>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include "NanoPadStandard.h"
#include "core/Calibrate.h"
#include "core/Merger.h"
#include "core/PadSpec.h"
#include "core/TriggerGate.h"
#include "core/Xform.h"

namespace padd {

// The value an axis of an external pad rests at, which intercept and removal return it to: 0 for
// a hat (clamped into its range); the minimum for a trigger (ABS_GAS, ABS_BRAKE, and ABS_Z and
// ABS_RZ when the pad has ABS_RX, as xpad and hid-playstation lay out their triggers); otherwise
// the middle of the range, rounded up (128 for 0..255, 0 for -32768..32767).
int32_t restValue(uint16_t code, const AbsInfo& a, const SourceCaps& caps);

class Mirror {
 public:
    // caps: the pad's capabilities (EVIOCGBIT, EVIOCGABS); faceTag: core/PadClass.h's tag, 0 none;
    // codes: the pad's code family (core/PadClass.h's padCodesOf).
    Mirror(const SourceCaps& caps, int faceTag,
           android::bmap::PadCodes codes = android::bmap::PadCodes::Standard);

    // One event from the pad (ev.source is not used). Output appears on its SYN_REPORT.
    void process(const SourceEvent& ev, std::vector<OutEvent>* out);

    // After SYN_DROPPED the pad's events are ignored up to its next SYN_REPORT; then needsSync()
    // is true until sync() gives its whole state. Also used right after the mirror is created, with
    // adopt: the keys held then are suppressed until released, as at an intercept switch, and the
    // key hook never hears them (neither their press nor their release); axes go on as they are.
    bool needsSync() const { return needsSync_; }
    void sync(const std::set<uint16_t>& keysDown, const std::map<uint16_t, int32_t>& abs,
              std::vector<OutEvent>* out, bool adopt = false);
    // The pad went away: everything it held is released and its axes go to rest.
    void drop(std::vector<OutEvent>* out);

    void setIntercept(bool on, std::vector<OutEvent>* out);
    bool intercept() const { return intercept_; }
    // A parked game coming back (Keep Running): as Merger::releaseHeld.
    void releaseHeld(std::vector<OutEvent>* out);
    void setSwap(bool on, std::vector<OutEvent>* out);
    // A hotkey chord that takes the triggers started or ended (core/Chords.h's triggerChord,
    // through the Router): a trigger axis it takes goes to rest, or comes back, in one batch.
    void setTriggerChord(bool on, std::vector<OutEvent>* out);
    bool swap() const { return swap_; }
    void setKeyHook(KeyHook hook) { hook_ = std::move(hook); }
    // The pad settings (core/Xform.h's xformConfigFrom); a change shows at once, in one batch. Its
    // user calibration is not used here.
    void setXform(const android::padxform::Config& c, std::vector<OutEvent>* out);

    const SourceCaps& caps() const { return caps_; }
    int faceTag() const { return faceTag_; }
    android::bmap::PadCodes codes() const { return codes_; }
    const std::set<uint16_t>& withheld() const { return withheld_; }
    // The value the active stream last showed (tests); INT32_MIN for an input the pad lacks.
    int32_t shown(uint16_t type, uint16_t code) const;

 private:
    struct Slot {
        uint16_t type;
        uint16_t code;
        int32_t neutral;
    };

    void apply(const SourceEvent& ev);
    // Which trigger a pad axis is (0 left, 1 right), -1 for none: ABS_Z/ABS_BRAKE left,
    // ABS_RZ/ABS_GAS right, where isTriggerOf calls it a trigger.
    int triggerSideOf(uint16_t code) const;
    // The game reads trigger t at rest: the chord has it (the gate's block), or the hook keeps
    // its L2/R2 key, real or synthetic, until that key is let go.
    bool triggerHeldBack(int t) const;
    // A trigger axis's new raw value: the gate reads the greater of the side's axes.
    void triggerMoved(int t, uint16_t code, int32_t raw, bool adopt);
    std::vector<int32_t> neutral() const;
    std::vector<int32_t> desired() const;
    void noteEdges();
    void flush(std::vector<OutEvent>* out);
    void emitTo(const std::vector<int32_t>& target, bool tap, std::vector<OutEvent>* out);
    void transform(std::vector<int32_t>* v);

    SourceCaps caps_;
    int faceTag_;
    android::bmap::PadCodes codes_;
    std::vector<Slot> slots_;
    std::map<std::pair<uint16_t, uint16_t>, size_t> slotIndex_;  // (type, code) -> slot

    std::set<uint16_t> held_;
    std::set<uint16_t> suppressed_;
    std::set<uint16_t> adopted_;  // held at the adopting sync: unseen by the hook until released
    std::map<uint16_t, int32_t> abs_;  // the pad's axis values seen so far

    std::vector<SourceEvent> pending_;
    bool dropping_ = false;
    bool needsSync_ = false;

    bool intercept_ = false;
    bool swap_ = false;
    KeyHook hook_;
    std::set<uint16_t> physical_;
    std::set<uint16_t> withheld_;
    std::vector<int32_t> shownLive_;
    std::vector<int32_t> shownTap_;

    TriggerGate gate_;
    int triggerAxis_[2] = {-1, -1};  // each side's primary axis code, -1: the pad has none
    int triggerAxis2_[2] = {-1, -1};  // its other trigger axis (ABS_BRAKE beside ABS_Z), -1: none
    AxisRange triggerRange_[2];       // their ranges, for scaleTrigger's 0..255
    AxisRange triggerRange2_[2];
    int triggerValue_[2] = {0, 0};   // each axis's last scaled value; the gate reads the greater
    int triggerValue2_[2] = {0, 0};

    XformStage xform_;
    int64_t nowNs_ = 0;  // the time of the last batch (SYN_REPORT), for the combo window
};

}  // namespace padd
