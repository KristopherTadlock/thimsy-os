// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The pad settings' output stage (docs/linux/controls.md 11.8; P-47 to P-49): gammapad's transforms,
// remaps, combos, axis-to-button, button-to-axis and blacklist, applied to a padd device's state on
// its way out. Pure: no I/O, no clock (time comes in with the events).
//
// The rules are Nano's shared nano/NanoPadTransform.h and nano/NanoPadRemap.h, dual-licensed
// (Apache-2.0 OR MIT) so this MIT program may compile them (decision I5); held to the cases Android is
// held to (nano/test/fixtures/padtransform/cases.json, tests/xform_cases_test.cpp). This file only
// turns a device's state into the rules' space and back:
//   - keys: the device's codes through its code family to gamepad.rst (NanoPadStandard.h's toStandard,
//     the alternative codes too: an Xbox pad's KEY_BACK is Select), then to gammapad's space, which
//     crosses gamepad.rst's top and left buttons (ruleFromStandard); back the same way, to the code
//     the device has for that position;
//   - axes: each normalised from its range and rest (a stick or the hat -32768..32767, a trigger
//     0..32767), named as gammapad's space names its position (an hid-microsoft layout's ABS_Z is its
//     right stick's X, so ABS_RX); an axis the stage left as it came keeps its exact value.
// Merger (Thimsy Gamepad) and Mirror (each external pad) run one stage each, after ABXY Swap and the
// hotkey layer's withholding, so the hotkey layer has seen every code before a remap, a combo or the
// blacklist changes it. With every setting at its default the stage is inactive and costs nothing.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>

#include "NanoPadStandard.h"
#include "NanoPadTransform.h"
#include "core/PadSpec.h"

namespace padd {

using StoreGet = std::function<std::string(const std::string&)>;

// The settings as the store has them (thimsy/padd_protocol.h's names, Android's keys): every
// transform key and the user calibration (cal_axis0, 1, 3 and 4).
android::padxform::Config xformConfigFrom(const StoreGet& get);
// Nano's calibration wizard is open: sys.gammaos.gamepad.calibrating is "1".
bool calibratingFrom(const StoreGet& get);

// One axis of a padd device: its range, where it rests, whether it is a trigger (0..max, resting at
// min), and its position in gammapad's space (-1: its own code).
struct XformAxis {
    int32_t min = 0;
    int32_t max = 0;
    int32_t rest = 0;
    bool trigger = false;
    int rule = -1;
};

// A value of the axis normalised (NanoPadTransform.h), and back. A range with max not above min is 0.
int32_t toNorm(const XformAxis& a, int32_t v);
int32_t fromNorm(const XformAxis& a, int32_t n);

// An external pad's axis as gammapad's space names its position: without ABS_RX (hid-microsoft's
// Bluetooth Xbox layout) ABS_Z and ABS_RZ are the right stick (ABS_RX, ABS_RY) and ABS_BRAKE and
// ABS_GAS the triggers (ABS_Z, ABS_RZ), as core/Merger.h's mergedRoutes reads them; any other axis
// keeps its code.
int positionalAxis(uint16_t code, const SourceCaps& caps);

class XformStage {
 public:
    // The device: its keys and axes in its own codes, and its code family.
    void setDevice(const std::set<uint16_t>& keys, const std::map<uint16_t, XformAxis>& axes,
                   android::bmap::PadCodes codes);
    // True when the settings changed (the stage's own state is then forgotten).
    bool setConfig(const android::padxform::Config& c) { return pipeline_.setConfig(c); }
    const android::padxform::Config& config() const { return pipeline_.config(); }
    // Whether apply changes anything.
    bool active() const { return pipeline_.active(); }
    void reset() { pipeline_.reset(); }

    // The device's state in (the keys held, every axis's value) and what games get out, in its own
    // codes. nowNs: the time of the batch (the combo window). origin, when given, gets for each key out
    // the key in it came from (a remap's source, a combo's first button), where there is one.
    void apply(std::set<uint16_t>* keys, std::map<uint16_t, int32_t>* axes, int64_t nowNs,
               std::map<uint16_t, uint16_t>* origin = nullptr);

 private:
    android::padxform::Pipeline pipeline_;
    android::padxform::Caps caps_;
    std::map<uint16_t, int> keyRule_;    // the device's key -> gammapad's space
    std::map<int, uint16_t> ruleKey_;    // and back (the first key of each position)
    std::map<uint16_t, int> axisRule_;   // the device's axis -> gammapad's space
    std::map<int, uint16_t> ruleAxis_;   // and back
    std::map<uint16_t, XformAxis> axes_;
};

}  // namespace padd
