// padmerge56 review round 5, provisioning: M64Plus FZ's player map with Thimsy's own hotkeys in it
// (R57-JAVA-1), the config lock let go between the multitap passes (PROV-1), and Controller Enable
// told to the Dolphin step (PROV-2). NanoHotkeys.cpp itself, built on the host over the stubs beside
// this file by tests/unit/test_padmerge56_fix_r5_prov.py. THIMSY_HOTKEYS names mods/hotkeys,
// THIMSY_WORK a scratch folder.
#include <gtest/gtest.h>

#include <fcntl.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <cutils/properties.h>

#include "NanoDolphinWii.h"
#include "NanoHotkeys.h"
#include "NanoJson.h"
#include "NanoOwnedFiles.h"
#include "NanoRaConfig.h"

using namespace android;

namespace {

const std::string kPrefix = "/data/data/org.mupen64plusae.v3.fzurita";
const std::string kPrefs = "/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml";
const char kHead[] = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n";
const std::string kD1 = "13295b2d080291d8e751f037f844c0226cd17f35";
// The map the builds before this one wrote: the four slots, no virtual keyboard.
const std::string kRest = "2$63a73400230e9f5a500c46059b938258c80a3140,3$ebaf89b91a42c95a85e2ae083dfe15080a16ed49,"
                          "4$70f9eb3877ee4ad33378289473a93ebe27780933,";
const std::string kOldMap = "1$" + kD1 + "," + kRest;

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}
void spit(const std::string& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary);
    f << text;
}
std::string workFolder(const char* name) {
    const char* work = getenv("THIMSY_WORK");
    std::string tmpl = std::string(work && *work ? work : "/tmp") + "/" + name + "-XXXXXX";
    const char* d = mkdtemp(&tmpl[0]);
    return d ? d : "";
}
void locksIn(const std::string& work) {
    snprintf(nanora::kRaConfigLock, sizeof(nanora::kRaConfigLock), "%s/lock", work.c_str());
    snprintf(nanora::kMultitapLock, sizeof(nanora::kMultitapLock), "%s/table", work.c_str());
}
std::string appFolder() {
    const std::string app = workFolder("m64r5");
    if (app.empty() || mkdir((app + "/shared_prefs").c_str(), 0771) != 0) return "";
    return app;
}
nanohotkeys::ProvisionState state(const std::string& app, bool controllerEnable = true) {
    nanohotkeys::ProvisionState st;
    st.sidecar = app + "/owned";
    st.controllerEnable = controllerEnable;
    return st;
}
// The shipped keyboard descriptor, computed by the Python test from EventHub's formula.
std::string keyboard() {
    const char* d = getenv("THIMSY_VIRTUAL_KEYBOARD");
    return d ? d : "";
}
std::string newMap() { return "1$" + kD1 + ",1$" + keyboard() + "," + kRest; }

// One provisioning run of the shipped profile over the app's preferences: every rule on that file, in the
// file's order, the paths moved to the stand-in folder. Returns how many rules there were.
int run(const std::string& app, const nanohotkeys::ProvisionState& st) {
    const char* dir = getenv("THIMSY_HOTKEYS");
    njson::Value profile;
    if (!dir || !njson::parse(slurp(std::string(dir) + "/mupen64plus-fz.json"), &profile)) return 0;
    int n = 0;
    for (const auto& shipped : profile.find("provision")->arr) {
        if (shipped.getString("file") != kPrefix + kPrefs) continue;
        njson::Value r = shipped;
        if (const njson::Value* req = shipped.find("requires")) {
            njson::Value moved = *req;
            moved.set("file") = njson::Value::makeString(app + req->getString("file").substr(kPrefix.size()));
            r.set("requires") = moved;
        }
        nanohotkeys::provisionFile(app + kPrefs, r, st);
        n++;
    }
    return n;
}
std::string mapIn(const std::string& app) {
    const std::string t = slurp(app + kPrefs), open = "<string name=\"playerMap\">";
    const size_t at = t.find(open);
    if (at == std::string::npos || t.find(open, at + 1) != std::string::npos) return "";   // exactly one
    const size_t from = at + open.size();
    return t.substr(from, t.find('<', from) - from);
}
std::string prefsWith(const std::string& map) {
    return std::string(kHead) + "<map>\n    <string name=\"playerMap\">" + map + "</string>\n</map>\n";
}

}  // namespace

// A new install: the map has Android's virtual keyboard, where Thimsy's F2, F4 and F6 come from, as a
// second device of player 1's; players 2-4 have their slots only.
TEST(M64PlayerMap, ANewMapHasThimsysHotkeys) {
    const std::string app = appFolder();
    ASSERT_FALSE(app.empty());
    ASSERT_EQ(40u, keyboard().size());
    spit(app + kPrefs, std::string(kHead) + "<map>\n</map>\n");
    ASSERT_GE(run(app, state(app)), 2);
    EXPECT_EQ(newMap(), mapIn(app));
    const std::string once = slurp(app + kPrefs);
    run(app, state(app));
    EXPECT_EQ(once, slurp(app + kPrefs));
}

// A device an earlier build provisioned: its map is in the file and in the record, so the onceIfDefault
// rule leaves it. The map gets the keyboard; everything else in the file stays.
TEST(M64PlayerMap, AnEarlierBuildsMapGetsThem) {
    const std::string app = appFolder();
    ASSERT_FALSE(app.empty());
    // The earlier build's own run: this profile's rules with its map, so the record is its record.
    spit(app + kPrefs, std::string(kHead) + "<map>\n</map>\n");
    run(app, state(app));
    std::string text = slurp(app + kPrefs);
    const size_t at = text.find(newMap());
    ASSERT_TRUE(at != std::string::npos);
    text.replace(at, newMap().size(), kOldMap);
    text.replace(text.find("</map>"), 6, "    <string name=\"mine\">kept</string>\n</map>");
    spit(app + kPrefs, text);
    // That build recorded the onceIfDefault rules only (records "xml_prefs|<key>").
    for (auto& s : nanoowned::testOwnedFiles()[app + "/owned"]) {
        std::vector<std::string> keys;
        for (const auto& k : s.second.keys)
            if (k != "playerMap") keys.push_back(k);
        s.second.keys = keys;
        s.second.values.erase("playerMap");
    }
    run(app, state(app));
    EXPECT_EQ(newMap(), mapIn(app));
    EXPECT_NE(std::string::npos, slurp(app + kPrefs).find("<string name=\"mine\">kept</string>"));
    // Once: a user who then takes the keyboard out (the old text again) is not overruled.
    spit(app + kPrefs, prefsWith(kOldMap));
    run(app, state(app));
    EXPECT_EQ(kOldMap, mapIn(app));
}

// A map the user changed in M64Plus FZ is theirs, however little it differs.
TEST(M64PlayerMap, AUsersMapIsKept) {
    for (const std::string& mine :
         {std::string("1$userpad#Mine,"), kOldMap + "1$userpad#Mine,", "1$" + kD1 + ",", "1$" + kD1 + "#11," + kRest}) {
        const std::string app = appFolder();
        ASSERT_FALSE(app.empty());
        spit(app + kPrefs, prefsWith(mine));
        run(app, state(app));
        run(app, state(app));
        EXPECT_EQ(mine, mapIn(app));
    }
}

// Controller Enable off: a player rule writes and records nothing, this one too, so it runs once it is on.
TEST(M64PlayerMap, ControllerEnableOffWaits) {
    const std::string app = appFolder();
    ASSERT_FALSE(app.empty());
    spit(app + kPrefs, prefsWith(kOldMap));
    run(app, state(app, false));
    EXPECT_EQ(prefsWith(kOldMap), slurp(app + kPrefs));
    run(app, state(app));
    EXPECT_EQ(newMap(), mapIn(app));
}

// PROV-1: provision() writes the multitap table in bounded passes and lets the config lock go between
// them, long enough for a waiter that polls (the render thread's disc index) to get it; and no pass runs
// while the waiter has it.
TEST(ProvisionRun, TheLockIsLetGoBetweenMultitapPasses) {
    const std::string work = workFolder("lock");
    ASSERT_FALSE(work.empty());
    locksIn(work);
    const int kPasses = 6;
    std::atomic<int> passes{0};
    std::atomic<bool> unbounded{false};
    nanora::testMultitap() = [&](const nanora::Multitap& m) {
        if (m.maxFiles <= 0) unbounded = true;
        usleep(30000);
        return ++passes < kPasses ? nanora::MultitapRan::kPart : nanora::MultitapRan::kDone;
    };
    std::atomic<bool> got{false}, ranMeanwhile{false};
    std::atomic<int> at{0};
    std::thread waiter([&] {
        while (passes == 0) usleep(1000);   // the batch has begun and holds the lock
        const int fd = open(nanora::kRaConfigLock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (fd < 0) return;
        if (nanora::raLockWithin(fd, 1500)) {
            got = true;
            at = passes.load();
            usleep(150000);
            ranMeanwhile = passes != at;
        }
        close(fd);
    });
    nanohotkeys::provision("");
    waiter.join();
    nanora::testMultitap() = nullptr;
    EXPECT_TRUE(got.load());
    EXPECT_LT(at.load(), kPasses);   // before the end of the batch, not after it
    EXPECT_FALSE(ranMeanwhile.load());
    EXPECT_FALSE(unbounded.load());
    EXPECT_EQ(kPasses, passes.load());   // and the batch still ends
}

// The same with two runs at once (the Quick Menu opened, or a setting changed, during the batch): the
// second does its own steps in a gap and ends, one run writes the whole table, and a waiter that polls
// still gets the lock in time and well before the end. Two runs in their passes would hand the lock to
// each other in every gap.
TEST(ProvisionRun, AWaiterGetsTheLockWithTwoRunsAtOnce) {
    const std::string work = workFolder("lock");
    ASSERT_FALSE(work.empty());
    locksIn(work);
    const int kPasses = 20;
    std::atomic<int> begun{0}, passes{0}, dolphin{0};
    nanora::testMultitap() = [&](const nanora::Multitap&) {
        ++begun;
        usleep(100000);   // longer than the gap: with two runs in their passes one always has the lock
        return ++passes < kPasses ? nanora::MultitapRan::kPart : nanora::MultitapRan::kDone;
    };
    dolwii::testDolphinRun() = [&](const dolwii::Places&) { ++dolphin; };   // a step of every run
    std::thread first([] { nanohotkeys::provision(""); });
    while (begun == 0) usleep(1000);   // it holds the lock, in its first pass
    std::atomic<int> secondEnded{-1};
    std::thread second([&] {
        nanohotkeys::provision("");
        secondEnded = passes.load();
    });
    usleep(20000);   // the second run is in line for the lock now, before the first gap
    const int fd = open(nanora::kRaConfigLock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    ASSERT_GE(fd, 0);
    const bool got = nanora::raLockWithin(fd, 1500);   // the render thread's bound (NanoMenu::kDiscLockWaitMs)
    const int at = passes;
    usleep(150000);
    const int after = passes;
    close(fd);
    second.join();
    first.join();
    nanora::testMultitap() = nullptr;
    dolwii::testDolphinRun() = nullptr;
    EXPECT_TRUE(got);
    EXPECT_LT(at, kPasses);
    EXPECT_TRUE(!got || at == after);        // nobody wrote while the waiter had it
    EXPECT_EQ(2, dolphin.load());            // the second run did its own steps
    EXPECT_LT(secondEnded.load(), kPasses);  // and did not stay for the table
    EXPECT_EQ(kPasses, passes.load());       // which the first run finished, alone
}

// Runs that keep coming during the batch do not pile up: the one that writes the table, one that runs and
// one that waits.
TEST(ProvisionRun, RunsDoNotPileUpDuringTheBatch) {
    const std::string work = workFolder("lock");
    ASSERT_FALSE(work.empty());
    locksIn(work);
    const int kPasses = 12;
    std::atomic<int> begun{0}, passes{0}, inside{0};
    nanora::testMultitap() = [&](const nanora::Multitap&) {
        ++begun;
        usleep(50000);
        return ++passes < kPasses ? nanora::MultitapRan::kPart : nanora::MultitapRan::kDone;
    };
    auto one = [&] {
        ++inside;
        nanohotkeys::provision("");
        --inside;
    };
    std::vector<std::thread> runs;
    runs.emplace_back(one);
    while (begun == 0) usleep(1000);
    int most = 0;
    for (int i = 0; i < 20; i++) {
        runs.emplace_back(one);
        usleep(40000);   // one that finds another waiting has returned by now
        most = std::max(most, inside.load());
    }
    for (auto& t : runs) t.join();
    nanora::testMultitap() = nullptr;
    EXPECT_GE(most, 2);
    EXPECT_LT(most, 4);
}

// A pass that fails ends the run (it is tried again at the next one), and both locks are let go.
TEST(ProvisionRun, AFailedPassEndsTheRun) {
    const std::string work = workFolder("lock");
    ASSERT_FALSE(work.empty());
    locksIn(work);
    int passes = 0;
    nanora::testMultitap() = [&](const nanora::Multitap&) {
        return ++passes < 2 ? nanora::MultitapRan::kPart : nanora::MultitapRan::kFailed;
    };
    nanohotkeys::provision("");
    nanora::testMultitap() = nullptr;
    EXPECT_EQ(2, passes);
    for (const char* path : {nanora::kRaConfigLock, nanora::kMultitapLock}) {
        const int fd = open(path, O_RDWR | O_CLOEXEC);
        ASSERT_GE(fd, 0);
        EXPECT_EQ(0, flock(fd, LOCK_EX | LOCK_NB));
        close(fd);
    }
}

// Linux (Host::androidSteps false; OA-86): the table is written with RetroArch's Linux folders once its
// settings folder is there, and Android's Controller Enable key does not keep the players' rules back.
TEST(ProvisionRun, LinuxWritesTheMultitapTableInItsOwnFolders) {
    const std::string work = workFolder("lock");
    ASSERT_FALSE(work.empty());
    locksIn(work);
    int passes = 0;
    std::string dir, cfg, opened;
    nanora::testMultitap() = [&](const nanora::Multitap& m) {
        passes++;
        dir = m.defaultCfgDir;
        cfg = m.raConfig;
        opened = m.raw ? m.raw("~/.config") : "";
        return nanora::MultitapRan::kDone;
    };
    nanohotkeys::Host h = nanohotkeys::nanoHost();
    h.androidSteps = false;
    h.profileDirs.clear();
    bool ready = false;
    h.files = [&] {
        nanohotkeys::RaFiles f;
        f.ready = ready;
        f.defaultCfg = f.launchCfg = work + "/retroarch.cfg";
        f.defaultCfgDir = work + "/config";
        f.raw = [work](const std::string& p) { return p.compare(0, 2, "~/") == 0 ? work + p.substr(1) : p; };
        return f;
    };
    nanohotkeys::provisionWith(h, "");
    EXPECT_EQ(0, passes);   // no RetroArch in this image yet
    ready = true;
    nanohotkeys::provisionWith(h, "");
    nanora::testMultitap() = nullptr;
    EXPECT_EQ(1, passes);
    EXPECT_EQ(work + "/config", dir);
    EXPECT_EQ(work + "/retroarch.cfg", cfg);
    EXPECT_EQ(work + "/.config", opened);
    struct stat st;
    EXPECT_EQ(0, stat(dir.c_str(), &st));   // made: the remaps folder goes in it
}

// PROV-2: both ways to the Dolphin step (a provisioning run, a launch) say whether Controller Enable is
// on; unset is on. What the step does with it is NanoDolphinWii_test.cpp's.
TEST(ProvisionRun, TheDolphinStepKnowsControllerEnable) {
    const std::string work = workFolder("lock");
    ASSERT_FALSE(work.empty());
    locksIn(work);
    std::vector<int> seen;
    dolwii::testDolphinRun() = [&](const dolwii::Places& p) {
        EXPECT_EQ("Thimsy Player 1", p.padName);
        EXPECT_EQ("Xbox Wireless Controller", p.oldPadName);
        seen.push_back(p.controllerEnable);
    };
    for (const char* stored : {"0", "1", ""}) {
        seen.clear();
        property_set("persist.gammaos.gamepad.enable", stored);
        nanohotkeys::provision("");
        nanohotkeys::dolphinWiiBeforeLaunch("", "wii");
        const int want = std::string(stored) != "0";
        EXPECT_TRUE(seen == (std::vector<int>{want, want})) << "stored '" << stored << "'";
    }
    testProperties().erase("persist.gammaos.gamepad.enable");
    dolwii::testDolphinRun() = nullptr;
}
