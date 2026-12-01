// Merge Controllers and player numbers (NanoPadMerge.h) on the cases thimsy-padd's Router is held to
// as well (test/fixtures/players/cases.json), and the monitor test (NanoMonitor.h) the docked state
// starts from. Plain C++ and NanoJson: also built and run on the host.

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "NanoJson.h"
#include "NanoMonitor.h"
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

void writeText(const std::string& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << text;
}

std::string fmtWant(const njson::Value& want) {
    std::string out;
    for (const auto& w : want.arr) {
        out += w.arr[0].str + " " + std::to_string((int)w.arr[1].num) + " " + std::to_string((int)w.arr[2].num) + "; ";
    }
    return out;
}

}  // namespace

TEST(PadMerge, SharedPlayerCases) {
    const njson::Value doc = cases();
    const njson::Value* list = doc.find("cases");
    ASSERT_TRUE(list && list->isArray() && !list->arr.empty());
    int steps = 0;
    for (const auto& c : list->arr) {
        const std::string name = c.getString("name");
        PlayerPlan plan;
        int n = 0;
        for (const auto& st : c.find("steps")->arr) {
            const std::string what = st.getString("do");
            std::vector<PlayerPlan::Change> got;
            if (what == "arrive") got = plan.arrive((int)st.getInt("id"));
            else if (what == "leave") got = plan.leave((int)st.getInt("id"));
            else if (what == "merge") got = plan.setMerge(st.getBool("on"));
            else ADD_FAILURE() << name << ": unknown step " << what;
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
    EXPECT_GE(steps, 40);
}

TEST(PadMerge, Docked) {
    const njson::Value doc = cases();
    const njson::Value* list = doc.find("docked");
    ASSERT_TRUE(list && list->isArray() && !list->arr.empty());
    for (const auto& c : list->arr) {
        EXPECT_EQ(padmerge::docked(c.getBool("monitor"), c.getString("mode")), c.getBool("want"))
                << c.getBool("monitor") << " " << c.getString("mode");
    }
}

TEST(PadMerge, MergeOnReadsTheStateKey) {
    const njson::Value doc = cases();
    const njson::Value* list = doc.find("merge_on");
    ASSERT_TRUE(list && list->isArray() && !list->arr.empty());
    for (const auto& c : list->arr) {
        std::map<std::string, std::string> store;
        store[padmerge::kMergeDockedKey] = c.getString("docked_value");
        store[padmerge::kMergeHandheldKey] = c.getString("handheld_value");
        // The retired persist.gammaos.gamepad.merge, made from the docked key so that no literal names
        // it any more (tools/nano-tree/props.txt): never read.
        const std::string dockedKey = padmerge::kMergeDockedKey;
        store[dockedKey.substr(0, dockedKey.size() - std::string(".docked").size())] = c.getString("old_value");
        std::vector<std::string> read;
        auto get = [&](const std::string& k) {
            read.push_back(k);
            return store[k];
        };
        const bool docked = c.getBool("docked");
        EXPECT_EQ(padmerge::mergeOn(docked, get), c.getBool("want"));
        EXPECT_EQ(std::string(padmerge::mergeKeyFor(docked)), c.getString("key"));
        EXPECT_EQ(read, std::vector<std::string>{c.getString("key")});
    }
    EXPECT_STREQ(padmerge::mergeDefaultText(true), "1");
    EXPECT_STREQ(padmerge::mergeDefaultText(false), "0");
}

TEST(PadMerge, BoolValue) {
    for (const char* on : {"1", "true", "on", "yes", "y"}) EXPECT_TRUE(padmerge::boolValue(on, false)) << on;
    for (const char* off : {"0", "false", "off", "no", "n"}) EXPECT_FALSE(padmerge::boolValue(off, true)) << off;
    EXPECT_TRUE(padmerge::boolValue("", true));
    EXPECT_FALSE(padmerge::boolValue("maybe", false));
}

TEST(Monitor, Connectors) {
    EXPECT_TRUE(nanomonitor::isMonitorConnector("card0-HDMI-A-1"));
    EXPECT_TRUE(nanomonitor::isMonitorConnector("card1-DP-1"));
    EXPECT_FALSE(nanomonitor::isMonitorConnector("card0-DSI-1"));
    EXPECT_FALSE(nanomonitor::isMonitorConnector("card0-eDP-1"));
    EXPECT_FALSE(nanomonitor::isMonitorConnector("card0"));
    EXPECT_FALSE(nanomonitor::isMonitorConnector("renderD128"));
    EXPECT_TRUE(nanomonitor::connectorConnected("connected\n"));
    EXPECT_TRUE(nanomonitor::connectorConnected("connected"));
    EXPECT_FALSE(nanomonitor::connectorConnected("disconnected\n"));
    EXPECT_FALSE(nanomonitor::connectorConnected("unknown\n"));
    EXPECT_FALSE(nanomonitor::connectorConnected(""));
}

TEST(Monitor, ReadsTheDrmDirectory) {
    nanotest::TempDir t("padmerge");
    ASSERT_FALSE(t.path().empty());
    const std::string drm = t / "drm";
    EXPECT_FALSE(nanomonitor::monitorConnectedIn(drm));   // no directory
    ASSERT_EQ(mkdir(drm.c_str(), 0755), 0);
    for (const char* c : {"card0", "card0-DSI-1", "card0-HDMI-A-1"}) ASSERT_EQ(mkdir((drm + "/" + c).c_str(), 0755), 0);
    writeText(drm + "/card0-DSI-1/status", "connected\n");
    writeText(drm + "/card0-HDMI-A-1/status", "disconnected\n");
    EXPECT_FALSE(nanomonitor::monitorConnectedIn(drm));   // the panel is no monitor
    writeText(drm + "/card0-HDMI-A-1/status", "connected\n");
    EXPECT_TRUE(nanomonitor::monitorConnectedIn(drm));
}
