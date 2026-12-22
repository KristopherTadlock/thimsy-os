// padmerge56 review round 6, provisioning: an emulator's settings file from before the player slots put back
// by the microSD settings sync gets its players again (R2C-1), and the two launch steps get the config lock
// while the multitap table is being written (R2C-2). NanoHotkeys.cpp itself, built on the host over the stubs
// beside this file by tests/unit/test_padmerge56_fix_r6_repo.py, which also takes the sync's own write (its
// "to the app" step in NanoSdMove.cpp) out of the patch as r6_to_app.inc. THIMSY_HOTKEYS names mods/hotkeys,
// THIMSY_WORK a scratch folder, THIMSY_SLOTS the 16 slots' descriptors.
#include <gtest/gtest.h>

#include <fcntl.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <cutils/properties.h>

#include "NanoArcadeRemap.h"
#include "NanoDolphinWii.h"
#include "NanoHotkeys.h"
#include "NanoJson.h"
#include "NanoOwnedFiles.h"
#include "NanoRaConfig.h"

using namespace android;

namespace {

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}
bool spit(const std::string& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary);
    f << text;
    return f.good();
}
std::string workFolder() {
    const char* work = getenv("THIMSY_WORK");
    std::string tmpl = std::string(work && *work ? work : "/tmp") + "/r6-XXXXXX";
    const char* d = mkdtemp(&tmpl[0]);
    if (!d) return "";
    snprintf(nanora::kRaConfigLock, sizeof(nanora::kRaConfigLock), "%s/lock", d);
    snprintf(nanora::kMultitapLock, sizeof(nanora::kMultitapLock), "%s/table", d);
    nanoowned::testOwnedFiles().clear();
    return d;
}
std::vector<std::string> slots() {
    std::istringstream s(getenv("THIMSY_SLOTS") ? getenv("THIMSY_SLOTS") : "");
    std::vector<std::string> out;
    for (std::string d; s >> d;) out.push_back(d);
    return out;
}
bool has(const std::string& text, const std::string& what) { return text.find(what) != std::string::npos; }

// An app's settings file: the shipped profile, its package and the file below the app's folder.
struct App {
    std::string profile, pkg, rel;
    std::string root, path;   // the stand-in for /data/data/<pkg>
    bool open() {
        root = workFolder();
        if (root.empty()) return false;
        path = root + rel;
        for (size_t at = root.size() + 1; (at = path.find('/', at)) != std::string::npos; at++)
            mkdir(path.substr(0, at).c_str(), 0771);
        return true;
    }
    // One provisioning run: every shipped rule on that file, in the file's order.
    int provision() const {
        njson::Value p;
        if (!njson::parse(slurp(std::string(getenv("THIMSY_HOTKEYS")) + "/" + profile), &p)) return 0;
        const std::string data = "/data/data/" + pkg;
        int n = 0;
        for (const auto& shipped : p.find("provision")->arr) {
            if (shipped.getString("file") != data + rel) continue;
            njson::Value r = shipped;
            if (const njson::Value* req = shipped.find("requires")) {
                njson::Value moved = *req;
                moved.set("file") = njson::Value::makeString(root + req->getString("file").substr(data.size()));
                r.set("requires") = moved;
            }
            nanohotkeys::provisionFile(path, r, nanohotkeys::provisionState());
            n++;
        }
        return n;
    }
    std::set<std::string> record() const {
        nanoowned::FileRecord r;
        if (!nanoowned::fileRecord(nanoowned::kOwnedFile, path + "#once", &r)) return {};
        return std::set<std::string>(r.keys.begin(), r.keys.end());
    }
};

// ---- the sync's write into the app, as NanoSdMove.cpp has it ----
bool gWriteFails = false;
bool sdAppPathSafe(const std::string&, const std::string&) { return true; }
int64_t sdSyncStamp(const std::string&) { return 1; }
namespace nanobios {
bool appFileWrite(const std::string& path, const std::string& text, int) { return !gWriteFails && spit(path, text); }
}
bool fromTheCard(const App& app, const std::string& t) {
    struct { std::string a; int64_t sa; } f{app.path, 1};
    const std::string appRoot = app.root;
    const int run = 0;
    bool ok = true;
#include "r6_to_app.inc"
    return ok;
}

const char kXmlHead[] = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n";
std::string joeyPad(const std::string& descriptor) {
    return "{\"device\":{\"kind\":\"pad\",\"descriptor\":\"" + descriptor + "\",\"name\":\"a pad\"}}";
}
std::string joeyControls(const std::string& p3, const std::string& p1 = "{\"device\":{\"kind\":\"builtin\"}}") {
    const std::string none = "{\"device\":{\"kind\":\"none\"}}";
    return "{\"players\":[" + p1 + "," + none + "," + p3 + "," + none + "]}\n";
}
App joey() { return {"joey64.json", "com.joeysretro.joey64", "/files/controls/all.json", "", ""}; }
App m64() {
    return {"mupen64plus-fz.json", "org.mupen64plusae.v3.fzurita",
            "/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml", "", ""};
}

long msSince(const struct timespec& a) {
    struct timespec b;
    clock_gettime(CLOCK_MONOTONIC, &b);
    return (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
}

}  // namespace

// Every emulator whose player bindings are in a file the sync brings back: provisioned, then a copy test 56
// wrote comes from the card, then the launch's or next home's run. Players 1-4 are bound again.
TEST(CardCopy, FromBeforeTheSlotsGetsItsPlayersAgain) {
    ASSERT_EQ(16u, slots().size());
    const std::string xml = std::string(kXmlHead) + "<map>\n    <string name=\"mine\">kept</string>\n</map>\n";
    struct { App app; std::string old; } cases[] = {
        {joey(), joeyControls("{\"device\":{\"kind\":\"none\"}}")},
        {m64(), xml},
        {{"armsx2.json", "com.armsx2", "/shared_prefs/ARMSX2.xml", "", ""}, xml},
        {{"hakux.json", "com.rfandango.haku_x", "/files/controllers.json", "", ""},
         "{\"slots\":[{\"mode\":\"auto\"},{\"mode\":\"auto\"},{\"mode\":\"auto\"},{\"mode\":\"auto\"}]}\n"},
    };
    for (auto& c : cases) {
        SCOPED_TRACE(c.app.pkg);
        ASSERT_TRUE(c.app.open());
        spit(c.app.path, c.old);
        ASSERT_GE(c.app.provision(), 1);
        for (int i = 0; i < 4; i++) ASSERT_TRUE(has(slurp(c.app.path), slots()[i])) << i;
        ASSERT_TRUE(fromTheCard(c.app, c.old));
        ASSERT_EQ(c.old, slurp(c.app.path));
        c.app.provision();
        const std::string now = slurp(c.app.path);
        for (int i = 0; i < 4; i++) EXPECT_TRUE(has(now, slots()[i])) << i;
        if (c.old == xml) {
            EXPECT_TRUE(has(now, "<string name=\"mine\">kept</string>"));
        }
        // And recorded again: what the user changes from here on stays.
        ASSERT_TRUE(spit(c.app.path, c.old));
        c.app.provision();
        EXPECT_FALSE(has(slurp(c.app.path), slots()[1]));
    }
}

// What the user had chosen in that copy is kept: Joey64's player 3 on a pad of their own, M64Plus FZ's map.
TEST(CardCopy, AUsersOwnChoiceInItIsKept) {
    App app = joey();
    ASSERT_TRUE(app.open());
    spit(app.path, joeyControls("{\"device\":{\"kind\":\"none\"}}"));
    app.provision();
    ASSERT_TRUE(fromTheCard(app, joeyControls(joeyPad("userpad"))));
    app.provision();
    njson::Value v;
    ASSERT_TRUE(njson::parse(slurp(app.path), &v));
    const auto& players = v.find("players")->arr;
    ASSERT_EQ(4u, players.size());
    EXPECT_EQ("userpad", players[2].find("device")->getString("descriptor"));
    EXPECT_EQ(slots()[1], players[1].find("device")->getString("descriptor"));

    App m = m64();
    ASSERT_TRUE(m.open());
    const std::string mine = "<string name=\"playerMap\">1$userpad,</string>";
    spit(m.path, std::string(kXmlHead) + "<map>\n</map>\n");
    m.provision();
    ASSERT_TRUE(fromTheCard(m, std::string(kXmlHead) + "<map>\n    " + mine + "\n</map>\n"));
    m.provision();
    EXPECT_TRUE(has(slurp(m.path), mine));
    EXPECT_FALSE(has(slurp(m.path), slots()[1]));
}

// A copy that names any of the 16 slots was made with the slots: a player the user set to none there stays
// so, at every card swap.
TEST(CardCopy, ThatNamesASlotKeepsTheUsersNone) {
    for (const std::string& d : slots()) {
        App app = joey();
        ASSERT_TRUE(app.open());
        spit(app.path, joeyControls("{\"device\":{\"kind\":\"none\"}}"));
        app.provision();
        const std::string copy = joeyControls("{\"device\":{\"kind\":\"none\"}}", joeyPad(d));
        ASSERT_TRUE(fromTheCard(app, copy));
        app.provision();
        EXPECT_EQ(copy, slurp(app.path)) << d;
    }
}

// Only player bindings come again: a shader set once, and Joey64's "ask", stay as the copy has them.
TEST(CardCopy, SettingsSetOnceAreNotForcedAgain) {
    App video = joey();
    video.rel = "/files/video/all.json";
    ASSERT_TRUE(video.open());
    spit(video.path, "{}\n");
    video.provision();
    ASSERT_TRUE(has(slurp(video.path), "sharp"));
    ASSERT_TRUE(fromTheCard(video, "{\"shader\":\"crt\"}\n"));
    video.provision();
    EXPECT_EQ("{\"shader\":\"crt\"}\n", slurp(video.path));

    App ask = joey();
    ask.rel = "/files/controls/connecting.json";
    ASSERT_TRUE(ask.open());
    spit(ask.path, "{}\n");
    ask.provision();
    ASSERT_TRUE(has(slurp(ask.path), "Never"));
    ASSERT_TRUE(fromTheCard(ask, "{\"ask\":\"Every\"}\n"));
    ask.provision();
    EXPECT_EQ("{\"ask\":\"Every\"}\n", slurp(ask.path));

    // In one file: M64Plus FZ's one-time map upgrade is recorded under a bare key, its bindings are not.
    App m = m64();
    ASSERT_TRUE(m.open());
    spit(m.path, std::string(kXmlHead) + "<map>\n</map>\n");
    m.provision();
    nanoowned::FileRecord& r = nanoowned::testOwnedFiles()[nanoowned::kOwnedFile][m.path + "#once"];
    r.keys.push_back("playerMap");
    ASSERT_TRUE(fromTheCard(m, std::string(kXmlHead) + "<map>\n</map>\n"));
    EXPECT_TRUE(m.record() == std::set<std::string>{"playerMap"});
}

// The record and the file change together: under the provisioning lock, neither when the lock stays busy
// or the write fails. A file with nothing to do again needs no lock.
TEST(CardCopy, TheRecordGoesWithTheFile) {
    App app = joey();
    ASSERT_TRUE(app.open());
    const std::string old = joeyControls("{\"device\":{\"kind\":\"none\"}}");
    spit(app.path, old);
    app.provision();
    const std::string bound = slurp(app.path);
    const std::set<std::string> record = app.record();
    ASSERT_EQ(4u, record.size());

    gWriteFails = true;
    EXPECT_FALSE(fromTheCard(app, old));
    gWriteFails = false;
    EXPECT_TRUE(app.record() == record);

    const int fd = open(nanora::kRaConfigLock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    ASSERT_GE(fd, 0);
    ASSERT_EQ(0, flock(fd, LOCK_EX));
    bool wrote = false;
    auto write = [&] { return wrote = true; };
    EXPECT_FALSE(nanohotkeys::restoreSettings(app.path, old, write, nanohotkeys::provisionState(), 60));
    EXPECT_FALSE(wrote);
    EXPECT_EQ(bound, slurp(app.path));
    EXPECT_TRUE(app.record() == record);
    EXPECT_TRUE(nanohotkeys::restoreSettings(app.path + ".other", old, write, nanohotkeys::provisionState(), 60));
    EXPECT_TRUE(wrote);
    ASSERT_EQ(0, flock(fd, LOCK_UN));

    bool held = false;
    EXPECT_TRUE(nanohotkeys::restoreSettings(app.path, old, [&] {
        held = flock(fd, LOCK_EX | LOCK_NB) != 0;
        return true;
    }, nanohotkeys::provisionState()));
    EXPECT_TRUE(held);
    EXPECT_EQ(0, flock(fd, LOCK_EX | LOCK_NB));   // and let go
    close(fd);
}

// R2C-2: a launch while the multitap table is written gets the lock between two passes, each longer than the
// gap after it, for the arcade remap and for Dolphin's step.
TEST(LaunchStep, GetsTheLockBetweenMultitapPasses) {
    ASSERT_NE("", workFolder());
    std::atomic<int> begun{0}, arcade{0}, dolphin{0};
    std::atomic<bool> inPass{false}, together{false}, done{false};
    nanora::testMultitap() = [&](const nanora::Multitap& m) {
        EXPECT_GT(m.maxMs, 0);   // a slow card's pass ends too
        inPass = true;
        ++begun;
        usleep(300000);
        inPass = false;
        return done ? nanora::MultitapRan::kDone : nanora::MultitapRan::kPart;
    };
    dolwii::testDolphinRun() = [&](const dolwii::Places&) { ++dolphin; together = together || inPass; };
    nanoarcade::testArcadeRun() = [&](const nanoarcade::Launch&) { ++arcade; together = together || inPass; };
    std::thread run([] { nanohotkeys::provision(""); });
    while (begun < 1) usleep(1000);
    const int before = dolphin;   // the run's own
    nanohotkeys::arcadeRemap("/cores/fbneo_libretro_android.so", "/roms/game.zip");
    EXPECT_EQ(1, arcade.load());
    const int pass = begun;
    while (begun == pass) usleep(1000);
    nanohotkeys::dolphinWiiBeforeLaunch("", "wii");
    EXPECT_EQ(before + 1, dolphin.load());
    done = true;
    run.join();
    EXPECT_FALSE(together.load());
    nanora::testMultitap() = nullptr;
    dolwii::testDolphinRun() = nullptr;
    nanoarcade::testArcadeRun() = nullptr;
}

// One that never lets go holds a launch up for a bounded time, and the step is left out.
TEST(LaunchStep, DoesNotWaitWithoutEnd) {
    ASSERT_NE("", workFolder());
    int ran = 0;
    dolwii::testDolphinRun() = [&](const dolwii::Places&) { ++ran; };
    nanoarcade::testArcadeRun() = [&](const nanoarcade::Launch&) { ++ran; };
    const int fd = open(nanora::kRaConfigLock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    ASSERT_GE(fd, 0);
    ASSERT_EQ(0, flock(fd, LOCK_EX));
    alarm(60);   // an endless wait ends here, as a failure
    struct timespec a;
    clock_gettime(CLOCK_MONOTONIC, &a);
    nanohotkeys::arcadeRemap("/cores/fbneo_libretro_android.so", "/roms/game.zip");
    EXPECT_LT(msSince(a), 5000);
    clock_gettime(CLOCK_MONOTONIC, &a);
    nanohotkeys::dolphinWiiBeforeLaunch("", "wii");
    EXPECT_LT(msSince(a), 5000);
    alarm(0);
    EXPECT_EQ(0, ran);
    close(fd);
    dolwii::testDolphinRun() = nullptr;
    nanoarcade::testArcadeRun() = nullptr;
}
