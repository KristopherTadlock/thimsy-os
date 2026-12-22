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
    snprintf(nanora::kRaConfigLock, sizeof(nanora::kRaConfigLock), "%s/lock", work.c_str());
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

// A pass that fails ends the run (it is tried again at the next one), and the lock is let go.
TEST(ProvisionRun, AFailedPassEndsTheRun) {
    const std::string work = workFolder("lock");
    ASSERT_FALSE(work.empty());
    snprintf(nanora::kRaConfigLock, sizeof(nanora::kRaConfigLock), "%s/lock", work.c_str());
    int passes = 0;
    nanora::testMultitap() = [&](const nanora::Multitap&) {
        return ++passes < 2 ? nanora::MultitapRan::kPart : nanora::MultitapRan::kFailed;
    };
    nanohotkeys::provision("");
    nanora::testMultitap() = nullptr;
    EXPECT_EQ(2, passes);
    const int fd = open(nanora::kRaConfigLock, O_RDWR | O_CLOEXEC);
    ASSERT_GE(fd, 0);
    EXPECT_EQ(0, flock(fd, LOCK_EX | LOCK_NB));
    close(fd);
}

// PROV-2: both ways to the Dolphin step (a provisioning run, a launch) say whether Controller Enable is
// on; unset is on. What the step does with it is NanoDolphinWii_test.cpp's.
TEST(ProvisionRun, TheDolphinStepKnowsControllerEnable) {
    const std::string work = workFolder("lock");
    ASSERT_FALSE(work.empty());
    snprintf(nanora::kRaConfigLock, sizeof(nanora::kRaConfigLock), "%s/lock", work.c_str());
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
