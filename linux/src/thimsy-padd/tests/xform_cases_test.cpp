// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The pad settings held to the cases Android is held to (OA-72, OA-73): Nano's
// nano/test/fixtures/padtransform/cases.json, which Nano's NanoPadTransform_test runs as well. Every
// section through the shared headers padd compiles (nano/NanoPadRemap.h, nano/NanoPadTransform.h), and
// the pipeline cases once more through padd's own output stage (core/Xform.h) on a gamepad.rst device,
// so the stage's turn into gammapad's code space and back, and its keeping of untouched axes, are
// what the cases say.
#include <linux/input.h>
#include <stdlib.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "NanoPadRemap.h"
#include "NanoPadTransform.h"
#include "core/Xform.h"
#include "gtest/gtest.h"
#include "padd_test_util.h"
#include "thimsy/atomic_file.h"
#include "thimsy/json.h"

using namespace padd;
using thimsy::json::Value;
namespace px = android::padxform;
namespace pr = android::padremap;

namespace {

// nano/test/fixtures (THIMSY_NANO_FIXTURES, set by the Makefile and CTest).
std::string fixturesDir() {
    const char* d = getenv("THIMSY_NANO_FIXTURES");
    return d && *d ? d : padd_test::tracesDir() + "/../../../../../nano/test/fixtures";
}

const Value& cases() {
    static Value doc;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        std::string text, err;
        if (!thimsy::readFile(fixturesDir() + "/padtransform/cases.json", &text) ||
            !thimsy::json::parse(text, &doc, &err)) {
            doc = Value();
        }
    }
    return doc;
}

const std::vector<Value>& section(const char* name) {
    const Value* v = cases().find(name);
    EXPECT_TRUE(v && v->isArray() && v->size() > 0) << name;
    static const std::vector<Value> none;
    return v ? v->elements() : none;
}

int num(const Value& v) { return static_cast<int>(v.asInt()); }

// Element i of an array (a size_t, so a literal 0 is never taken for a key).
const Value& at(const Value& v, size_t i) { return v[i]; }

std::set<int> intSet(const Value* v) {
    std::set<int> out;
    if (!v) return out;
    for (const Value& e : v->elements()) out.insert(num(e));
    return out;
}

std::map<int, int32_t> pairs(const Value* v) {
    std::map<int, int32_t> out;
    if (!v) return out;
    for (const Value& e : v->elements()) out[num(at(e, 0))] = num(at(e, 1));
    return out;
}

// A case's settings object as the store.
StoreGet store(const Value* settings) {
    return [settings](const std::string& key) {
        if (!settings) return std::string();
        const Value* v = settings->find(key);
        return v ? v->asString() : std::string();
    };
}

}  // namespace

TEST(XformCases, TheStrings) {
    for (const Value& c : section("remap")) {
        const std::string in = c["in"].asString();
        std::map<int, int> want;
        for (const Value& p : c["map"].elements()) want[num(at(p, 0))] = num(at(p, 1));
        const std::map<int, int> got = pr::parseRemap(in);
        EXPECT_TRUE(got == want) << in;
        EXPECT_EQ(pr::serializeRemap(got), c["out"].asString()) << in;
    }
    for (const Value& c : section("combos")) {
        const std::vector<pr::Combo> got = pr::parseCombos(c["in"].asString());
        std::vector<pr::Combo> want;
        for (const Value& w : c["want"].elements()) want.push_back({num(at(w, 0)), num(at(w, 1)), num(at(w, 2))});
        EXPECT_TRUE(got == want) << c["in"].asString();
        EXPECT_EQ(pr::serializeCombos(got), c["out"].asString());
    }
    for (const Value& c : section("codes")) {
        const std::set<int> got = pr::parseCodeList(c["in"].asString());
        EXPECT_TRUE(got == intSet(c.find("want"))) << c["in"].asString();
        EXPECT_EQ(pr::serializeCodeList(got), c["out"].asString());
    }
    for (const Value& c : section("axis_btn")) {
        const std::vector<pr::AxisButton> got = pr::parseAxisButtons(c["in"].asString());
        std::vector<pr::AxisButton> want;
        for (const Value& w : c["want"].elements()) {
            pr::AxisButton r;
            r.axis = num(at(w, 0));
            r.button = num(at(w, 1));
            r.on = num(at(w, 2));
            r.off = num(at(w, 3));
            r.keepAxis = at(w, 4).asString() == "b";
            want.push_back(r);
        }
        EXPECT_TRUE(got == want) << c["in"].asString();
        EXPECT_EQ(pr::serializeAxisButtons(got), c["out"].asString());
    }
    for (const Value& c : section("btn_axis")) {
        const std::vector<pr::ButtonAxis> got = pr::parseButtonAxes(c["in"].asString());
        std::vector<pr::ButtonAxis> want;
        for (const Value& w : c["want"].elements()) {
            pr::ButtonAxis r;
            r.button = num(at(w, 0));
            r.axis = num(at(w, 1));
            r.value = num(at(w, 2));
            r.keepButton = num(at(w, 3)) == 1;
            want.push_back(r);
        }
        EXPECT_TRUE(got == want) << c["in"].asString();
        EXPECT_EQ(pr::serializeButtonAxes(got), c["out"].asString());
    }
}

TEST(XformCases, TheUserCalibration) {
    for (const Value& c : section("user_cal")) {
        const std::string value = c["value"].asString();
        const Value* points = c.find("points");
        const bool valid = points && points->isArray();
        px::UserCal cal;
        ASSERT_EQ(px::parseUserCal(value, &cal), valid) << value;
        if (!valid) continue;
        for (const Value& p : points->elements()) {
            EXPECT_EQ(px::applyUserCal(cal, num(at(p, 0))), num(at(p, 1))) << value << " at " << num(at(p, 0));
        }
    }
}

// The store's values through padd's own reader (thimsy/padd_protocol.h's names).
TEST(XformCases, TheConfigThroughPaddsNames) {
    for (const Value& c : section("config")) {
        const px::Config cfg = xformConfigFrom(store(c.find("settings")));
        EXPECT_EQ(cfg.identity(), c["identity"].asBool());
        if (c.find("invert_left")) {
            EXPECT_EQ(cfg.invertLeft, c["invert_left"].asBool());
        }
        if (c.find("analog_to_dpad")) {
            EXPECT_EQ(cfg.analogToDpad, c["analog_to_dpad"].asBool());
        }
        if (c.find("sensitivity")) {
            EXPECT_EQ(cfg.sensitivity, num(c["sensitivity"]));
        }
        if (c.find("dpad_threshold")) {
            EXPECT_EQ(cfg.dpadThreshold, num(c["dpad_threshold"]));
        }
        if (c.find("user_cal")) {
            std::set<int> axes;
            for (const auto& kv : cfg.userCal) axes.insert(kv.first);
            EXPECT_TRUE(axes == intSet(c.find("user_cal")));
        }
    }
}

// Each pipeline case through the shared pipeline as it stands.
TEST(XformCases, ThePipeline) {
    int steps = 0;
    for (const Value& c : section("pipeline")) {
        const std::string name = c["name"].asString();
        px::Pipeline p;
        p.setConfig(xformConfigFrom(store(c.find("settings"))));
        px::Caps caps;
        caps.keys = intSet(c["caps"].find("keys"));
        caps.axes = intSet(c["caps"].find("axes"));
        for (const Value& st : c["steps"].elements()) {
            px::State in;
            in.keys = intSet(st.find("keys"));
            in.axes = pairs(st.find("axes"));
            const px::State out = p.apply(in, num(st["t"]), caps);
            std::map<int, int32_t> want;
            for (int a : caps.axes) want[a] = 0;
            for (const auto& kv : pairs(st.find("want_axes"))) want[kv.first] = kv.second;
            EXPECT_TRUE(out.keys == intSet(st.find("want_keys"))) << name << " at " << num(st["t"]);
            EXPECT_TRUE(out.axes == want) << name << " at " << num(st["t"]);
            ++steps;
        }
    }
    EXPECT_GT(steps, 30);
}

// The same cases through core/Xform.h's stage on a gamepad.rst device whose axes have the normalised
// ranges (a stick and the hat -32768..32767, a trigger 0..32767): its keys are the cases' codes with
// gamepad.rst's top and left buttons (307 and 308) crossed back, and what comes out must be the cases'.
TEST(XformCases, ThePipelineThroughPaddsStage) {
    int steps = 0;
    for (const Value& c : section("pipeline")) {
        const std::string name = c["name"].asString();
        XformStage stage;
        std::set<uint16_t> keys;
        for (int k : intSet(c["caps"].find("keys"))) keys.insert(static_cast<uint16_t>(px::standardFromRule(k)));
        std::map<uint16_t, XformAxis> axes;
        for (int a : intSet(c["caps"].find("axes"))) {
            XformAxis x;
            x.trigger = px::isTriggerAxis(a);
            x.min = x.trigger ? 0 : px::kNormMin;
            x.max = px::kNormMax;
            axes[static_cast<uint16_t>(a)] = x;
        }
        stage.setDevice(keys, axes, android::bmap::PadCodes::Standard);
        stage.setConfig(xformConfigFrom(store(c.find("settings"))));
        for (const Value& st : c["steps"].elements()) {
            std::set<uint16_t> k;
            for (int code : intSet(st.find("keys"))) {
                const uint16_t dev = static_cast<uint16_t>(px::standardFromRule(code));
                if (keys.count(dev)) k.insert(dev);  // a key the device lacks never comes from it
            }
            std::map<uint16_t, int32_t> a;
            for (const auto& ax : axes) a[ax.first] = 0;
            for (const auto& kv : pairs(st.find("axes"))) {
                if (axes.count(static_cast<uint16_t>(kv.first))) a[static_cast<uint16_t>(kv.first)] = kv.second;
            }
            stage.apply(&k, &a, static_cast<int64_t>(num(st["t"])) * 1000000);
            std::set<uint16_t> wantKeys;
            for (int code : intSet(st.find("want_keys"))) wantKeys.insert(static_cast<uint16_t>(px::standardFromRule(code)));
            std::map<uint16_t, int32_t> wantAxes;
            for (const auto& ax : axes) wantAxes[ax.first] = 0;
            for (const auto& kv : pairs(st.find("want_axes"))) wantAxes[static_cast<uint16_t>(kv.first)] = kv.second;
            EXPECT_TRUE(k == wantKeys) << name << " at " << num(st["t"]);
            EXPECT_TRUE(a == wantAxes) << name << " at " << num(st["t"]);
            ++steps;
        }
    }
    EXPECT_GT(steps, 30);
}

// gammapad's space is the XInput family's face buttons on gamepad.rst's others (NanoPadRemap.h): the
// stage's crossing agrees with NanoPadStandard.h's tables for every position.
TEST(XformCases, RuleSpaceIsGammapadsVirtualPad) {
    namespace bmap = android::bmap;
    for (int i = 0; i < bmap::kFamilyButtonCount; ++i) {
        const bmap::Phys p = bmap::kStandardButtons[i].phys;
        const int standard = bmap::standardEvdevOf(p);
        const int xinput = bmap::evdevOf(bmap::PadCodes::XInput, p);
        EXPECT_EQ(px::ruleFromStandard(standard), xinput) << standard;
    }
}
