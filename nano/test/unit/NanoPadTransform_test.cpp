// The pad settings' strings and pipeline (NanoPadRemap.h, NanoPadTransform.h) on the cases thimsy-padd's
// xform_cases_test runs as well (test/fixtures/padtransform/cases.json), so Nano's editors, gammapad
// and padd read each value and transform each pad state the same way (OA-72, OA-73). Plain C++ and
// NanoJson: also built and run on the host.

#include <gtest/gtest.h>

#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "NanoJson.h"
#include "NanoPadRemap.h"
#include "NanoPadTransform.h"
#include "nano_test_fs.h"
#include "nano_test_util.h"

using namespace android;

namespace {

njson::Value cases() {
    std::ifstream f(nanotest::fixture("padtransform/cases.json"), std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    njson::Value doc;
    EXPECT_TRUE(njson::parse(s.str(), &doc));
    return doc;
}

const njson::Value& section(const njson::Value& doc, const char* name) {
    static const njson::Value empty;
    const njson::Value* v = doc.find(name);
    EXPECT_TRUE(v && v->isArray() && !v->arr.empty()) << name;
    return v ? *v : empty;
}

std::set<int> intSet(const njson::Value* v) {
    std::set<int> out;
    if (!v) return out;
    for (const auto& e : v->arr) out.insert(e.asInt());
    return out;
}

std::map<int, int32_t> pairs(const njson::Value* v) {
    std::map<int, int32_t> out;
    if (!v) return out;
    for (const auto& e : v->arr) out[e.arr[0].asInt()] = e.arr[1].asInt();
    return out;
}

// A store made of a case's settings object.
struct Settings {
    const njson::Value* obj = nullptr;
    std::string operator()(const std::string& key) const { return obj ? obj->getString(key) : std::string(); }
};

}  // namespace

TEST(PadTransform, RemapStrings) {
    const njson::Value doc = cases();
    for (const auto& c : section(doc, "remap").arr) {
        const std::string in = c.getString("in");
        const std::map<int, int> got = padremap::parseRemap(in);
        std::map<int, int> want;
        for (const auto& p : c.find("map")->arr) want[p.arr[0].asInt()] = p.arr[1].asInt();
        EXPECT_EQ(got, want) << in;
        EXPECT_EQ(padremap::serializeRemap(got), c.getString("out")) << in;
    }
}

TEST(PadTransform, ComboStrings) {
    const njson::Value doc = cases();
    for (const auto& c : section(doc, "combos").arr) {
        const std::string in = c.getString("in");
        const std::vector<padremap::Combo> got = padremap::parseCombos(in);
        std::vector<padremap::Combo> want;
        for (const auto& w : c.find("want")->arr) want.push_back({w.arr[0].asInt(), w.arr[1].asInt(), w.arr[2].asInt()});
        EXPECT_TRUE(got == want) << in;
        EXPECT_EQ(padremap::serializeCombos(got), c.getString("out")) << in;
    }
}

TEST(PadTransform, CodeLists) {
    const njson::Value doc = cases();
    for (const auto& c : section(doc, "codes").arr) {
        const std::string in = c.getString("in");
        const std::set<int> got = padremap::parseCodeList(in);
        EXPECT_EQ(got, intSet(c.find("want"))) << in;
        EXPECT_EQ(padremap::serializeCodeList(got), c.getString("out")) << in;
    }
}

TEST(PadTransform, AxisButtonStrings) {
    const njson::Value doc = cases();
    for (const auto& c : section(doc, "axis_btn").arr) {
        const std::string in = c.getString("in");
        const std::vector<padremap::AxisButton> got = padremap::parseAxisButtons(in);
        std::vector<padremap::AxisButton> want;
        for (const auto& w : c.find("want")->arr) {
            padremap::AxisButton r;
            r.axis = w.arr[0].asInt();
            r.button = w.arr[1].asInt();
            r.on = w.arr[2].asInt();
            r.off = w.arr[3].asInt();
            r.keepAxis = w.arr[4].asString() == "b";
            want.push_back(r);
        }
        EXPECT_TRUE(got == want) << in;
        EXPECT_EQ(padremap::serializeAxisButtons(got), c.getString("out")) << in;
    }
}

TEST(PadTransform, ButtonAxisStrings) {
    const njson::Value doc = cases();
    for (const auto& c : section(doc, "btn_axis").arr) {
        const std::string in = c.getString("in");
        const std::vector<padremap::ButtonAxis> got = padremap::parseButtonAxes(in);
        std::vector<padremap::ButtonAxis> want;
        for (const auto& w : c.find("want")->arr) {
            padremap::ButtonAxis r;
            r.button = w.arr[0].asInt();
            r.axis = w.arr[1].asInt();
            r.value = w.arr[2].asInt();
            r.keepButton = w.arr[3].asInt() == 1;
            want.push_back(r);
        }
        EXPECT_TRUE(got == want) << in;
        EXPECT_EQ(padremap::serializeButtonAxes(got), c.getString("out")) << in;
    }
}

TEST(PadTransform, UserCalibration) {
    const njson::Value doc = cases();
    for (const auto& c : section(doc, "user_cal").arr) {
        const std::string value = c.getString("value");
        padxform::UserCal cal;
        const njson::Value* points = c.find("points");
        const bool valid = points && points->isArray();
        ASSERT_EQ(padxform::parseUserCal(value, &cal), valid) << value;
        if (!valid) continue;
        for (const auto& p : points->arr) {
            EXPECT_EQ(padxform::applyUserCal(cal, p.arr[0].asInt()), p.arr[1].asInt()) << value << " at " << p.arr[0].asInt();
        }
    }
}

TEST(PadTransform, ConfigFromTheStore) {
    const njson::Value doc = cases();
    for (const auto& c : section(doc, "config").arr) {
        Settings get{c.find("settings")};
        const padxform::Config cfg = padxform::configFrom(get);
        EXPECT_EQ(cfg.identity(), c.getBool("identity"));
        if (c.find("invert_left")) EXPECT_EQ(cfg.invertLeft, c.getBool("invert_left"));
        if (c.find("analog_to_dpad")) EXPECT_EQ(cfg.analogToDpad, c.getBool("analog_to_dpad"));
        if (c.find("sensitivity")) EXPECT_EQ(cfg.sensitivity, c.getInt("sensitivity"));
        if (c.find("dpad_threshold")) EXPECT_EQ(cfg.dpadThreshold, c.getInt("dpad_threshold"));
        if (c.find("user_cal")) {
            std::set<int> axes;
            for (const auto& kv : cfg.userCal) axes.insert(kv.first);
            EXPECT_EQ(axes, intSet(c.find("user_cal")));
        }
    }
}

TEST(PadTransform, PipelineCases) {
    const njson::Value doc = cases();
    int steps = 0;
    for (const auto& c : section(doc, "pipeline").arr) {
        const std::string name = c.getString("name");
        padxform::Pipeline p;
        Settings get{c.find("settings")};
        p.setConfig(padxform::configFrom(get));
        padxform::Caps caps;
        caps.keys = intSet(c.find("caps")->find("keys"));
        caps.axes = intSet(c.find("caps")->find("axes"));
        for (const auto& st : c.find("steps")->arr) {
            padxform::State in;
            in.keys = intSet(st.find("keys"));
            in.axes = pairs(st.find("axes"));
            const padxform::State out = p.apply(in, st.getInt("t"), caps);
            EXPECT_EQ(out.keys, intSet(st.find("want_keys"))) << name << " at " << st.getInt("t");
            std::map<int, int32_t> want;
            for (int a : caps.axes) want[a] = 0;
            for (const auto& kv : pairs(st.find("want_axes"))) want[kv.first] = kv.second;
            EXPECT_EQ(out.axes, want) << name << " at " << st.getInt("t");
            ++steps;
        }
    }
    EXPECT_GT(steps, 30);
}

// A configuration that changes nothing leaves the state alone, and a new one forgets the old state.
TEST(PadTransform, IdentityAndReconfiguration) {
    padxform::Pipeline p;
    EXPECT_FALSE(p.active());
    EXPECT_FALSE(p.setConfig(padxform::Config{}));
    padxform::Config c;
    c.combos = padremap::parseCombos("314+315=316");
    EXPECT_TRUE(p.setConfig(c));
    EXPECT_TRUE(p.active());
    EXPECT_FALSE(p.setConfig(c));
    padxform::Caps caps;
    caps.keys = {314, 315, 316};
    padxform::State in;
    in.keys = {314, 315};
    std::map<int, int> origin;
    EXPECT_EQ(p.apply(in, 0, caps, &origin).keys, (std::set<int>{316}));
    EXPECT_EQ(origin.at(316), 314);
}

// Add Combo with two buttons that have a combo already: the new one takes its place, and every other
// entry stays as written.
TEST(PadTransform, AnAddedComboReplacesThePairsOldOne) {
    using padremap::addCombo;
    EXPECT_EQ(addCombo("", "310+311=317"), "310+311=317");
    EXPECT_EQ(addCombo("310+311=316", "310+311=317"), "310+311=317");
    EXPECT_EQ(addCombo("311+310=316", "310+311=317"), "310+311=317");          // the other order
    EXPECT_EQ(addCombo("0x136 + 0x137=0x13c", "310+311=317"), "310+311=317");  // written another way
    EXPECT_EQ(addCombo("310+311=316,314+315=316,311+310=318", "310+311=317"), "314+315=316,310+311=317");
    // One button in common, entries the parser refuses, and other ways of writing: kept.
    EXPECT_EQ(addCombo("310+312=316,313+311=316", "310+311=317"), "310+312=316,313+311=316,310+311=317");
    EXPECT_EQ(addCombo("abc,310+311, 0x13a+0x13b=0x13c", "310+311=317"), "abc,310+311, 0x13a+0x13b=0x13c,310+311=317");
}

// Add Mapping with an axis and button that have a rule already, the same way.
TEST(PadTransform, AnAddedAxisButtonReplacesTheOldRule) {
    using padremap::addAxisButton;
    EXPECT_EQ(addAxisButton("", "10:310:80:60:h"), "10:310:80:60:h");
    EXPECT_EQ(addAxisButton("10:310:50:40:h", "10:310:80:60:h"), "10:310:80:60:h");
    EXPECT_EQ(addAxisButton("10:310:80:60:h,9:311:80:60:h", "10:310:80:60:b"), "9:311:80:60:h,10:310:80:60:b");
    EXPECT_EQ(addAxisButton("0xa:0x136", "10:310:80:60:h"), "10:310:80:60:h");  // the short form
    // Another button, another axis, the axis's other direction and refused entries: kept.
    EXPECT_EQ(addAxisButton("10:311:50:40:h,9:310:50:40", "10:310:80:60:h"), "10:311:50:40:h,9:310:50:40,10:310:80:60:h");
    EXPECT_EQ(addAxisButton("0:310:50:40:h,0:310:-50:40:h", "0:310:80:60:h"), "0:310:-50:40:h,0:310:80:60:h");
    EXPECT_EQ(addAxisButton("10:310:50:40:q, 5:304:80", "10:310:80:60:h"), "10:310:50:40:q, 5:304:80,10:310:80:60:h");
}

// What the player then feels: the new combo's button, the new threshold, and the axis kept.
TEST(PadTransform, TheAddedRuleActs) {
    padxform::Caps caps;
    caps.keys = {310, 311, 316, 317};
    caps.axes = {10};
    padxform::State in;
    auto out = [&](const char* key, const std::string& value) {
        padxform::Pipeline p;
        p.setConfig(padxform::configFrom([&](const std::string& k) { return k == key ? value : std::string(); }));
        return p.apply(in, 0, caps);
    };
    in.keys = {310, 311};
    EXPECT_EQ(out(padxform::kComboMapKey, padremap::addCombo("310+311=316", "310+311=317")).keys, (std::set<int>{317}));
    in.keys.clear();
    in.axes[10] = 20000;  // 61 percent
    EXPECT_TRUE(out(padxform::kAxisButtonsKey, padremap::addAxisButton("10:310:50:40:h", "10:310:80:60:h")).keys.empty());
    in.axes[10] = 32767;
    const padxform::State kept =
        out(padxform::kAxisButtonsKey, padremap::addAxisButton("10:310:80:60:h", "10:310:80:60:b"));
    EXPECT_EQ(kept.keys, (std::set<int>{310}));
    EXPECT_EQ(kept.axes.at(10), 32767);
}

// gammapad's code space crosses gamepad.rst's top and left buttons only.
TEST(PadTransform, RuleCodes) {
    EXPECT_EQ(padxform::ruleFromStandard(307), 308);
    EXPECT_EQ(padxform::ruleFromStandard(308), 307);
    for (int c : {304, 305, 310, 311, 312, 313, 314, 315, 316, 317, 318, 0x220}) {
        EXPECT_EQ(padxform::ruleFromStandard(c), c);
        EXPECT_EQ(padxform::standardFromRule(padxform::ruleFromStandard(c)), c);
    }
    EXPECT_EQ(padxform::intValue("true", 7), 7);
    EXPECT_EQ(padxform::intValue("0x10", 0), 16);
    EXPECT_EQ(padxform::intValue("", -1), -1);
    EXPECT_EQ(padxform::calAxisKey(3), std::string(padxform::kCalAxisPrefix) + "3");
}
