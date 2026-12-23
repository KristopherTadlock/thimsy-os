// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The trigger gate (core/TriggerGate.h, docs/linux/design/parity-10-padd-triggers.md): one
// test per rule, named after gammapad's own cases for the same rules on Android, and the shared cases.
#include "core/TriggerGate.h"

#include <linux/input.h>

#include <stdlib.h>

#include <string>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "padd_test_util.h"
#include "thimsy/atomic_file.h"
#include "thimsy/json.h"

using namespace padd;

namespace {

constexpr int kLeft = 0;
constexpr int kRight = 1;

// An xpad pad: both triggers axes only, no keys.
TriggerGate xpad() {
    TriggerGate g;
    g.configure({true, false, BTN_TL2}, {true, false, BTN_TR2});
    return g;
}

int axis(TriggerGate& g, int t, int v, std::vector<KeyEdge>* edges = nullptr) {
    return g.onAxis(t, v, edges);
}

void chord(TriggerGate& g, bool on) {
    std::vector<std::pair<int, int>> outputs;
    g.setChord(on, &outputs);
}

// nano/test/fixtures (THIMSY_NANO_FIXTURES, set by the Makefile and CTest).
std::string fixturesDir() {
    const char* d = getenv("THIMSY_NANO_FIXTURES");
    return d && *d ? d : padd_test::tracesDir() + "/../../../../../nano/test/fixtures";
}

}  // namespace

// The cases Nano's NanoTriggerGate_test runs on the shared header (nano/test/fixtures/triggergate).
TEST(TriggerGate, TheSharedCases) {
    using thimsy::json::Value;
    std::string text, err;
    ASSERT_TRUE(thimsy::readFile(fixturesDir() + "/triggergate/cases.json", &text)) << fixturesDir();
    Value doc;
    ASSERT_TRUE(thimsy::json::parse(text, &doc, &err)) << err;
    int run = 0;
    for (const Value& c : doc["cases"].elements()) {
        SCOPED_TRACE(c["name"].asString());
        const std::vector<Value>& sides = c["sides"].elements();
        ASSERT_EQ(sides.size(), 2u);
        TriggerGate g;
        g.configure({sides[0]["present"].asBool(), sides[0]["key"].asBool(), BTN_TL2},
                    {sides[1]["present"].asBool(), sides[1]["key"].asBool(), BTN_TR2});
        int n = 0;
        for (const Value& s : c["steps"].elements()) {
            SCOPED_TRACE("step " + std::to_string(++n));
            const std::string what = s["do"].asString();
            const int t = static_cast<int>(s["side"].asInt());
            std::vector<KeyEdge> edges;
            if (what == "axis") g.onAxis(t, static_cast<int>(s["value"].asInt()), &edges);
            else if (what == "chord") g.setChord(s["on"].asBool(), nullptr);
            else if (what == "claim") g.claim(t);
            else if (what == "adopt") g.adopt(t, static_cast<int>(s["value"].asInt()));
            else if (what == "release") g.releaseKeys(&edges);
            else FAIL() << what;
            std::string got, want;
            for (const KeyEdge& e : edges)
                got += std::string(e.code == BTN_TL2 ? "L" : "R") + (e.down ? "+ " : "- ");
            for (const Value& e : s["edges"].elements()) want += e.asString() + " ";
            EXPECT_EQ(got, want);
            if (s.find("out")) {
                EXPECT_EQ(g.output(t), s["out"].asInt());
            }
            const std::vector<Value>& game = s["game"].elements();
            if (!game.empty()) {
                ASSERT_EQ(game.size(), 2u);
                EXPECT_EQ(g.output(0), game[0].asInt());
                EXPECT_EQ(g.output(1), game[1].asInt());
            }
        }
        ++run;
    }
    EXPECT_GE(run, 13);
}

TEST(TriggerGate, TheThresholdsAreHalfAndThreeEighths) {
    EXPECT_EQ(kTriggerPress, 256 / 2);
    EXPECT_EQ(kTriggerRelease, 256 * 3 / 8);
}

TEST(TriggerGate, OnePressAndOneReleasePerPull) {
    TriggerGate g = xpad();
    std::vector<KeyEdge> edges;
    EXPECT_EQ(axis(g, kRight, 127, &edges), 127);
    EXPECT_TRUE(edges.empty());
    EXPECT_EQ(axis(g, kRight, 128, &edges), 128);
    EXPECT_EQ(edges, (std::vector<KeyEdge>{{BTN_TR2, true}}));
    edges.clear();
    EXPECT_EQ(axis(g, kRight, 255, &edges), 255);
    EXPECT_EQ(axis(g, kRight, 96, &edges), 96);  // still held: release is below 96
    EXPECT_TRUE(edges.empty());
    EXPECT_EQ(axis(g, kRight, 95, &edges), 95);
    EXPECT_EQ(edges, (std::vector<KeyEdge>{{BTN_TR2, false}}));
    edges.clear();
    // A second pull is a second press.
    axis(g, kRight, 200, &edges);
    EXPECT_EQ(edges, (std::vector<KeyEdge>{{BTN_TR2, true}}));
}

TEST(TriggerGate, NoPolicyKeyForASideThatHasItsKey) {
    TriggerGate g;
    g.configure({true, true, BTN_TL2}, {true, false, BTN_TR2});  // a DualSense's left, say
    std::vector<KeyEdge> edges;
    EXPECT_EQ(axis(g, kLeft, 255, &edges), 255);
    EXPECT_TRUE(edges.empty());
    EXPECT_FALSE(g.syntheticDown(kLeft));
    axis(g, kRight, 255, &edges);
    EXPECT_EQ(edges, (std::vector<KeyEdge>{{BTN_TR2, true}}));
}

TEST(TriggerGate, APullDuringTheChordIsHeldBackUntilLetGo) {
    TriggerGate g = xpad();
    chord(g, true);
    std::vector<KeyEdge> edges;
    bool drop = false;
    EXPECT_EQ(g.onAxis(kRight, 255, &edges, &drop), 0);
    EXPECT_TRUE(drop);
    EXPECT_EQ(edges, (std::vector<KeyEdge>{{BTN_TR2, true}}));  // the hotkey still fires
    chord(g, false);
    EXPECT_EQ(g.output(kRight), 0);  // still pulled: the tail is held back too
    EXPECT_EQ(axis(g, kRight, 100), 0);
    EXPECT_EQ(axis(g, kRight, 95), 95);  // let go: the game's again
    EXPECT_EQ(axis(g, kRight, 200), 200);
}

TEST(TriggerGate, LetGoDuringTheChordPassesAfterIt) {
    TriggerGate g = xpad();
    chord(g, true);
    EXPECT_EQ(axis(g, kLeft, 255), 0);
    EXPECT_EQ(axis(g, kLeft, 50), 0);  // the chord has it while the chord lasts
    std::vector<std::pair<int, int>> outputs;
    g.setChord(false, &outputs);
    EXPECT_EQ(outputs, (std::vector<std::pair<int, int>>{{kLeft, 50}}));
    EXPECT_EQ(g.output(kLeft), 50);
}

TEST(TriggerGate, ATriggerHeldBeforeTheChordStaysTheGames) {
    TriggerGate g = xpad();
    EXPECT_EQ(axis(g, kRight, 200), 200);
    std::vector<std::pair<int, int>> outputs;
    g.setChord(true, &outputs);
    EXPECT_TRUE(outputs.empty());  // nothing changes for the game
    EXPECT_EQ(axis(g, kRight, 255), 255);
    EXPECT_EQ(axis(g, kRight, 100), 100);  // eased off, still held by the threshold
    chord(g, false);
    EXPECT_EQ(g.output(kRight), 100);
}

// Not one of gammapad's cases: there the chord is on before an axis that came in the function
// button's own report. padd turns the chord on after that report, so a trigger the hotkey layer
// kept is claimed for the chord: held back through it and its tail, as a pull during it.
TEST(TriggerGate, AClaimedTriggerIsTheChordsNotHeldFromBefore) {
    TriggerGate g;
    g.configure({true, true, BTN_TL2}, {true, true, BTN_TR2});  // keys and axes both
    EXPECT_EQ(axis(g, kRight, 200), 200);
    g.claim(kRight);  // no chord: nothing
    EXPECT_EQ(g.output(kRight), 200);
    chord(g, true);
    EXPECT_EQ(g.output(kRight), 200);  // held from before, by the gate alone
    g.claim(kRight);
    EXPECT_TRUE(g.blocked(kRight));
    EXPECT_EQ(axis(g, kRight, 150), 0);  // its key let go, the axis still past three eighths
    chord(g, false);
    EXPECT_EQ(g.output(kRight), 0);      // the tail held back
    EXPECT_EQ(axis(g, kRight, 95), 95);
    // A side at rest is not let through, so a claim changes nothing there.
    chord(g, true);
    g.claim(kLeft);
    EXPECT_TRUE(g.blocked(kLeft));
    chord(g, false);
    EXPECT_FALSE(g.blocked(kLeft));
}

TEST(TriggerGate, AHeldTriggerLetGoDuringTheChordIsTheChordsThen) {
    TriggerGate g = xpad();
    axis(g, kRight, 200);
    chord(g, true);
    EXPECT_EQ(axis(g, kRight, 200), 200);
    EXPECT_EQ(axis(g, kRight, 0), 0);     // let go during the chord
    EXPECT_EQ(axis(g, kRight, 200), 0);   // pulled again: the chord's now
    chord(g, false);
    EXPECT_EQ(g.output(kRight), 0);       // and its tail held back
    EXPECT_EQ(axis(g, kRight, 0), 0);
    EXPECT_EQ(axis(g, kRight, 200), 200);
}

TEST(TriggerGate, APartPulledTriggerIsNotHeldThroughTheChord) {
    TriggerGate g = xpad();
    EXPECT_EQ(axis(g, kRight, 76), 76);  // resting at about 30%, short of the press point
    std::vector<std::pair<int, int>> outputs;
    g.setChord(true, &outputs);
    EXPECT_EQ(outputs, (std::vector<std::pair<int, int>>{{kRight, 0}}));
    EXPECT_EQ(axis(g, kRight, 76), 0);
    outputs.clear();
    g.setChord(false, &outputs);
    EXPECT_EQ(outputs, (std::vector<std::pair<int, int>>{{kRight, 76}}));
}

TEST(TriggerGate, HeldIsByTheThresholdWithoutPolicyKeysToo) {
    // A side with its own key: held is still the threshold, for the pass-through.
    TriggerGate g;
    g.configure({true, true, BTN_TL2}, {true, true, BTN_TR2});
    axis(g, kLeft, 200);
    axis(g, kRight, 76);
    chord(g, true);
    EXPECT_EQ(g.output(kLeft), 200);  // held before: the game's
    EXPECT_EQ(g.output(kRight), 0);   // part-pulled: the chord's
    EXPECT_EQ(axis(g, kLeft, 0), 0);
    EXPECT_EQ(axis(g, kLeft, 200), 0);  // let go and pulled again in the chord
}

TEST(TriggerGate, ATriggerHeldBackFromAChordStaysHeldBackAtTheNext) {
    TriggerGate g = xpad();
    chord(g, true);
    EXPECT_EQ(axis(g, kRight, 255), 0);
    chord(g, false);
    EXPECT_EQ(g.output(kRight), 0);  // the tail, still pulled
    chord(g, true);                  // another chord before it was let go
    EXPECT_EQ(g.output(kRight), 0);  // not the game's at this one either
    EXPECT_EQ(axis(g, kRight, 255), 0);
    EXPECT_EQ(axis(g, kRight, 0), 0);
    chord(g, false);
    EXPECT_EQ(axis(g, kRight, 200), 200);
}

TEST(TriggerGate, ReleaseKeysLetsGoAndStaysQuietUntilAPull) {
    TriggerGate g = xpad();
    std::vector<KeyEdge> edges;
    axis(g, kLeft, 255, &edges);
    axis(g, kRight, 255, &edges);
    edges.clear();
    g.releaseKeys(&edges);
    EXPECT_EQ(edges, (std::vector<KeyEdge>{{BTN_TL2, false}, {BTN_TR2, false}}));
    edges.clear();
    axis(g, kLeft, 255, &edges);  // the pad is gone: no press again from the same pull
    EXPECT_TRUE(edges.empty());
    axis(g, kLeft, 0, &edges);
    axis(g, kLeft, 255, &edges);
    EXPECT_EQ(edges, (std::vector<KeyEdge>{{BTN_TL2, true}}));
}

TEST(TriggerGate, AnAdoptedTriggerCountsAsHeldFromBefore) {
    TriggerGate g = xpad();
    chord(g, true);
    g.adopt(kRight, 200);  // the mirror took the pad with R2 held, a chord already on
    EXPECT_EQ(g.output(kRight), 200);
    EXPECT_FALSE(g.syntheticDown(kRight));  // unseen by the hook
    std::vector<KeyEdge> edges;
    EXPECT_EQ(axis(g, kRight, 0, &edges), 0);
    EXPECT_TRUE(edges.empty());
    EXPECT_EQ(axis(g, kRight, 200, &edges), 0);  // pulled afresh in the chord: its, and seen
    EXPECT_EQ(edges, (std::vector<KeyEdge>{{BTN_TR2, true}}));
}

TEST(TriggerGate, ATriggerTheDeviceLacksIsLeftAlone) {
    TriggerGate g;
    g.configure({false, false, BTN_TL2}, {true, false, BTN_TR2});
    chord(g, true);
    bool drop = true;
    EXPECT_EQ(g.onAxis(kLeft, 200, nullptr, &drop), 200);
    EXPECT_FALSE(drop);
    EXPECT_FALSE(g.blocked(kLeft));
}
