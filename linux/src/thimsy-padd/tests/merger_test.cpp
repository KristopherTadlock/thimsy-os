// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Merger.h"

#include <linux/input.h>

#include <map>
#include <memory>
#include <set>
#include <utility>
#include <vector>

#include "core/PressWatch.h"
#include "gtest/gtest.h"
#include "padd_test_util.h"

using namespace padd;
using padd_test::feed;
using padd_test::Strings;

namespace {

// Four sources: buttons, a home key, an analog stick and trigger node, a vibrator.
const char* kSpec = R"({"pad": {
  "producer": "padd",
  "sources": [
    {"id": "keys", "role": "buttons", "match": {"name": "gpio-keys-control"}},
    {"id": "home", "role": "buttons", "match": {"name": "adc-keys-home"}, "required": false},
    {"id": "sticks", "role": "sticks", "match": {"name": "adc-joystick"}},
    {"id": "vib", "role": "rumble", "match": {"name": "pwm-vibrator"}}
  ],
  "buttons": [
    {"source": "keys", "code": "BTN_EAST", "to": "BTN_SOUTH"},
    {"source": "keys", "code": "BTN_SOUTH", "to": "BTN_EAST"},
    {"source": "keys", "code": "BTN_TL", "to": "BTN_TL"},
    {"source": "keys", "code": "BTN_START", "to": "BTN_START"},
    {"source": "keys", "code": "BTN_DPAD_UP", "to": "BTN_DPAD_UP"},
    {"source": "keys", "code": "BTN_DPAD_DOWN", "to": "BTN_DPAD_DOWN"},
    {"source": "keys", "code": "BTN_DPAD_LEFT", "to": "BTN_DPAD_LEFT"},
    {"source": "keys", "code": "BTN_DPAD_RIGHT", "to": "BTN_DPAD_RIGHT"},
    {"source": "keys", "code": "BTN_C", "to": "KEY_VOLUMEUP"},
    {"source": "home", "code": "BTN_BACK", "to": "BTN_MODE"},
    {"source": "home", "code": "BTN_SELECT", "to": "BTN_START"}
  ],
  "sticks": [
    {"name": "left", "source": "sticks",
     "x": {"code": "ABS_X", "to": "ABS_X", "calibration": {"min": 0, "max": 4000, "deadzone": 100}},
     "y": {"code": "ABS_Y", "to": "ABS_Y", "invert": true}}
  ],
  "triggers": [
    {"source": "sticks", "code": "ABS_Z", "to": "ABS_Z", "calibration": {"min": 100, "max": 1100}}
  ],
  "rumble": {"source": "vib"},
  "hotkey": {"button": "BTN_MODE"}
}})";

enum { kKeys = 0, kHome = 1, kSticks = 2, kVib = 3 };

PadSpec spec() {
    PadSpec s;
    std::string err;
    EXPECT_TRUE(padd_test::parseSpec(kSpec, &s, &err)) << err;
    return s;
}

std::vector<std::optional<SourceCaps>> caps() {
    std::vector<std::optional<SourceCaps>> c(4);
    SourceCaps st;
    AbsInfo y;
    y.min = -1000;
    y.max = 1000;
    st.abs[ABS_X] = AbsInfo{};
    st.abs[ABS_Y] = y;
    st.abs[ABS_Z] = AbsInfo{};
    c[kSticks] = st;
    return c;
}

class MergerTest : public ::testing::Test {
 protected:
    void SetUp() override { m.reset(new Merger(spec(), caps())); }
    std::unique_ptr<Merger> m;
};

}  // namespace

TEST_F(MergerTest, Layout) {
    const Layout& l = m->layout();
    EXPECT_EQ(l.padKeys, (std::set<uint16_t>{BTN_SOUTH, BTN_EAST, BTN_TL, BTN_START, BTN_MODE}));
    std::set<uint16_t> abs;
    for (const auto& a : l.padAbs) abs.insert(a.first);
    EXPECT_EQ(abs, (std::set<uint16_t>{ABS_X, ABS_Y, ABS_Z, ABS_HAT0X, ABS_HAT0Y}));
    EXPECT_EQ(l.padAbs.at(ABS_X).min, kStickMin);
    EXPECT_EQ(l.padAbs.at(ABS_Z).max, kTriggerMax);
    EXPECT_EQ(l.padAbs.at(ABS_HAT0X).min, -1);
    EXPECT_EQ(l.keysKeys, (std::set<uint16_t>{KEY_VOLUMEUP}));
    EXPECT_TRUE(l.ff);
}

TEST_F(MergerTest, NoStickStillDeclaresXAndY) {
    PadSpec s;
    std::string err;
    ASSERT_TRUE(padd_test::parseSpec(
        R"({"pad": {"producer": "padd", "sources": [{"id": "k", "role": "buttons", "match": {"name": "k"}}],
            "buttons": [{"source": "k", "code": "BTN_A", "to": "BTN_SOUTH"}]}})",
        &s, &err));
    Merger x(s, {std::nullopt});
    EXPECT_EQ(x.layout().padAbs.size(), 2u);
    EXPECT_TRUE(x.layout().padAbs.count(ABS_X));
    EXPECT_FALSE(x.layout().padAbs.count(ABS_HAT0X));
    EXPECT_FALSE(x.layout().ff);
    EXPECT_TRUE(x.layout().keysKeys.empty());
}

TEST_F(MergerTest, RemapAndBatchUntilSyn) {
    std::vector<OutEvent> out;
    SourceEvent e;
    e.source = kKeys;
    e.type = EV_KEY;
    e.code = BTN_EAST;
    e.value = 1;
    m->process(e, &out);
    EXPECT_TRUE(out.empty());  // nothing before the source's SYN_REPORT
    e.type = EV_SYN;
    e.code = SYN_REPORT;
    e.value = 0;
    m->process(e, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_SOUTH, 1}, {EV_KEY, BTN_EAST, 0}}),
              (Strings{"pad BTN_SOUTH 0", "pad BTN_EAST 1", "pad SYN_REPORT 0"}));
}

TEST_F(MergerTest, UnmappedCodesAndOtherEventsAreDropped) {
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_Z, 1}, {EV_MSC, MSC_SCAN, 4}}), Strings{});
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_TL, 1}, {EV_KEY, BTN_TL, 2}}),
              (Strings{"pad BTN_TL 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_TL, 2}}), Strings{});  // autorepeat changes nothing
}

TEST_F(MergerTest, UnknownSourceIsIgnored) {
    EXPECT_EQ(feed(*m, 7, {{EV_KEY, BTN_EAST, 1}}), Strings{});
    EXPECT_EQ(feed(*m, -1, {{EV_KEY, BTN_EAST, 1}}), Strings{});
}

TEST_F(MergerTest, TwoSourcesOneTarget) {
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_START, 1}}), (Strings{"pad BTN_START 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kHome, {{EV_KEY, BTN_SELECT, 1}}), Strings{});  // already shown pressed
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_START, 0}}), Strings{});   // still held by the other
    EXPECT_EQ(feed(*m, kHome, {{EV_KEY, BTN_SELECT, 0}}), (Strings{"pad BTN_START 0", "pad SYN_REPORT 0"}));
}

TEST_F(MergerTest, DpadBecomesTheHat) {
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_DPAD_UP, 1}}), (Strings{"pad ABS_HAT0Y -1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_DPAD_RIGHT, 1}}), (Strings{"pad ABS_HAT0X 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_DPAD_DOWN, 1}}), (Strings{"pad ABS_HAT0Y 0", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_DPAD_UP, 0}}), (Strings{"pad ABS_HAT0Y 1", "pad SYN_REPORT 0"}));
}

TEST_F(MergerTest, KeyTargetGoesToTheKeyboard) {
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_C, 1}, {EV_KEY, BTN_TL, 1}}),
              (Strings{"pad BTN_TL 1", "pad SYN_REPORT 0", "keys KEY_VOLUMEUP 1", "keys SYN_REPORT 0"}));
}

TEST_F(MergerTest, StickCalibrationAndInversion) {
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_X, 4000}, {EV_ABS, ABS_Y, -1000}}),
              (Strings{"pad ABS_X 32767", "pad ABS_Y 32767", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_X, 2050}}), (Strings{"pad ABS_X 0", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_X, 9000}, {EV_ABS, ABS_Y, 1000}}),
              (Strings{"pad ABS_X 32767", "pad ABS_Y -32768", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_Z, 1100}}), (Strings{"pad ABS_Z 255", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_RX, 5}}), Strings{});  // not mapped
}

TEST_F(MergerTest, InterceptReleasesHeldButtonsInOneBatch) {
    feed(*m, kKeys, {{EV_KEY, BTN_EAST, 1}, {EV_KEY, BTN_DPAD_LEFT, 1}, {EV_KEY, BTN_C, 1}});
    feed(*m, kSticks, {{EV_ABS, ABS_X, 0}, {EV_ABS, ABS_Z, 600}});
    std::vector<OutEvent> out;
    m->setIntercept(true, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad BTN_SOUTH 0", "pad ABS_X 0", "pad ABS_Z 0", "pad ABS_HAT0X 0",
                                            "pad SYN_REPORT 0", "keys KEY_VOLUMEUP 0", "keys SYN_REPORT 0",
                                            "tap ABS_X -32768", "tap ABS_Z 128", "tap SYN_REPORT 0"}));
    EXPECT_TRUE(m->intercept());
    // Held buttons stay suppressed for the menu too; new presses go to the tap only.
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_TL, 1}}), (Strings{"tap BTN_TL 1", "tap SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_EAST, 0}}), Strings{});
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_EAST, 1}}), (Strings{"tap BTN_SOUTH 1", "tap SYN_REPORT 0"}));
    out.clear();
    m->setIntercept(true, &out);
    EXPECT_TRUE(out.empty());  // already on
}

TEST_F(MergerTest, InterceptOffResumesFromTheCurrentState) {
    feed(*m, kSticks, {{EV_ABS, ABS_X, 4000}});
    std::vector<OutEvent> out;
    m->setIntercept(true, &out);
    feed(*m, kKeys, {{EV_KEY, BTN_TL, 1}});
    feed(*m, kSticks, {{EV_ABS, ABS_X, 0}});
    out.clear();
    m->setIntercept(false, &out);
    // The menu sees everything released; the game sees the stick where it is now, and not the
    // button still held from the menu.
    EXPECT_EQ(padd_test::fmt(out), (Strings{"tap BTN_TL 0", "tap ABS_X 0", "tap SYN_REPORT 0",
                                            "pad ABS_X -32768", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_TL, 0}}), Strings{});
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_TL, 1}}), (Strings{"pad BTN_TL 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(m->shown(EV_KEY, BTN_TL), 1);
}

TEST_F(MergerTest, AxisReturnsToCentreWhenItsSourceGoes) {
    feed(*m, kSticks, {{EV_ABS, ABS_X, 4000}, {EV_ABS, ABS_Z, 1100}});
    feed(*m, kKeys, {{EV_KEY, BTN_TL, 1}});
    std::vector<OutEvent> out;
    m->dropSource(kSticks, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_X 0", "pad ABS_Z 0", "pad SYN_REPORT 0"}));
    out.clear();
    m->dropSource(kKeys, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad BTN_TL 0", "pad SYN_REPORT 0"}));
}

TEST_F(MergerTest, SynDroppedWaitsForASync) {
    feed(*m, kKeys, {{EV_KEY, BTN_TL, 1}});
    std::vector<OutEvent> out;
    SourceEvent e;
    e.source = kKeys;
    e.type = EV_KEY;
    e.code = BTN_EAST;
    e.value = 1;
    m->process(e, &out);
    e.type = EV_SYN;
    e.code = SYN_DROPPED;
    m->process(e, &out);
    // Everything up to the next SYN_REPORT is discarded, the pending press included.
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_START, 1}}), Strings{});
    EXPECT_TRUE(m->needsSync(kKeys));
    out.clear();
    m->syncSource(kKeys, {BTN_START, BTN_Z}, {}, &out);
    EXPECT_FALSE(m->needsSync(kKeys));
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad BTN_TL 0", "pad BTN_START 1", "pad SYN_REPORT 0"}));
}

TEST_F(MergerTest, SyncSetsAxesToo) {
    std::vector<OutEvent> out;
    m->syncSource(kSticks, {}, {{ABS_X, 0}, {ABS_Y, 0}, {ABS_Z, 100}}, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_X -32768", "pad SYN_REPORT 0"}));
}

TEST_F(MergerTest, AttachSourceGivesLateRanges) {
    Merger x(spec(), std::vector<std::optional<SourceCaps>>(4));
    // ABS_Y has no calibration and no node range yet: passes through.
    EXPECT_EQ(feed(x, kSticks, {{EV_ABS, ABS_Y, 500}}), (Strings{"pad ABS_Y -500", "pad SYN_REPORT 0"}));
    SourceCaps c;
    AbsInfo y;
    y.min = -1000;
    y.max = 1000;
    c.abs[ABS_Y] = y;
    x.attachSource(kSticks, c);
    EXPECT_EQ(feed(x, kSticks, {{EV_ABS, ABS_Y, 1000}}), (Strings{"pad ABS_Y -32768", "pad SYN_REPORT 0"}));
}

namespace {
const char* kJoypad = R"({"pad": {
  "producer": "kernel-joypad",
  "sources": [{"id": "joy", "role": "buttons+sticks", "match": {"name": "H700 Gamepad"}}],
  "buttons": [],
  "sticks": [{"name": "left", "source": "joy",
              "x": {"code": "ABS_X", "to": "ABS_X"}, "y": {"code": "ABS_Y", "to": "ABS_Y"}}]
}})";
}

TEST(MergerPassThrough, KeysFromTheNodeAndTheHat) {
    PadSpec s;
    std::string err;
    ASSERT_TRUE(padd_test::parseSpec(kJoypad, &s, &err)) << err;
    SourceCaps c;
    c.keys = {BTN_SOUTH, BTN_EAST, BTN_DPAD_UP, BTN_DPAD_DOWN, BTN_TRIGGER_HAPPY1};
    AbsInfo a;
    a.min = -1800;
    a.max = 1800;
    c.abs[ABS_X] = a;
    c.abs[ABS_Y] = a;
    Merger m(s, {c});
    EXPECT_EQ(m.layout().padKeys, (std::set<uint16_t>{BTN_SOUTH, BTN_EAST, BTN_TRIGGER_HAPPY1}));
    EXPECT_TRUE(m.layout().padAbs.count(ABS_HAT0Y));
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 1}, {EV_KEY, BTN_DPAD_UP, 1}, {EV_ABS, ABS_X, 1800}}),
              (Strings{"pad BTN_EAST 1", "pad ABS_X 32767", "pad ABS_HAT0Y -1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_NORTH, 1}}), Strings{});  // not a capability of the node
}

// The raw path takes every key and axis of the node as it is; a vibration or light command the kernel gives
// back on that node is neither, whatever its code.
TEST(MergerPassThrough, AVibrationOrLightCommandIsNotPassedThrough) {
    PadSpec s;
    std::string err;
    ASSERT_TRUE(padd_test::parseSpec(kJoypad, &s, &err)) << err;
    SourceCaps c;
    c.keys = {BTN_SOUTH};
    c.ff = {FF_RUMBLE};
    Merger m(s, {c});
    for (uint16_t type : {EV_FF, EV_FF_STATUS, EV_LED, EV_SND}) {
        EXPECT_EQ(feed(m, 0, {{type, BTN_SOUTH, 1}, {type, ABS_HAT0X, 1}, {type, FF_RUMBLE, 1}}), Strings{}) << type;
    }
    EXPECT_EQ(feed(m, 0, {{EV_FF, 0, 1}, {EV_KEY, BTN_SOUTH, 1}}), (Strings{"pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
}

TEST(MergerPassThrough, UnknownNodeGetsTheStandardSet) {
    PadSpec s;
    std::string err;
    ASSERT_TRUE(padd_test::parseSpec(kJoypad, &s, &err)) << err;
    Merger m(s, {std::nullopt});
    EXPECT_EQ(m.layout().padKeys.size(), 13u);
    EXPECT_TRUE(m.layout().padKeys.count(BTN_MODE));
    EXPECT_TRUE(m.layout().padAbs.count(ABS_HAT0X));
}

TEST(MergerPassThrough, NodeHatPassesThrough) {
    PadSpec s;
    std::string err;
    ASSERT_TRUE(padd_test::parseSpec(kJoypad, &s, &err)) << err;
    SourceCaps c;
    c.keys = {BTN_SOUTH};
    AbsInfo h;
    h.min = -1;
    h.max = 1;
    c.abs[ABS_HAT0X] = h;
    c.abs[ABS_X] = AbsInfo{};
    c.abs[ABS_Y] = AbsInfo{};
    Merger m(s, {c});
    EXPECT_EQ(feed(m, 0, {{EV_ABS, ABS_HAT0X, -1}}), (Strings{"pad ABS_HAT0X -1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, 0, {{EV_ABS, ABS_HAT0X, 0}}), (Strings{"pad ABS_HAT0X 0", "pad SYN_REPORT 0"}));
}

// ABXY Swap, the face-button source tag and the hotkey layer's hook (docs/linux/controls.md 5, 6).

TEST_F(MergerTest, TheTagGoesBeforeEveryFaceButton) {
    m->setFaceTag(1);
    EXPECT_TRUE(m->layout().msc);
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_EAST, 1}, {EV_KEY, BTN_TL, 1}}),
              (Strings{"pad MSC_SERIAL 1", "pad BTN_SOUTH 1", "pad BTN_TL 1", "pad SYN_REPORT 0"}));
    std::vector<OutEvent> out;
    m->setIntercept(true, &out);  // the tap carries it too
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad MSC_SERIAL 1", "pad BTN_SOUTH 0", "pad BTN_TL 0", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_SOUTH, 1}}), (Strings{"tap MSC_SERIAL 1", "tap BTN_EAST 1", "tap SYN_REPORT 0"}));
}

TEST_F(MergerTest, NoTagByDefault) {
    EXPECT_FALSE(m->layout().msc);
    EXPECT_EQ(m->faceTag(), 0);
}

TEST_F(MergerTest, SwapExchangesBottomAndRight) {
    std::vector<OutEvent> out;
    m->setSwap(true, &out);
    EXPECT_TRUE(out.empty());
    // The ARC-like map: BTN_EAST is the bottom button (BTN_SOUTH out); swapped, it is BTN_EAST.
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_EAST, 1}}), (Strings{"pad BTN_EAST 1", "pad SYN_REPORT 0"}));
    // Swap off while it is held: let go on the old code, pressed on the new one, in one batch.
    out.clear();
    m->setSwap(false, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad BTN_SOUTH 1", "pad BTN_EAST 0", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_EAST, 0}}), (Strings{"pad BTN_SOUTH 0", "pad SYN_REPORT 0"}));
    EXPECT_FALSE(m->swap());
}

TEST_F(MergerTest, SwapNeedsBothButtonsOfAPair) {
    // This pad has BTN_SOUTH and BTN_EAST but no BTN_NORTH or BTN_WEST: only the first pair swaps.
    std::vector<OutEvent> out;
    m->setSwap(true, &out);
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_SOUTH, 1}}), (Strings{"pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
}

TEST_F(MergerTest, TheHookSeesRemappedCodesAndWithholds) {
    std::vector<KeyEdge> seen;
    m->setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        std::set<uint16_t> keep;
        for (const KeyEdge& e : edges) {
            if (e.down && (e.code == BTN_MODE || e.code == BTN_TL)) keep.insert(e.code);
        }
        return keep;
    });
    // home's BTN_BACK is the pad's BTN_MODE: the hook sees BTN_MODE, and the pad shows nothing.
    EXPECT_EQ(feed(*m, kHome, {{EV_KEY, BTN_BACK, 1}}), Strings{});
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_TL, 1}, {EV_KEY, BTN_EAST, 1}}),
              (Strings{"pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(m->withheld(), (std::set<uint16_t>{BTN_TL, BTN_MODE}));
    // The d-pad is the hat, not a key: the hook never sees it.
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_DPAD_UP, 1}}), (Strings{"pad ABS_HAT0Y -1", "pad SYN_REPORT 0"}));
    // A withheld press's release is withheld too.
    EXPECT_EQ(feed(*m, kKeys, {{EV_KEY, BTN_TL, 0}}), Strings{});
    EXPECT_EQ(feed(*m, kHome, {{EV_KEY, BTN_BACK, 0}}), Strings{});
    EXPECT_TRUE(m->withheld().empty());
    // Intercept switches are no edges: the held BTN_SOUTH is not "let go" for the hook.
    size_t before = seen.size();
    std::vector<OutEvent> out;
    m->setIntercept(true, &out);
    EXPECT_EQ(seen.size(), before);
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_MODE, true}, {BTN_SOUTH, true}, {BTN_TL, true}, {BTN_TL, false},
                                          {BTN_MODE, false}}));
}

// Room for external pads (docs/linux/controls.md 4.11; DECISIONS.md OA-85), each a member by position, and
// the other players' devices, which have members only.

namespace {

AbsInfo range(int32_t min, int32_t max, int32_t flat = 0) {
    AbsInfo a;
    a.min = min;
    a.max = max;
    a.flat = flat;
    return a;
}

// An Xbox 360 pad through xpad.
SourceCaps xpadCaps() {
    SourceCaps c;
    c.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_SELECT, BTN_START, BTN_MODE,
              BTN_THUMBL, BTN_THUMBR};
    for (uint16_t a : {ABS_X, ABS_Y, ABS_RX, ABS_RY}) c.abs[a] = range(-32768, 32767, 128);
    c.abs[ABS_Z] = range(0, 255);
    c.abs[ABS_RZ] = range(0, 255);
    c.abs[ABS_HAT0X] = range(-1, 1);
    c.abs[ABS_HAT0Y] = range(-1, 1);
    c.ff = {FF_RUMBLE};
    return c;
}

}  // namespace

TEST(MergeRoom, TheLayoutHasTheStandardSetFromTheStart) {
    Merger plain(spec(), caps());
    Merger room(spec(), caps(), true);
    for (uint16_t k : {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2, BTN_SELECT,
                       BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR}) {
        EXPECT_TRUE(room.layout().padKeys.count(k)) << k;
    }
    for (uint16_t a : {ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_HAT0X, ABS_HAT0Y}) {
        EXPECT_TRUE(room.layout().padAbs.count(a)) << a;
    }
    EXPECT_FALSE(room.layout().padAbs.count(ABS_RZ));  // device.json's trigger axes only
    EXPECT_TRUE(room.layout().ff);
    EXPECT_FALSE(plain.layout().padAbs.count(ABS_RX));
    EXPECT_EQ(room.layout().keysKeys, plain.layout().keysKeys);
    EXPECT_EQ(plain.attachMember(xpadCaps(), 2), -1);
    EXPECT_EQ(plain.memberCount(), 0);
}

TEST(MergeRoom, RoutesForTheBluetoothXboxLayout) {
    Merger room(spec(), caps(), true);
    SourceCaps bt;
    bt.keys = {BTN_SOUTH, BTN_C, KEY_BACK, KEY_HOMEPAGE, BTN_DPAD_UP};
    for (uint16_t a : {ABS_X, ABS_Y, ABS_Z, ABS_RZ}) bt.abs[a] = range(0, 65535);
    bt.abs[ABS_GAS] = range(0, 1023);
    bt.abs[ABS_BRAKE] = range(0, 1023);
    bt.abs[ABS_HAT0X] = range(-1, 1);
    bt.abs[ABS_HAT0Y] = range(-1, 1);
    const MergedRoutes r = mergedRoutes(bt, room.layout(), 4);
    std::map<uint16_t, Target> buttons(r.buttons.begin(), r.buttons.end());
    EXPECT_EQ(buttons.size(), 4u);  // BTN_C goes nowhere
    EXPECT_EQ(buttons[BTN_SOUTH], (Target{TargetKind::PadKey, BTN_SOUTH}));
    EXPECT_EQ(buttons[KEY_BACK], (Target{TargetKind::PadKey, BTN_SELECT}));
    EXPECT_EQ(buttons[KEY_HOMEPAGE], (Target{TargetKind::PadKey, BTN_MODE}));
    EXPECT_EQ(buttons[BTN_DPAD_UP], (Target{TargetKind::Hat, BTN_DPAD_UP}));
    std::map<uint16_t, std::pair<uint16_t, bool>> axes;  // from -> (to, trigger)
    for (const AxisMap& a : r.axes) {
        EXPECT_EQ(a.source, 4);
        axes[a.code] = {a.to, a.trigger};
    }
    EXPECT_EQ(axes.size(), 5u);
    EXPECT_EQ(axes[ABS_X], std::make_pair(static_cast<uint16_t>(ABS_X), false));
    EXPECT_EQ(axes[ABS_Y], std::make_pair(static_cast<uint16_t>(ABS_Y), false));
    EXPECT_EQ(axes[ABS_Z], std::make_pair(static_cast<uint16_t>(ABS_RX), false));   // its right stick
    EXPECT_EQ(axes[ABS_RZ], std::make_pair(static_cast<uint16_t>(ABS_RY), false));
    EXPECT_EQ(axes[ABS_BRAKE], std::make_pair(static_cast<uint16_t>(ABS_Z), true));  // its left trigger
    // Its right trigger: no ABS_RZ on this pad, so BTN_TR2 past half travel.
    EXPECT_EQ(r.triggerKeys, (std::vector<std::pair<uint16_t, uint16_t>>{{ABS_GAS, BTN_TR2}}));
    EXPECT_TRUE(r.hat);
}

TEST(MergeRoom, TheMergedPadByPositionWithItsOwnTag) {
    Merger m(spec(), caps(), true);
    m.setFaceTag(1);
    std::vector<OutEvent> out;
    const int x = m.attachMember(xpadCaps(), 2);
    ASSERT_EQ(x, 4);  // after device.json's four sources
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_SOUTH, 1}}), (Strings{"pad MSC_SERIAL 2", "pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_SOUTH, 0}}), (Strings{"pad MSC_SERIAL 2", "pad BTN_SOUTH 0", "pad SYN_REPORT 0"}));
    // The built-in pad's own bottom button (its BTN_EAST) keeps its tag.
    EXPECT_EQ(feed(m, kKeys, {{EV_KEY, BTN_EAST, 1}}), (Strings{"pad MSC_SERIAL 1", "pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, kKeys, {{EV_KEY, BTN_EAST, 0}}), (Strings{"pad MSC_SERIAL 1", "pad BTN_SOUTH 0", "pad SYN_REPORT 0"}));
    // Its right stick, its left trigger on device.json's trigger axis, its right trigger as BTN_TR2,
    // its hat.
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RX, 32767}, {EV_ABS, ABS_Z, 255}, {EV_ABS, ABS_RZ, 255}, {EV_ABS, ABS_HAT0Y, -1}}),
              (Strings{"pad BTN_TR2 1", "pad ABS_Z 255", "pad ABS_RX 32767", "pad ABS_HAT0Y -1", "pad SYN_REPORT 0"}));
    // Taken out: everything it held is let go and its axes are at rest; its events go nowhere after.
    out.clear();
    m.detachMember(x, &out);
    EXPECT_EQ(padd_test::fmt(out),
              (Strings{"pad BTN_TR2 0", "pad ABS_Z 0", "pad ABS_RX 0", "pad ABS_HAT0Y 0", "pad SYN_REPORT 0"}));
    EXPECT_FALSE(m.isMember(x));
    EXPECT_EQ(m.memberCount(), 0);
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_SOUTH, 1}}), Strings{});
}

TEST(MergeRoom, SwapCarriesTheMergedPadsTag) {
    Merger m(spec(), caps(), true);
    m.setFaceTag(1);
    std::vector<OutEvent> out;
    const int x = m.attachMember(xpadCaps(), 2);
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_SOUTH, 1}}), (Strings{"pad MSC_SERIAL 2", "pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
    m.setSwap(true, &out);
    EXPECT_EQ(padd_test::fmt(out),
              (Strings{"pad MSC_SERIAL 2", "pad BTN_SOUTH 0", "pad MSC_SERIAL 2", "pad BTN_EAST 1", "pad SYN_REPORT 0"}));
}

TEST(MergeRoom, ATriggerKeyHasHysteresis) {
    Merger m(spec(), caps(), true);
    std::vector<OutEvent> out;
    const int x = m.attachMember(xpadCaps(), 2);
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RZ, 200}}), (Strings{"pad BTN_TR2 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RZ, 100}}), Strings{});  // above kTriggerRelease: still down
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RZ, 50}}), (Strings{"pad BTN_TR2 0", "pad SYN_REPORT 0"}));
    // A resync with the trigger pulled presses it again; with it at rest, lets it go.
    m.syncSource(x, {}, {{ABS_RZ, 255}}, &out);
    out.clear();
    m.syncSource(x, {}, {{ABS_RZ, 0}}, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad BTN_TR2 0", "pad SYN_REPORT 0"}));
}

// The merged pad's stick and the device's own: the built-in stick drives the output while the merged
// one rests, the merged one while it is pushed.
TEST(MergeRoom, TheMergedStickWinsOffRest) {
    Merger m(spec(), caps(), true);
    std::vector<OutEvent> out;
    const int x = m.attachMember(xpadCaps(), 2);
    // The built-in stick (0..4000, deadzone 100) pushed fully right.
    EXPECT_EQ(feed(m, kSticks, {{EV_ABS, ABS_X, 4000}}), (Strings{"pad ABS_X 32767", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_X, 0}}), Strings{});  // the merged stick at rest
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_X, -32768}}), (Strings{"pad ABS_X -32768", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_X, 0}}), (Strings{"pad ABS_X 32767", "pad SYN_REPORT 0"}));
}

// Real sticks do not rest at 0. A pad that lies on the table, its stick a little off the middle and trembling,
// never takes the stick from the one played on; the one moved last has it (player_slots_plan.md 7.4).
TEST(MergeRoom, AnIdlePadsStickNeverTakesTheBuiltInOne) {
    Merger m(spec(), caps(), true);
    SourceCaps xbox = xpadCaps(), sense = xpadCaps();
    xbox.abs[ABS_X] = range(-32768, 32767);
    sense.abs[ABS_X] = range(0, 255);
    const int x = m.attachMember(xbox, 2), y = m.attachMember(sense, 2);
    feed(m, x, {{EV_ABS, ABS_X, 800}});
    feed(m, y, {{EV_ABS, ABS_X, 125}});
    EXPECT_EQ(feed(m, kSticks, {{EV_ABS, ABS_X, 4000}}), (Strings{"pad ABS_X 32767", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_X, 760}}), Strings{});
    EXPECT_EQ(feed(m, y, {{EV_ABS, ABS_X, 126}}), Strings{});
    EXPECT_EQ(feed(m, kSticks, {{EV_ABS, ABS_X, 0}}), (Strings{"pad ABS_X -32768", "pad SYN_REPORT 0"}));
    // Back in the middle it is at rest, not where an idle pad rests.
    EXPECT_EQ(feed(m, kSticks, {{EV_ABS, ABS_X, 2000}}), (Strings{"pad ABS_X 0", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_X, 820}}), Strings{});
    // Picked up, the pad has it; let go a little off the middle, the built-in stick held since then does.
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_X, 32767}}), (Strings{"pad ABS_X 32767", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, kSticks, {{EV_ABS, ABS_X, 0}}), (Strings{"pad ABS_X -32768", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_X, 800}}), Strings{});
}

// The same for the triggers, whose rest is one end of their travel.
TEST(MergeRoom, AnIdlePadsTriggerNeverTakesTheBuiltInOne) {
    Merger m(spec(), caps(), true);
    const int x = m.attachMember(xpadCaps(), 2);
    feed(m, x, {{EV_ABS, ABS_Z, 3}});
    EXPECT_EQ(feed(m, kSticks, {{EV_ABS, ABS_Z, 1100}}), (Strings{"pad ABS_Z 255", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_Z, 4}}), Strings{});
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_Z, 200}}), (Strings{"pad ABS_Z 200", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_Z, 3}}), (Strings{"pad ABS_Z 255", "pad SYN_REPORT 0"}));
}

// OA-76 Q10: a merged pad reaches Thimsy Gamepad by position through its code family. xpad's X (the
// left button, 307) is BTN_WEST there, its Y (308) BTN_NORTH; the Xbox One S pad's first Bluetooth
// firmware's X (306) BTN_WEST, Y (307) BTN_NORTH, LB (308) BTN_TL, RB (309) BTN_TR, View (310)
// BTN_SELECT, Menu (311) BTN_START, the stick clicks (312, 313) BTN_THUMBL and BTN_THUMBR and its Xbox
// button (KEY_MENU) BTN_MODE.
TEST(MergeRoom, RoutesByEachFamilysPositions) {
    Merger room(spec(), caps(), true);
    const MergedRoutes x = mergedRoutes(xpadCaps(), room.layout(), 4, android::bmap::PadCodes::XInput);
    std::map<uint16_t, Target> xb(x.buttons.begin(), x.buttons.end());
    EXPECT_EQ(xb[BTN_SOUTH], (Target{TargetKind::PadKey, BTN_SOUTH}));
    EXPECT_EQ(xb[307], (Target{TargetKind::PadKey, BTN_WEST}));
    EXPECT_EQ(xb[308], (Target{TargetKind::PadKey, BTN_NORTH}));
    EXPECT_EQ(xb[BTN_MODE], (Target{TargetKind::PadKey, BTN_MODE}));
    SourceCaps legacy;
    legacy.keys = {KEY_MENU, BTN_SOUTH, BTN_EAST, BTN_C, BTN_NORTH, BTN_WEST, BTN_Z, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2};
    const MergedRoutes l = mergedRoutes(legacy, room.layout(), 4, android::bmap::PadCodes::XboxBtLegacy);
    std::map<uint16_t, Target> lb(l.buttons.begin(), l.buttons.end());
    EXPECT_EQ(lb.size(), 11u);  // every one of its keys has a place
    EXPECT_EQ(lb[BTN_C], (Target{TargetKind::PadKey, BTN_WEST}));
    EXPECT_EQ(lb[BTN_NORTH], (Target{TargetKind::PadKey, BTN_NORTH}));
    EXPECT_EQ(lb[BTN_WEST], (Target{TargetKind::PadKey, BTN_TL}));
    EXPECT_EQ(lb[BTN_Z], (Target{TargetKind::PadKey, BTN_TR}));
    EXPECT_EQ(lb[BTN_TL], (Target{TargetKind::PadKey, BTN_SELECT}));
    EXPECT_EQ(lb[BTN_TR], (Target{TargetKind::PadKey, BTN_START}));
    EXPECT_EQ(lb[BTN_TL2], (Target{TargetKind::PadKey, BTN_THUMBL}));
    EXPECT_EQ(lb[BTN_TR2], (Target{TargetKind::PadKey, BTN_THUMBR}));
    EXPECT_EQ(lb[KEY_MENU], (Target{TargetKind::PadKey, BTN_MODE}));
    // Attached so, an xpad pad's X reaches the pad as BTN_WEST, with its tag.
    Merger m(spec(), caps(), true);
    m.setFaceTag(1);
    const int at = m.attachMember(xpadCaps(), 2, android::bmap::PadCodes::XInput);
    EXPECT_EQ(feed(m, at, {{EV_KEY, 307, 1}}),
              (Strings{"pad MSC_SERIAL 2", "pad BTN_WEST 1", "pad SYN_REPORT 0"}));
}

// A HORIPAD S numbers its left button first, so its codes from 308 on are gamepad.rst's for other places,
// and its Capture button (317, gamepad.rst's left stick click) has no place: it presses nothing.
TEST(MergeRoom, ADirectInputPadsCaptureButtonIsNoStickClick) {
    Merger room(spec(), caps(), true);
    SourceCaps hori;
    for (uint16_t k = 304; k <= 317; ++k) hori.keys.insert(k);
    const MergedRoutes r = mergedRoutes(hori, room.layout(), 4, android::bmap::PadCodes::DirectInput);
    std::map<uint16_t, Target> to(r.buttons.begin(), r.buttons.end());
    EXPECT_EQ(to[304], (Target{TargetKind::PadKey, BTN_WEST}));
    EXPECT_EQ(to[307], (Target{TargetKind::PadKey, BTN_NORTH}));
    EXPECT_EQ(to[308], (Target{TargetKind::PadKey, BTN_TL}));
    EXPECT_EQ(to[314], (Target{TargetKind::PadKey, BTN_THUMBL}));
    EXPECT_EQ(to.count(317), 0u);
}

// A HORIPAD 4 with its switch on PS4: a DualShock 4's report. Its right stick is ABS_Z and ABS_RZ though it has
// ABS_RX and ABS_RY, which are its triggers, at 0 at rest.
TEST(MergeRoom, ADirectInputPadWithADualShock4sAxes) {
    SourceCaps hori;
    for (uint16_t k = 304; k <= 317; ++k) hori.keys.insert(k);
    for (uint16_t a : {ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_RZ}) hori.abs[a] = range(0, 255);
    Merger m(spec(), caps(), true);
    std::vector<OutEvent> out;
    const int x = m.attachMember(hori, 2, android::bmap::PadCodes::DirectInput);
    m.syncSource(x, {}, {{ABS_X, 128}, {ABS_Y, 128}, {ABS_Z, 128}, {ABS_RZ, 128}, {ABS_RX, 0}, {ABS_RY, 0}}, &out);
    EXPECT_EQ(m.shown(EV_KEY, BTN_TR2), 0);
    EXPECT_EQ(m.shown(EV_ABS, ABS_Z), 0);
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_Z, 255}, {EV_ABS, ABS_RZ, 0}}),
              (Strings{"pad ABS_RX 32767", "pad ABS_RY -32768", "pad SYN_REPORT 0"}));
    // This device.json has a left trigger axis and no right one: BTN_TR2 past half travel.
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RX, 255}, {EV_ABS, ABS_RY, 255}}),
              (Strings{"pad BTN_TR2 1", "pad ABS_Z 255", "pad SYN_REPORT 0"}));

    // The "press a button to find it" watch reads the same axes: a trigger pulled is a press, the stick is none.
    PressWatch w = PressWatch::external(hori, android::bmap::PadCodes::DirectInput);
    EXPECT_FALSE(w.event(EV_ABS, ABS_Z, 255));
    EXPECT_TRUE(w.event(EV_ABS, ABS_RX, 255));

    // A Saitek Cyborg with a fifth axis between them (SDL: the right stick on a2 and a4), and the HORIPAD on
    // PS3 with none: the right stick as before, the triggers their keys.
    hori.abs.erase(ABS_RY);
    for (int pad = 0; pad < 2; ++pad) {
        const MergedRoutes routes = mergedRoutes(hori, m.layout(), 4, android::bmap::PadCodes::DirectInput);
        std::map<uint16_t, uint16_t> axes;
        for (const AxisMap& a : routes.axes) axes[a.code] = a.to;
        EXPECT_EQ(axes,
                  (std::map<uint16_t, uint16_t>{{ABS_X, ABS_X}, {ABS_Y, ABS_Y}, {ABS_Z, ABS_RX}, {ABS_RZ, ABS_RY}}));
        hori.abs.erase(ABS_RX);
    }
}

// A pad merged in with a button held (merge turned on, or a reassignment, made with that pad's
// buttons): the button is no press on Thimsy Gamepad, to the game or to the hotkey layer, until it
// is let go and pressed again. Its stick goes on where it is.
TEST(MergeRoom, KeysHeldWhenThePadIsAdoptedAreNoPress) {
    Merger m(spec(), caps(), true);
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{};
    });
    std::vector<OutEvent> out;
    const int x = m.attachMember(xpadCaps(), 2);
    m.syncSource(x, {BTN_SOUTH, BTN_MODE}, {{ABS_RX, 32767}}, &out, /*adopt=*/true);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_RX 32767", "pad SYN_REPORT 0"}));
    EXPECT_TRUE(seen.empty());
    // Their releases are nothing either.
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_SOUTH, 0}, {EV_KEY, BTN_MODE, 0}}), Strings{});
    EXPECT_TRUE(seen.empty());
    // Pressed again: an ordinary press.
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_SOUTH, 1}}), (Strings{"pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_SOUTH, true}}));
    // A plain resync (SYN_DROPPED) is no adoption: a key down there is pressed.
    out.clear();
    m.syncSource(x, {BTN_SOUTH, BTN_TL}, {{ABS_RX, 32767}}, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad BTN_TL 1", "pad SYN_REPORT 0"}));
}

// The merged pad taken out with gone (the Router always passes it): its held keys are let go on
// Thimsy Gamepad, but the hotkey layer hears no release (a function button held as the pad went is no
// tap); they are reported for it to forget. A key the built-in pad still holds is not among them.
TEST(MergeRoom, TakenOutQuietlyReportsTheKeysOnlyItHeld) {
    Merger m(spec(), caps(), true);
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        std::set<uint16_t> keep;
        for (const KeyEdge& e : edges) {
            if (e.down && e.code == BTN_MODE) keep.insert(BTN_MODE);
        }
        return keep;
    });
    std::vector<OutEvent> out;
    const int x = m.attachMember(xpadCaps(), 2);
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_MODE, 1}, {EV_KEY, BTN_TL, 1}}), (Strings{"pad BTN_TL 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, kKeys, {{EV_KEY, BTN_TL, 1}}), Strings{});  // the built-in L1 too (remapped to BTN_TL)
    seen.clear();
    out.clear();
    std::set<uint16_t> gone;
    m.detachMember(x, &out, &gone);
    EXPECT_FALSE(m.isMember(x));
    EXPECT_EQ(gone, (std::set<uint16_t>{BTN_MODE}));  // BTN_TL is still the built-in pad's
    EXPECT_TRUE(seen.empty());
    EXPECT_TRUE(m.withheld().empty());
    EXPECT_EQ(padd_test::fmt(out), Strings{});  // the built-in L1 holds BTN_TL; BTN_MODE was withheld
}

// parity-10: the gate over the layout's trigger axes (the fixture's ABS_Z, calibrated
// 100..1100). The synthetic BTN_TL2 is the hook's only; the axis is the game's, held back
// while a trigger chord has it.
TEST_F(MergerTest, TriggerAxisChordBlockAndSyntheticKey) {
    std::vector<KeyEdge> seen;
    m->setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{};
    });
    std::vector<OutEvent> out;
    m->setTriggerChord(true, &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_Z, 1100}}), Strings{});
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TL2, true}}));
    EXPECT_EQ(m->shown(EV_ABS, ABS_Z), 0);
    out.clear();
    m->setTriggerChord(false, &out);
    EXPECT_TRUE(out.empty());  // still pulled: the tail stays held back
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_Z, 100}}), Strings{});
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_Z, 1100}}), (Strings{"pad ABS_Z 255", "pad SYN_REPORT 0"}));
    // Held before the chord: the game's until let go.
    out.clear();
    m->setTriggerChord(true, &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_Z, 100}}), (Strings{"pad ABS_Z 0", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_Z, 1100}}), Strings{});
}

// The hook keeps the synthetic BTN_TL2 with no chord on (a chord press in the function
// button's own batch, or a Custom Button Action's rule on L2): ABS_Z reads at rest until the
// key is let go, as a kept key is kept from the game.
TEST_F(MergerTest, AKeptTriggerKeyHoldsTheAxisAtRest) {
    bool keepIt = true;
    std::vector<KeyEdge> seen;
    m->setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return keepIt ? std::set<uint16_t>{BTN_TL2} : std::set<uint16_t>{};
    });
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_Z, 1100}}), Strings{});
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TL2, true}}));
    EXPECT_EQ(m->withheld(), (std::set<uint16_t>{BTN_TL2}));
    EXPECT_EQ(m->shown(EV_ABS, ABS_Z), 0);
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_Z, 100}}), Strings{});
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TL2, true}, {BTN_TL2, false}}));
    EXPECT_TRUE(m->withheld().empty());
    // Not kept: the same pull is the game's.
    keepIt = false;
    EXPECT_EQ(feed(*m, kSticks, {{EV_ABS, ABS_Z, 1100}}), (Strings{"pad ABS_Z 255", "pad SYN_REPORT 0"}));
}

// A trigger held as its source goes is no release of L2 to the hook: it is reported with the keys gone.
TEST_F(MergerTest, ATriggerHeldAsItsSourceGoesIsNotLetGo) {
    std::vector<KeyEdge> seen;
    m->setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{};
    });
    feed(*m, kSticks, {{EV_ABS, ABS_Z, 1100}});
    ASSERT_EQ(seen, (std::vector<KeyEdge>{{BTN_TL2, true}}));
    seen.clear();
    std::vector<OutEvent> out;
    std::set<uint16_t> gone;
    m->dropSource(kSticks, &out, &gone);
    EXPECT_TRUE(seen.empty());
    EXPECT_EQ(gone, (std::set<uint16_t>{BTN_TL2}));
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_Z 0", "pad SYN_REPORT 0"}));  // the game has it at rest
}

// The ARC-like layout has no trigger axes: the gate has no sides and nothing changes (a
// merged pad's triggers are BTN_TL2/BTN_TR2 keys there, withheld as before).
TEST(Merger, NoTriggerAxesNoGate) {
    PadSpec s;
    std::string err;
    ASSERT_TRUE(padd_test::parseSpec(
        R"({"pad": {"producer": "padd", "sources": [{"id": "k", "role": "buttons", "match": {"name": "k"}}],
            "buttons": [{"source": "k", "code": "BTN_A", "to": "BTN_SOUTH"}]}})",
        &s, &err));
    Merger x(s, {std::nullopt}, true);
    std::vector<OutEvent> out;
    x.setTriggerChord(true, &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(feed(x, 0, {{EV_KEY, BTN_SOUTH, 1}}), (Strings{"pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
    x.setTriggerChord(false, &out);
    EXPECT_TRUE(out.empty());
}

// A merged pad attaching with its trigger held while a chord is on: held from before, as an
// adopted key is, and unseen by the hook until let go and pulled afresh.
TEST(MergeRoom, AdoptedMergedTriggerIsHeldFromBefore) {
    Merger m(spec(), caps(), true);
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{};
    });
    std::vector<OutEvent> out;
    m.setTriggerChord(true, &out);
    const int x = m.attachMember(xpadCaps(), 2);
    m.syncSource(x, {}, {{ABS_Z, 200}}, &out, /*adopt=*/true);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_Z 200", "pad SYN_REPORT 0"}));
    EXPECT_TRUE(seen.empty());
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_Z, 0}}), (Strings{"pad ABS_Z 0", "pad SYN_REPORT 0"}));
    EXPECT_TRUE(seen.empty());
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_Z, 255}}), Strings{});  // pulled afresh: the chord's
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TL2, true}}));
}

// A real BTN_TL2 and the trigger axis held together are one press to the hook, let go when
// both are (the gate's synthetic key unions with the real one in physicalKeys()).
TEST(MergeRoom, RealAndSyntheticTriggerKeysAreOnePress) {
    Merger m(spec(), caps(), true);
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{};
    });
    SourceCaps ds = xpadCaps();
    ds.keys.insert(BTN_TL2);  // a DualSense: the key and ABS_Z both
    std::vector<OutEvent> out;
    const int x = m.attachMember(ds, 2);
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_TL2, 1}}), (Strings{"pad BTN_TL2 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_Z, 255}}), (Strings{"pad ABS_Z 255", "pad SYN_REPORT 0"}));
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TL2, true}}));
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_TL2, 0}}), (Strings{"pad BTN_TL2 0", "pad SYN_REPORT 0"}));
    EXPECT_EQ(seen.size(), 1u);  // the axis still holds it for the hook
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_Z, 0}}), (Strings{"pad ABS_Z 0", "pad SYN_REPORT 0"}));
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TL2, true}, {BTN_TL2, false}}));
}

// ---- several members, and another player's device ----

TEST(Members, AButtonHeldByTwoIsDownUntilBothLetGo) {
    Merger m(spec(), caps(), true);
    const int x = m.attachMember(xpadCaps(), 2), y = m.attachMember(xpadCaps(), 2);
    EXPECT_EQ(x, 4);
    EXPECT_EQ(y, 5);
    EXPECT_EQ(m.memberCount(), 2);
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_SOUTH, 1}}), (Strings{"pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, y, {{EV_KEY, BTN_SOUTH, 1}}), Strings{});
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_SOUTH, 0}}), Strings{});
    std::vector<OutEvent> out;
    m.detachMember(y, &out);  // the last to hold it goes
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad BTN_SOUTH 0", "pad SYN_REPORT 0"}));
    // Its place is the next one's, and what it held is not.
    const int z = m.attachMember(xpadCaps(), 2);
    EXPECT_EQ(z, y);
    EXPECT_EQ(feed(m, z, {{EV_KEY, BTN_TL, 1}}), (Strings{"pad BTN_TL 1", "pad SYN_REPORT 0"}));
}

TEST(Members, EachStickIsItsOwnAndTheHatsAdd) {
    Merger m(spec(), caps(), true);
    const int x = m.attachMember(xpadCaps(), 2), y = m.attachMember(xpadCaps(), 2);
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_X, 32767}, {EV_ABS, ABS_HAT0X, -1}}),
              (Strings{"pad ABS_X 32767", "pad ABS_HAT0X -1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, y, {{EV_ABS, ABS_X, 0}, {EV_ABS, ABS_HAT0Y, 1}}), (Strings{"pad ABS_HAT0Y 1", "pad SYN_REPORT 0"}));
    std::vector<OutEvent> out;
    m.detachMember(x, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_X 0", "pad ABS_HAT0X 0", "pad SYN_REPORT 0"}));
}

// Two people press opposite ways: the d-pad goes where it was pressed last, as a stick does, and back to the
// one still held when that is let go. The built-in d-pad is buttons, a member's a hat.
TEST(Members, TheDpadPressedLastWinsOverTheBuiltInOne) {
    Merger m(spec(), caps(), true);
    const int x = m.attachMember(xpadCaps(), 2);
    EXPECT_EQ(feed(m, kKeys, {{EV_KEY, BTN_DPAD_LEFT, 1}}), (Strings{"pad ABS_HAT0X -1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_HAT0X, 1}}), (Strings{"pad ABS_HAT0X 1", "pad SYN_REPORT 0"}));
    // Down on one pad and right on the other are both there.
    EXPECT_EQ(feed(m, kKeys, {{EV_KEY, BTN_DPAD_DOWN, 1}}), (Strings{"pad ABS_HAT0Y 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_HAT0X, 0}}), (Strings{"pad ABS_HAT0X -1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, kKeys, {{EV_KEY, BTN_DPAD_LEFT, 0}}), (Strings{"pad ABS_HAT0X 0", "pad SYN_REPORT 0"}));
    // The other way round.
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_HAT0X, 1}}), (Strings{"pad ABS_HAT0X 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, kKeys, {{EV_KEY, BTN_DPAD_LEFT, 1}}), (Strings{"pad ABS_HAT0X -1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, kKeys, {{EV_KEY, BTN_DPAD_LEFT, 0}}), (Strings{"pad ABS_HAT0X 1", "pad SYN_REPORT 0"}));
    // Left with right on one pad is neither, and leaves the direction to the other.
    EXPECT_EQ(feed(m, kKeys, {{EV_KEY, BTN_DPAD_LEFT, 1}}), (Strings{"pad ABS_HAT0X -1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, kKeys, {{EV_KEY, BTN_DPAD_RIGHT, 1}}), (Strings{"pad ABS_HAT0X 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_HAT0X, 0}}), (Strings{"pad ABS_HAT0X 0", "pad SYN_REPORT 0"}));
}

TEST(Members, OfTwoHatsTheOnePressedLastWins) {
    Merger m(spec(), caps(), true);
    const int x = m.attachMember(xpadCaps(), 2), y = m.attachMember(xpadCaps(), 2);
    feed(m, x, {{EV_ABS, ABS_HAT0Y, -1}});
    EXPECT_EQ(feed(m, y, {{EV_ABS, ABS_HAT0Y, 1}}), (Strings{"pad ABS_HAT0Y 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, y, {{EV_ABS, ABS_HAT0Y, 0}}), (Strings{"pad ABS_HAT0Y -1", "pad SYN_REPORT 0"}));
    feed(m, x, {{EV_ABS, ABS_HAT0Y, 0}});
    feed(m, y, {{EV_ABS, ABS_HAT0Y, 1}});
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_HAT0Y, -1}}), (Strings{"pad ABS_HAT0Y -1", "pad SYN_REPORT 0"}));
    std::vector<OutEvent> out;
    m.detachMember(x, &out);  // switched off with its d-pad held: the other's direction is back
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_HAT0Y 1", "pad SYN_REPORT 0"}));
}

// A d-pad button held as a menu opens or closes is no press there, though it was pressed last.
TEST(Members, ADpadButtonHeldAcrossTheMenuTakesNothingFromAHat) {
    Merger m(spec(), caps(), true);
    const int x = m.attachMember(xpadCaps(), 2);
    feed(m, x, {{EV_ABS, ABS_HAT0X, 1}});
    feed(m, kKeys, {{EV_KEY, BTN_DPAD_LEFT, 1}});
    EXPECT_EQ(m.shown(EV_ABS, ABS_HAT0X), -1);
    std::vector<OutEvent> out;
    m.setIntercept(true, &out);
    EXPECT_EQ(m.shown(EV_ABS, ABS_HAT0X), 1);
    m.setIntercept(false, &out);
    EXPECT_EQ(m.shown(EV_ABS, ABS_HAT0X), 1);
    feed(m, kKeys, {{EV_KEY, BTN_DPAD_LEFT, 0}});
    feed(m, kKeys, {{EV_KEY, BTN_DPAD_LEFT, 1}});
    EXPECT_EQ(m.shown(EV_ABS, ABS_HAT0X), -1);
}

// Another player's device behind its gate: the order the d-pads moved in there counts as it opens.
TEST(PlayerDevice, TheDpadPressedLastBehindTheGateWinsAsItOpens) {
    Merger one(spec(), caps(), true);
    Merger m(one.layout());
    const int x = m.attachMember(xpadCaps(), 2), y = m.attachMember(xpadCaps(), 2);
    std::vector<OutEvent> out;
    m.setGated(true, &out);
    feed(m, y, {{EV_ABS, ABS_HAT0X, 1}});
    feed(m, x, {{EV_ABS, ABS_HAT0X, -1}});
    feed(m, x, {{EV_ABS, ABS_HAT0Y, 1}});
    feed(m, y, {{EV_ABS, ABS_HAT0Y, -1}});
    m.setGated(false, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_HAT0X -1", "pad ABS_HAT0Y -1", "pad SYN_REPORT 0"}));
}

// The keys of a member are never pressed twice across a sync, and a member taken out mid-report is quiet.
TEST(Members, EventsOfAFreePlaceGoNowhere) {
    Merger m(spec(), caps(), true);
    const int x = m.attachMember(xpadCaps(), 2);
    std::vector<OutEvent> out;
    m.detachMember(x, &out);
    m.detachMember(x, &out);  // again: nothing
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_SOUTH, 1}}), Strings{});
    m.syncSource(x, {BTN_SOUTH}, {{ABS_X, 32767}}, &out);
    EXPECT_TRUE(out.empty());
    EXPECT_FALSE(m.isMember(kKeys));
}

TEST(PlayerDevice, HasPlayerOnesLayoutAndNoHotkeyLayer) {
    Merger one(spec(), caps(), true);
    Merger two(one.layout());
    EXPECT_EQ(two.layout().padKeys, one.layout().padKeys);
    EXPECT_EQ(two.layout().padAbs.size(), one.layout().padAbs.size());
    EXPECT_FALSE(one.layout().keysKeys.empty());
    EXPECT_TRUE(two.layout().keysKeys.empty());
    const int x = two.attachMember(xpadCaps(), 2);
    EXPECT_EQ(x, 0);
    // A trigger axis goes straight to the game: there is no gate and no synthetic key.
    std::vector<OutEvent> out;
    two.setTriggerChord(true, &out);
    EXPECT_EQ(feed(two, x, {{EV_ABS, ABS_Z, 255}}), (Strings{"pad ABS_Z 255", "pad SYN_REPORT 0"}));
}

TEST(PlayerDevice, TheGateLetsGoAndSuppresses) {
    Merger one(spec(), caps(), true);
    Merger m(one.layout());
    const int x = m.attachMember(xpadCaps(), 2);
    feed(m, x, {{EV_KEY, BTN_SOUTH, 1}, {EV_ABS, ABS_X, 32767}});
    std::vector<OutEvent> out;
    m.setGated(true, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad BTN_SOUTH 0", "pad ABS_X 0", "pad SYN_REPORT 0"}));
    out.clear();
    m.setGated(true, &out);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_EAST, 1}}), Strings{});
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_SOUTH, 0}}), Strings{});
    m.setGated(false, &out);  // BTN_EAST held as the menu closes; the stick still pushed
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad ABS_X 32767", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_EAST, 0}}), Strings{});
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_EAST, 1}}), (Strings{"pad BTN_EAST 1", "pad SYN_REPORT 0"}));
}

TEST(PlayerDevice, ABlockedKeyIsNeverSent) {
    Merger one(spec(), caps(), true);
    Merger m(one.layout());
    m.setBlockedKeys({BTN_MODE});
    const int x = m.attachMember(xpadCaps(), 2);
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_MODE, 1}}), Strings{});
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_SOUTH, 1}}), (Strings{"pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_MODE, 0}, {EV_KEY, BTN_SOUTH, 0}}), (Strings{"pad BTN_SOUTH 0", "pad SYN_REPORT 0"}));
}

// ---- pads with odd layouts ----

TEST(MergeRoom, ATriggerThatIsOnlyAKeyPullsTheAxis) {
    // A Switch Pro pad: ZL is BTN_TL2 and there is no trigger axis. Where the device has one (the
    // fixture's ABS_Z) a game reads the trigger there, so it is pulled fully with the key.
    SourceCaps pro = xpadCaps();
    pro.keys.insert(BTN_TL2);
    pro.keys.insert(BTN_TR2);
    pro.abs.erase(ABS_Z);
    pro.abs.erase(ABS_RZ);
    Merger one(spec(), caps(), true);
    Merger m(one.layout());
    const int x = m.attachMember(pro, 2);
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_TL2, 1}}), (Strings{"pad BTN_TL2 1", "pad ABS_Z 255", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_TL2, 0}}), (Strings{"pad BTN_TL2 0", "pad ABS_Z 0", "pad SYN_REPORT 0"}));
    // The fixture has no ABS_RZ: the key alone.
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_TR2, 1}}), (Strings{"pad BTN_TR2 1", "pad SYN_REPORT 0"}));
    std::vector<OutEvent> out;
    m.detachMember(x, &out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad BTN_TR2 0", "pad SYN_REPORT 0"}));
}

TEST(MergeRoom, AJoysticksButtonsAreInTheCommonOrder) {
    Merger room(spec(), caps(), true);
    SourceCaps joy;
    for (uint16_t k = BTN_TRIGGER; k < BTN_TRIGGER + 14; ++k) joy.keys.insert(k);
    const MergedRoutes r = mergedRoutes(joy, room.layout(), 4);
    std::map<uint16_t, Target> b(r.buttons.begin(), r.buttons.end());
    EXPECT_EQ(b.size(), 12u);  // the 13th and 14th go nowhere
    EXPECT_EQ(b[BTN_TRIGGER], (Target{TargetKind::PadKey, BTN_NORTH}));
    EXPECT_EQ(b[BTN_TRIGGER + 2], (Target{TargetKind::PadKey, BTN_SOUTH}));
    EXPECT_EQ(b[BTN_TRIGGER + 9], (Target{TargetKind::PadKey, BTN_START}));
    // A gamepad that has some of them besides its own buttons is read by its own.
    joy.keys.insert(BTN_SOUTH);
    EXPECT_EQ(mergedRoutes(joy, room.layout(), 4).buttons.size(), 1u);
}

// ---- Keep Running: a parked game coming back ----

// The Router's tests hold one button of the device's own across a resume; here an external pad's analog R2
// (a key on this layout) and its stick too. Every key is let go and the stick comes back where it is, so the
// game neither keeps a button down nor loses a direction still held; R2 is no press until it is let go.
TEST(MergeRoom, AResumeLetsKeysAndTriggersGoAndShowsTheStick) {
    Merger m(spec(), caps(), true);
    const int x = m.attachMember(xpadCaps(), 2);
    feed(m, kKeys, {{EV_KEY, BTN_EAST, 1}});
    feed(m, x, {{EV_ABS, ABS_X, 32767}, {EV_ABS, ABS_RZ, 255}});
    std::vector<OutEvent> out;
    m.releaseHeld(&out);
    EXPECT_EQ(padd_test::fmt(out), (Strings{"pad BTN_SOUTH 0", "pad BTN_TR2 0", "pad ABS_X 0", "pad SYN_REPORT 0",
                                            "pad ABS_X 32767", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RZ, 200}}), Strings{});  // still pulled
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RZ, 0}}), Strings{});
    EXPECT_EQ(feed(m, kKeys, {{EV_KEY, BTN_EAST, 0}}), Strings{});
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RZ, 255}}), (Strings{"pad BTN_TR2 1", "pad SYN_REPORT 0"}));
}

// ---- a resync (the kernel dropped events) with an external pad's analog trigger held ----

// R2 let up to between the two points is still down: a resync there is no release in the game.
TEST(MergeRoom, AResyncKeepsATriggerDownBetweenItsPoints) {
    Merger m(spec(), caps(), true);
    std::vector<OutEvent> out;
    const int x = m.attachMember(xpadCaps(), 2);
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RZ, 200}}), (Strings{"pad BTN_TR2 1", "pad SYN_REPORT 0"}));
    m.syncSource(x, {}, {{ABS_RZ, 100}}, &out);
    EXPECT_EQ(padd_test::fmt(out), Strings{});
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RZ, 50}}), (Strings{"pad BTN_TR2 0", "pad SYN_REPORT 0"}));
}

// R2 held as the menu opens or closes stays no press through a resync, until it is let go and pulled again.
TEST(MergeRoom, AResyncIsNoPressOfATriggerHeldAcrossTheMenu) {
    Merger m(spec(), caps(), true);
    std::vector<OutEvent> out;
    const int x = m.attachMember(xpadCaps(), 2);
    feed(m, x, {{EV_ABS, ABS_RZ, 255}});
    m.setIntercept(true, &out);
    out.clear();
    m.syncSource(x, {}, {{ABS_RZ, 255}}, &out);
    EXPECT_EQ(padd_test::fmt(out), Strings{});
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RZ, 0}}), Strings{});
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RZ, 255}}), (Strings{"tap BTN_TR2 1", "tap SYN_REPORT 0"}));
    m.setIntercept(false, &out);
    out.clear();
    m.syncSource(x, {}, {{ABS_RZ, 255}}, &out);
    EXPECT_EQ(padd_test::fmt(out), Strings{});
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RZ, 0}}), Strings{});
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RZ, 255}}), (Strings{"pad BTN_TR2 1", "pad SYN_REPORT 0"}));
}

// R2 held as its pad joined stays unheard by the hotkey layer, and by the game, through a resync.
TEST(MergeRoom, AResyncIsNoPressOfATriggerHeldAsItsPadJoined) {
    Merger m(spec(), caps(), true);
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{};
    });
    std::vector<OutEvent> out;
    const int x = m.attachMember(xpadCaps(), 2);
    m.syncSource(x, {}, {{ABS_RZ, 255}}, &out, /*adopt=*/true);
    m.syncSource(x, {}, {{ABS_RZ, 255}}, &out);
    EXPECT_EQ(padd_test::fmt(out), Strings{});
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RZ, 0}}), Strings{});
    EXPECT_TRUE(seen.empty());
    EXPECT_EQ(feed(m, x, {{EV_ABS, ABS_RZ, 255}}), (Strings{"pad BTN_TR2 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(seen, (std::vector<KeyEdge>{{BTN_TR2, true}}));
}

// ---- the RG ARC's A, B, X and Y as an Xbox pad's (setPrinted; DECISIONS.md CU-ARCD-LABELS-1) ----

namespace {

// The ARC-D's own pad with room for controllers. Its first source has the buttons, by gamepad.rst's codes: SOUTH
// is printed B, EAST A, NORTH X and WEST Y.
Merger arc() {
    PadSpec s;
    std::string err;
    EXPECT_TRUE(loadPadSpec(padd_test::linuxDir() + "/board/rk3566/devices/anbernic-rg-arc-d.json", &s, &err)) << err;
    return Merger(s, std::vector<std::optional<SourceCaps>>(s.sources.size()), true);
}
Strings printedOn(Merger& m, bool on = true, bool xy = true) {
    std::vector<OutEvent> out;
    m.setPrinted(on, xy, &out);
    return padd_test::fmt(out);
}
Strings one(const std::string& key, int value) {
    return {"pad " + key + " " + std::to_string(value), "pad SYN_REPORT 0"};
}

}  // namespace

TEST(Printed, EachOfTheFourButtonsIsTheXboxPadsOfThatName) {
    Merger m = arc();
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 1}}), one("BTN_EAST", 1));  // off: by position
    feed(m, 0, {{EV_KEY, BTN_EAST, 0}});
    EXPECT_EQ(printedOn(m), Strings{});
    const struct { uint16_t raw; const char* gives; } buttons[] = {
        {BTN_EAST, "BTN_SOUTH"},   // A
        {BTN_SOUTH, "BTN_EAST"},   // B
        {BTN_NORTH, "BTN_WEST"},   // X
        {BTN_WEST, "BTN_NORTH"},   // Y
        {BTN_C, "BTN_THUMBR"},     // C and Z, the shoulders and the rest stay
        {BTN_Z, "BTN_THUMBL"},
        {BTN_TL, "BTN_TL"},
        {BTN_START, "BTN_START"},
    };
    for (const auto& b : buttons) {
        EXPECT_EQ(feed(m, 0, {{EV_KEY, b.raw, 1}}), one(b.gives, 1)) << b.gives;
        EXPECT_EQ(feed(m, 0, {{EV_KEY, b.raw, 0}}), one(b.gives, 0)) << b.gives;
    }
}

// Joey64 (xyCrossed): A and B alone.
TEST(Printed, XAndYStayWhereTheProgramCrossesThemItself) {
    Merger m = arc();
    printedOn(m, true, false);
    const struct { uint16_t raw; const char* gives; } buttons[] = {
        {BTN_EAST, "BTN_SOUTH"}, {BTN_SOUTH, "BTN_EAST"}, {BTN_NORTH, "BTN_NORTH"}, {BTN_WEST, "BTN_WEST"}};
    for (const auto& b : buttons) {
        EXPECT_EQ(feed(m, 0, {{EV_KEY, b.raw, 1}}), one(b.gives, 1)) << b.gives;
        EXPECT_EQ(feed(m, 0, {{EV_KEY, b.raw, 0}}), one(b.gives, 0)) << b.gives;
    }
    // Off: which two it is for is no change, so a held button stays.
    printedOn(m, false);
    feed(m, 0, {{EV_KEY, BTN_NORTH, 1}});
    EXPECT_EQ(printedOn(m, false, true), Strings{});
    feed(m, 0, {{EV_KEY, BTN_NORTH, 0}});
    printedOn(m, true, false);
    // X held as Mouse Mode, which has all four, comes on over it: let go, and no press.
    feed(m, 0, {{EV_KEY, BTN_NORTH, 1}});
    EXPECT_EQ(printedOn(m), one("BTN_NORTH", 0));
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_NORTH, 0}}), Strings{});
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_NORTH, 1}}), one("BTN_WEST", 1));
}

TEST(Printed, AMergedXboxPadsButtonsStay) {
    Merger m = arc();
    std::vector<OutEvent> out;
    const int x = m.attachMember(xpadCaps(), 2, android::bmap::PadCodes::XInput);
    ASSERT_EQ(x, 3);
    printedOn(m);
    const struct { uint16_t raw; const char* gives; } buttons[] = {
        {304, "BTN_SOUTH"}, {305, "BTN_EAST"}, {307, "BTN_WEST"}, {308, "BTN_NORTH"}};  // xpad's A, B, X, Y
    for (const auto& b : buttons) {
        EXPECT_EQ(feed(m, x, {{EV_KEY, b.raw, 1}}), one(b.gives, 1)) << b.gives;
        EXPECT_EQ(feed(m, x, {{EV_KEY, b.raw, 0}}), one(b.gives, 0)) << b.gives;
    }
    // The ARC's B held with the pad's A: two buttons. The ARC's A held with the pad's A: one, till both let go.
    EXPECT_EQ(feed(m, x, {{EV_KEY, 304, 1}}), one("BTN_SOUTH", 1));
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_SOUTH, 1}}), one("BTN_EAST", 1));
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_SOUTH, 0}}), one("BTN_EAST", 0));
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 1}}), Strings{});
    EXPECT_EQ(feed(m, x, {{EV_KEY, 304, 0}}), Strings{});
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 0}}), one("BTN_SOUTH", 0));
}

TEST(Printed, EachPadsTagGoesWithItsButton) {
    Merger m = arc();
    m.setFaceTag(1);
    const int x = m.attachMember(xpadCaps(), 2);
    printedOn(m);
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 1}}), (Strings{"pad MSC_SERIAL 1", "pad BTN_SOUTH 1", "pad SYN_REPORT 0"}));
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_EAST, 1}}), (Strings{"pad MSC_SERIAL 2", "pad BTN_EAST 1", "pad SYN_REPORT 0"}));
}

TEST(Printed, AbxySwapTurnsTheNewLayoutRound) {
    Merger m = arc();
    std::vector<OutEvent> out;
    const int x = m.attachMember(xpadCaps(), 2);
    printedOn(m);
    m.setSwap(true, &out);
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 1}}), one("BTN_EAST", 1));
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_NORTH, 1}}), one("BTN_NORTH", 1));
    EXPECT_EQ(feed(m, x, {{EV_KEY, BTN_SOUTH, 1}}), Strings{});  // the pad's A is b as the swap has it: down already
}

// Button Remap is for the button the game gets: "A (South)" is printed A here.
TEST(Printed, ButtonRemapIsForTheButtonTheGameGets) {
    Merger m = arc();
    std::vector<OutEvent> out;
    printedOn(m);
    android::padxform::Config c;
    c.remapButtons = {{304, 310}};
    m.setXform(c, &out);
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 1}}), one("BTN_TL", 1));
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_SOUTH, 1}}), one("BTN_EAST", 1));
}

TEST(Printed, TheHotkeyLayerHasTheButtonsAsBefore) {
    Merger m = arc();
    std::vector<KeyEdge> seen;
    m.setKeyHook([&](const std::vector<KeyEdge>& edges) {
        seen.insert(seen.end(), edges.begin(), edges.end());
        return std::set<uint16_t>{BTN_EAST};  // printed A, taken for a hotkey
    });
    printedOn(m);
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 1}}), Strings{});
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_SOUTH, 1}}), one("BTN_EAST", 1));  // B is not
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 0}}), Strings{});
    EXPECT_TRUE(seen == (std::vector<KeyEdge>{{BTN_EAST, true}, {BTN_SOUTH, true}, {BTN_EAST, false}}));
}

TEST(Printed, NanosMenusGetTheButtonsAsBefore) {
    Merger m = arc();
    std::vector<OutEvent> out;
    printedOn(m);
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 1}}), one("BTN_SOUTH", 1));
    m.setIntercept(true, &out);
    EXPECT_EQ(padd_test::fmt(out), one("BTN_SOUTH", 0));
    feed(m, 0, {{EV_KEY, BTN_EAST, 0}});
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 1}}), (Strings{"tap BTN_EAST 1", "tap SYN_REPORT 0"}));
    // A program that ends or starts under the menu moves nothing in it.
    EXPECT_EQ(printedOn(m, false), Strings{});
    EXPECT_EQ(printedOn(m), Strings{});
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 0}}), (Strings{"tap BTN_EAST 0", "tap SYN_REPORT 0"}));
}

TEST(Printed, AButtonHeldAcrossTheChangeIsNoPress) {
    Merger m = arc();
    const int x = m.attachMember(xpadCaps(), 2);
    feed(m, 0, {{EV_KEY, BTN_EAST, 1}, {EV_KEY, BTN_TL, 1}});
    feed(m, x, {{EV_KEY, BTN_NORTH, 1}});
    EXPECT_EQ(printedOn(m), one("BTN_EAST", 0));  // let go; L, and the other pad's, stay held
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 0}}), Strings{});
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 1}}), one("BTN_SOUTH", 1));
    EXPECT_EQ(printedOn(m, false), one("BTN_SOUTH", 0));
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 0}}), Strings{});
    EXPECT_EQ(feed(m, 0, {{EV_KEY, BTN_EAST, 1}}), one("BTN_EAST", 1));
}
