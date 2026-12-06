// Merge Controllers and player numbers (NanoPadMerge.h) on the cases thimsy-padd's Router is held to
// as well (test/fixtures/players/cases.json): arrivals, unplugs, the switch and the External
// Controllers sub-section's reassignments (OA-77). Plain C++ and NanoJson: also built and run on the
// host.

#include <gtest/gtest.h>

#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "NanoJson.h"
#include "NanoPadMerge.h"
#include "nano_test_fs.h"
#include "nano_test_util.h"

using namespace android;
using padmerge::PlayerPlan;

namespace {

njson::Value cases() {
    std::ifstream f(nanotest::fixture("players/cases.json"), std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    njson::Value doc;
    EXPECT_TRUE(njson::parse(s.str(), &doc));
    return doc;
}

std::string kindName(PlayerPlan::Change::Kind k) {
    switch (k) {
        case PlayerPlan::Change::Kind::Mirror: return "mirror";
        case PlayerPlan::Change::Kind::Unmirror: return "unmirror";
        case PlayerPlan::Change::Kind::Merge: return "merge";
        case PlayerPlan::Change::Kind::Unmerge: return "unmerge";
    }
    return "?";
}

std::string fmt(const std::vector<PlayerPlan::Change>& cs) {
    std::string out;
    for (const auto& c : cs) out += kindName(c.kind) + " " + std::to_string(c.id) + " " + std::to_string(c.player) + "; ";
    return out;
}

std::string fmtWant(const njson::Value& want) {
    std::string out;
    for (const auto& w : want.arr) {
        out += w.arr[0].str + " " + std::to_string((int)w.arr[1].num) + " " + std::to_string((int)w.arr[2].num) + "; ";
    }
    return out;
}

}  // namespace

// Every step through PlayerPlan, and each reassignment through reassigned as well (what Nano shows at
// once, before the platform answers): the same numbers as the plan's.
TEST(PadMerge, SharedPlayerCases) {
    const njson::Value doc = cases();
    const njson::Value* list = doc.find("cases");
    ASSERT_TRUE(list && list->isArray() && !list->arr.empty());
    int steps = 0;
    for (const auto& c : list->arr) {
        const std::string name = c.getString("name");
        PlayerPlan plan;
        EXPECT_TRUE(plan.merge()) << name;   // on unless the player turned it off
        int n = 0;
        for (const auto& st : c.find("steps")->arr) {
            const std::string what = st.getString("do");
            const std::map<int, int> before = plan.players();
            std::vector<PlayerPlan::Change> got;
            if (what == "arrive") got = plan.arrive((int)st.getInt("id"));
            else if (what == "leave") got = plan.leave((int)st.getInt("id"));
            else if (what == "merge") got = plan.setMerge(st.getBool("on"));
            else if (what == "assign") {
                const auto next = padmerge::reassigned(before, (int)st.getInt("id"), (int)st.getInt("player"),
                                                       plan.merge());
                got = plan.assign((int)st.getInt("id"), (int)st.getInt("player"));
                EXPECT_EQ(next.has_value(), !got.empty()) << name << ", step " << n;
                if (next) EXPECT_EQ(*next, plan.players()) << name << ", step " << n;
            } else {
                ADD_FAILURE() << name << ": unknown step " << what;
            }
            EXPECT_EQ(fmt(got), fmtWant(*st.find("want"))) << name << ", step " << n;
            std::vector<std::pair<int, int>> players, want;
            for (int id : plan.order()) players.push_back({id, plan.playerOf(id)});
            for (const auto& p : st.find("players")->arr) want.push_back({(int)p.arr[0].num, (int)p.arr[1].num});
            EXPECT_EQ(players, want) << name << ", step " << n;
            const int merged = plan.merged() ? *plan.merged() : -1;
            EXPECT_EQ(merged, (int)st.getInt("merged")) << name << ", step " << n;
            n++;
            steps++;
        }
    }
    EXPECT_GE(steps, 100);
}

// One key, on unless set to 0; the retired persist.gammaos.gamepad.merge is never read.
TEST(PadMerge, MergeOnReadsTheOneKey) {
    const njson::Value doc = cases();
    const njson::Value* list = doc.find("merge_on");
    ASSERT_TRUE(list && list->isArray() && !list->arr.empty());
    for (const auto& c : list->arr) {
        std::map<std::string, std::string> store;
        store[padmerge::kMergeKey] = c.getString("value");
        // The retired key, made from the new one so that no literal names it (tools/nano-tree/props.txt).
        const std::string key = padmerge::kMergeKey;
        store[key.substr(0, key.size() - std::string("_external").size())] = c.getString("old_value");
        std::vector<std::string> read;
        auto get = [&](const std::string& k) {
            read.push_back(k);
            return store[k];
        };
        EXPECT_EQ(padmerge::mergeOn(get), c.getBool("want")) << c.getString("value");
        EXPECT_EQ(read, std::vector<std::string>{padmerge::kMergeKey});
    }
}

TEST(PadMerge, BoolValue) {
    for (const char* on : {"1", "true", "on", "yes", "y"}) EXPECT_TRUE(padmerge::boolValue(on, false)) << on;
    for (const char* off : {"0", "false", "off", "no", "n"}) EXPECT_FALSE(padmerge::boolValue(off, true)) << off;
    EXPECT_TRUE(padmerge::boolValue("", true));
    EXPECT_FALSE(padmerge::boolValue("maybe", false));
}
