// NanoTriggerGate.h: when a trigger's pull is a press, and what a trigger does during a hotkey chord, on the
// cases thimsy-padd's trigger_gate_test runs too (test/fixtures/triggergate/cases.json).
#include <gtest/gtest.h>

#include <fstream>
#include <sstream>
#include <string>

#include "NanoJson.h"
#include "NanoTriggerGate.h"
#include "nano_test_util.h"

using namespace android;
using nanotrig::ChordGate;

namespace {

std::string edgeText(const ChordGate::Edges& e) {
    std::string out;
    for (int t = 0; t < 2; ++t)
        if (e.side[t] != 0) out += std::string(t == 0 ? "L" : "R") + (e.side[t] > 0 ? "+ " : "- ");
    return out;
}

}  // namespace

TEST(NanoTriggerGate, ThePointsAreHalfAndThreeEighthsOfTheTravel) {
    EXPECT_EQ(nanotrig::pressPoint(0, 255), 128);
    EXPECT_EQ(nanotrig::releasePoint(0, 255), 96);
    EXPECT_EQ(nanotrig::pressPoint(0, 32767), 16384);
    EXPECT_EQ(nanotrig::releasePoint(0, 32767), 12288);
    EXPECT_TRUE(nanotrig::pressed(false, 128, 128, 96));
    EXPECT_FALSE(nanotrig::pressed(false, 127, 128, 96));
    EXPECT_TRUE(nanotrig::pressed(true, 96, 128, 96));
    EXPECT_FALSE(nanotrig::pressed(true, 95, 128, 96));
}

TEST(NanoTriggerGate, TheSharedCases) {
    std::ifstream f(nanotest::fixture("triggergate/cases.json"), std::ios::binary);
    std::ostringstream text;
    text << f.rdbuf();
    njson::Value doc;
    ASSERT_TRUE(njson::parse(text.str(), &doc));
    const njson::Value* cases = doc.find("cases");
    ASSERT_TRUE(cases && cases->isArray());
    ASSERT_GE(cases->arr.size(), 13u);
    for (const njson::Value& c : cases->arr) {
        SCOPED_TRACE(c.getString("name"));
        ChordGate g;
        ChordGate::SideConfig cfg[2];
        const njson::Value* sides = c.find("sides");
        ASSERT_TRUE(sides && sides->arr.size() == 2);
        for (int t = 0; t < 2; ++t) {
            cfg[t].present = sides->arr[t].getBool("present");
            cfg[t].keySent = sides->arr[t].getBool("key");
        }
        g.configure(cfg[0], cfg[1]);
        int n = 0;
        for (const njson::Value& s : c.find("steps")->arr) {
            SCOPED_TRACE("step " + std::to_string(++n));
            const std::string what = s.getString("do");
            const int t = s.getInt("side");
            ChordGate::Edges e;
            if (what == "axis") e = g.onAxis(t, s.getInt("value"));
            else if (what == "chord") g.setChord(s.getBool("on"));
            else if (what == "claim") g.claim(t);
            else if (what == "adopt") g.adopt(t, s.getInt("value"));
            else if (what == "release") e = g.releaseKeys();
            else FAIL() << what;
            std::string want;
            if (const njson::Value* edges = s.find("edges"))
                for (const njson::Value& x : edges->arr) want += x.str + " ";
            EXPECT_EQ(edgeText(e), want);
            if (s.find("out")) {
                EXPECT_EQ(g.output(t), s.getInt("out"));
            }
            if (const njson::Value* game = s.find("game")) {
                ASSERT_EQ(game->arr.size(), 2u);
                EXPECT_EQ(g.output(0), (int)game->arr[0].num);
                EXPECT_EQ(g.output(1), (int)game->arr[1].num);
            }
        }
    }
}
