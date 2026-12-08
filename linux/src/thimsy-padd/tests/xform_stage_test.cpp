// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The pad settings' output stage in Thimsy Gamepad's merger and in a mirror (core/Xform.h,
// docs/linux/controls.md 11.8): a setting changed with a key held, a combo when the menu opens, the
// user calibration on the built-in stick only and left out while Nano's wizard is open, a face
// button's tag through a remap, a mirror read by position (an xpad pad's left button, an
// hid-microsoft pad's right stick) and a trigger target on a pad's own trigger axis.
#include <linux/input.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/Merger.h"
#include "core/Mirror.h"
#include "core/Xform.h"
#include "gtest/gtest.h"
#include "padd_test_util.h"
#include "thimsy/padd_protocol.h"

using namespace padd;
using padd_test::feed;
using padd_test::Strings;
namespace px = android::padxform;

namespace {

// Buttons on one node, an analog stick on another (-1000..1000).
const char* kSpec = R"({"pad": {
  "producer": "padd",
  "sources": [
    {"id": "keys", "role": "buttons", "match": {"name": "gpio-keys"}},
    {"id": "sticks", "role": "sticks", "match": {"name": "adc-joystick"}}
  ],
  "buttons": [
    {"source": "keys", "code": "BTN_SOUTH", "to": "BTN_SOUTH"},
    {"source": "keys", "code": "BTN_EAST", "to": "BTN_EAST"},
    {"source": "keys", "code": "BTN_TL", "to": "BTN_TL"},
    {"source": "keys", "code": "BTN_TR", "to": "BTN_TR"},
    {"source": "keys", "code": "BTN_SELECT", "to": "BTN_SELECT"},
    {"source": "keys", "code": "BTN_START", "to": "BTN_START"}
  ],
  "sticks": [
    {"name": "left", "source": "sticks",
     "x": {"code": "ABS_X", "to": "ABS_X", "calibration": {"min": -1000, "max": 1000}},
     "y": {"code": "ABS_Y", "to": "ABS_Y", "calibration": {"min": -1000, "max": 1000}}}
  ]
}})";

enum { kKeys = 0, kSticks = 1 };

std::unique_ptr<Merger> merger() {
    PadSpec s;
    std::string err;
    EXPECT_TRUE(padd_test::parseSpec(kSpec, &s, &err)) << err;
    std::vector<std::optional<SourceCaps>> caps(2);
    SourceCaps st;
    st.abs[ABS_X] = AbsInfo{};
    st.abs[ABS_Y] = AbsInfo{};
    caps[kSticks] = st;
    return std::unique_ptr<Merger>(new Merger(s, caps, /*mergeRoom=*/true));
}

// The settings from these store values (core/Xform.h's reader, as the Router reads the store).
px::Config config(const std::map<std::string, std::string>& values) {
    return xformConfigFrom([&values](const std::string& key) {
        auto it = values.find(key);
        return it == values.end() ? std::string() : it->second;
    });
}

std::vector<std::string> feedMirror(Mirror& m, const std::vector<padd_test::In>& evs) {
    std::vector<OutEvent> out;
    for (const padd_test::In& e : evs) {
        SourceEvent s;
        s.type = e.type;
        s.code = e.code;
        s.value = e.value;
        m.process(s, &out);
    }
    SourceEvent syn;
    syn.type = EV_SYN;
    syn.code = SYN_REPORT;
    m.process(syn, &out);
    return padd_test::fmt(out);
}

AbsInfo range(int32_t min, int32_t max) {
    AbsInfo a;
    a.min = min;
    a.max = max;
    return a;
}

// An Xbox 360 pad through xpad: BTN_X (307) is its left button, BTN_Y (308) its top.
SourceCaps xpad() {
    SourceCaps c;
    c.keys = {BTN_A, BTN_B, BTN_X, BTN_Y, BTN_TL, BTN_TR, BTN_SELECT, BTN_START, BTN_MODE};
    c.abs[ABS_X] = range(-32768, 32767);
    c.abs[ABS_Y] = range(-32768, 32767);
    c.abs[ABS_Z] = range(0, 255);
    c.abs[ABS_RX] = range(-32768, 32767);
    c.abs[ABS_RY] = range(-32768, 32767);
    c.abs[ABS_RZ] = range(0, 255);
    c.abs[ABS_HAT0X] = range(-1, 1);
    c.abs[ABS_HAT0Y] = range(-1, 1);
    return c;
}

}  // namespace

TEST(XformStage, NothingSetCostsNothing) {
    std::unique_ptr<Merger> m = merger();
    EXPECT_TRUE(m->xform().identity());
    std::vector<OutEvent> out;
    m->setXform(config({}), &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_TL, 1}}), (Strings{"pad BTN_TL 1", "pad SYN_REPORT 0"}));
}

TEST(XformStage, ARemapChangedWithTheKeyHeldFlipsInOneBatch) {
    std::unique_ptr<Merger> m = merger();
    std::vector<OutEvent> out;
    m->setXform(config({{px::kRemapButtonsKey, "310:311"}}), &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_TL, 1}}), (Strings{"pad BTN_TR 1", "pad SYN_REPORT 0"}));
    m->setXform(config({}), &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad BTN_TL 1", "pad BTN_TR 0", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_TL, 0}}), (Strings{"pad BTN_TL 0", "pad SYN_REPORT 0"}));
}

TEST(XformStage, ACombosButtonIsLetGoWhenTheMenuOpens) {
    std::unique_ptr<Merger> m = merger();
    std::vector<OutEvent> out;
    m->setXform(config({{px::kComboMapKey, "314+315=316"}}), &out);
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_SELECT, 1}}), (Strings{"pad BTN_SELECT 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_START, 1}}),
              (Strings{"pad BTN_SELECT 0", "pad BTN_MODE 1", "pad SYN_REPORT 0"}));
    out.clear();
    m->setIntercept(true, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad BTN_MODE 0", "pad SYN_REPORT 0"}));  // nothing on the tap
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_SELECT, 0}, {EV_KEY, BTN_START, 0}}), Strings{});
}

TEST(XformStage, TheUserCalibrationIsTheBuiltInSticksAndWaitsForTheWizard) {
    std::unique_ptr<Merger> m = merger();
    std::vector<OutEvent> out;
    m->setXform(config({{thimsy::padd::kCalAxisLeftXKey, "0,-16384,16384,0,1.000,0"}}), &out);
    // Half travel (500 of 1000) is 16384 from device.json's calibration; the user's makes it full.
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_X, 500}}), (Strings{"pad ABS_X 32767", "pad SYN_REPORT 0"}));
    out.clear();
    m->setCalibrating(true, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_X 16384", "pad SYN_REPORT 0"}));
    out.clear();
    m->setCalibrating(false, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_X 32767", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_X, 0}}), (Strings{"pad ABS_X 0", "pad SYN_REPORT 0"}));
    // A merged pad's stick keeps its own range (controls.md P-47).
    SourceCaps ext;
    ext.keys = {BTN_SOUTH};
    ext.abs[ABS_X] = range(-32768, 32767);
    out.clear();
    ASSERT_TRUE(m->attachMerged(ext, 2, &out));
    EXPECT_EQ(feed(*m, m->mergedSource(), {{EV_ABS, ABS_X, 16384}}), (Strings{"pad ABS_X 16384", "pad SYN_REPORT 0"}));
}

TEST(XformStage, TheWizardSeesTheSticksWithoutTheTransforms) {
    std::unique_ptr<Merger> m = merger();
    std::vector<OutEvent> out;
    m->setXform(config({{px::kInvertLeftKey, "1"}}), &out);
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_X, 500}}), (Strings{"pad ABS_X -16384", "pad SYN_REPORT 0"}));
    out.clear();
    m->setCalibrating(true, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_X 16384", "pad SYN_REPORT 0"}));
}

TEST(XformStage, AFaceButtonKeepsItsTagThroughARemap) {
    std::unique_ptr<Merger> m = merger();
    m->setFaceTag(1);
    std::vector<OutEvent> out;
    SourceCaps ext;
    ext.keys = {BTN_SOUTH, BTN_EAST};
    ASSERT_TRUE(m->attachMerged(ext, 2, &out));
    m->setXform(config({{px::kRemapButtonsKey, "304:305"}}), &out);
    EXPECT_TRUE(out.empty());
    // The merged pad's bottom button reaches games as the right one, with the merged pad's tag.
    EXPECT_EQ(feed(*m, m->mergedSource(), {{EV_KEY, BTN_SOUTH, 1}}),
              (Strings{"pad MSC_SERIAL 2", "pad BTN_EAST 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, m->mergedSource(), {{EV_KEY, BTN_SOUTH, 0}}),
              (Strings{"pad MSC_SERIAL 2", "pad BTN_EAST 0", "pad SYN_REPORT 0"}));
}

TEST(XformStage, AMirrorIsReadByPosition) {
    // remap_btn 307:308 is gammapad's left button to its top one: on an xpad pad that is its own 307
    // (X, the left button) to its own 308 (Y, the top one).
    Mirror m(xpad(), 2, android::bmap::PadCodes::XInput);
    std::vector<OutEvent> out;
    m.setXform(config({{px::kRemapButtonsKey, "307:308"}}), &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(feedMirror(m, {{EV_KEY, BTN_X, 1}}), (Strings{"pad MSC_SERIAL 2", "pad BTN_WEST 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feedMirror(m, {{EV_KEY, BTN_X, 0}}), (Strings{"pad MSC_SERIAL 2", "pad BTN_WEST 0", "pad SYN_REPORT 0"}));
}

TEST(XformStage, AnHidMicrosoftPadsRightStickIsItsZAndRZ) {
    SourceCaps c;
    c.keys = {BTN_A, BTN_B, BTN_X, BTN_Y};
    c.abs[ABS_X] = range(0, 65535);
    c.abs[ABS_Y] = range(0, 65535);
    c.abs[ABS_Z] = range(0, 65535);
    c.abs[ABS_RZ] = range(0, 65535);
    c.abs[ABS_BRAKE] = range(0, 1023);
    c.abs[ABS_GAS] = range(0, 1023);
    Mirror m(c, 2, android::bmap::PadCodes::XInput);
    std::vector<OutEvent> out;
    m.setXform(config({{px::kInvertRightKey, "1"}}), &out);
    EXPECT_TRUE(out.empty());
    // ABS_Z is the right stick's X: full right (65535, rest 32768) comes out full left.
    EXPECT_EQ(feedMirror(m, {{EV_ABS, ABS_Z, 65535}}), (Strings{"pad ABS_Z 1", "pad SYN_REPORT 0"}));
    // ABS_BRAKE is a trigger, which Invert Right Stick leaves alone.
    EXPECT_EQ(feedMirror(m, {{EV_ABS, ABS_BRAKE, 700}}), (Strings{"pad ABS_BRAKE 700", "pad SYN_REPORT 0"}));
}

TEST(XformStage, ATriggerTargetIsThePadsOwnTriggerAxis) {
    // Button to Trigger Axis 312:10 (L2 to ABS_BRAKE) on an xpad pad, whose left trigger is ABS_Z.
    SourceCaps c = xpad();
    c.keys.insert(BTN_TL2);
    Mirror m(c, 2, android::bmap::PadCodes::XInput);
    std::vector<OutEvent> out;
    m.setXform(config({{px::kButtonAxesKey, "312:10"}}), &out);
    EXPECT_EQ(feedMirror(m, {{EV_KEY, BTN_TL2, 1}}), (Strings{"pad ABS_Z 255", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feedMirror(m, {{EV_KEY, BTN_TL2, 0}}), (Strings{"pad ABS_Z 0", "pad SYN_REPORT 0"}));
}

TEST(XformStage, NormalisedValuesRoundTrip) {
    XformAxis stick;
    stick.min = -32768;
    stick.max = 32767;
    for (int32_t v : {-32768, -16384, -1, 0, 1, 12345, 32767}) EXPECT_EQ(fromNorm(stick, toNorm(stick, v)), v);
    XformAxis trigger;
    trigger.max = 255;
    trigger.trigger = true;
    for (int32_t v = 0; v <= 255; ++v) EXPECT_EQ(fromNorm(trigger, toNorm(trigger, v)), v);
    XformAxis hat;
    hat.min = -1;
    hat.max = 1;
    for (int32_t v : {-1, 0, 1}) EXPECT_EQ(fromNorm(hat, toNorm(hat, v)), v);
    EXPECT_EQ(toNorm(hat, 1), px::kNormMax);
    EXPECT_EQ(toNorm(hat, -1), px::kNormMin);
}
