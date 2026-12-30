/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Linux's monitor modes (MonitorModes.h; CU-W40-D7-2) over a fake Env: the connector's modes as the
// Holder sees them, the EDID's key and native size, the store, the running marker and the session
// modes, and a trial as Nano's worker and render thread run it (the worker waits; the render thread
// splashes again).

#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <map>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "MonitorModes.h"
#include "NanoScreenChoice.h"

using nanolinux::monitormodes::DrmMode;
using nanolinux::monitormodes::Env;
using nanolinux::monitormodes::Output;
namespace mm = nanolinux::monitormodes;

namespace {

// The files and folders synced while a test listens (StoredMeansOnTheDisk), in order, and whether the
// target was in place by then.
struct Synced {
    std::string target;
    std::vector<std::pair<std::string, bool>> paths;
};
Synced* gSynced = nullptr;

}  // namespace

// In place of libc's for this program: the same call, noted.
extern "C" int fsync(int fd) {
    if (gSynced != nullptr) {
        char path[PATH_MAX];
        const ssize_t n = readlink(("/proc/self/fd/" + std::to_string(fd)).c_str(), path, sizeof(path));
        struct stat sb;
        gSynced->paths.emplace_back(std::string(path, n > 0 ? (size_t)n : 0),
                                    stat(gSynced->target.c_str(), &sb) == 0);
    }
    return (int)syscall(SYS_fsync, fd);
}

namespace {

class FakeEnv : public Env {
 public:
    std::atomic<int64_t> now{50000};
    std::mutex mu;
    std::map<std::string, std::string> files;
    std::map<std::string, std::string> props;
    std::string refused;   // a path that cannot be written (a full card)

    int64_t nowMs() override { return now.load(); }
    bool readFile(const std::string& path, std::string* out) override {
        std::lock_guard<std::mutex> lk(mu);
        const auto it = files.find(path);
        if (it == files.end()) return false;
        *out = it->second;
        return true;
    }
    bool writeFile(const std::string& path, const std::string& text) override {
        std::lock_guard<std::mutex> lk(mu);
        if (path == refused) return false;
        files[path] = text;
        return true;
    }
    void removeFile(const std::string& path) override {
        std::lock_guard<std::mutex> lk(mu);
        files.erase(path);
    }
    void setProp(const char* key, const std::string& value) override {
        std::lock_guard<std::mutex> lk(mu);
        props[key] = value;
    }
    std::string prop(const char* key) override {
        std::lock_guard<std::mutex> lk(mu);
        return props[key];
    }
    std::vector<std::string> atTerm;   // removeAtTerm's paths
    void removeAtTerm(const std::string& path) override {
        std::lock_guard<std::mutex> lk(mu);
        atTerm.push_back(path);
    }
    bool has(const std::string& path) {
        std::lock_guard<std::mutex> lk(mu);
        return files.count(path) > 0;
    }
    std::string file(const std::string& path) {
        std::lock_guard<std::mutex> lk(mu);
        return files[path];
    }
};

DrmMode drm(uint32_t w, uint32_t h, uint32_t vrefresh, uint32_t clockKhz, uint32_t htotal, uint32_t vtotal,
            bool preferred = false, bool interlaced = false) {
    DrmMode m;
    m.width = w;
    m.height = h;
    m.vrefresh = vrefresh;
    m.clockKhz = clockKhz;
    m.htotal = htotal;
    m.vtotal = vtotal;
    m.preferred = preferred;
    m.interlaced = interlaced;
    return m;
}

// A 1440p monitor's list as KMS gives it: 0 its preferred 2560x1440 (CVT-RB, 59.95 Hz), 1 1920x1080
// at 60, 2 at 59.94, 3 a 4K mode (not listed without uhd), 4 1080i (never listed), 5 720p.
std::vector<DrmMode> modes() {
    return {drm(2560, 1440, 60, 241500, 2720, 1481, true), drm(1920, 1080, 60, 148500, 2200, 1125),
            drm(1920, 1080, 60, 148352, 2200, 1125),         drm(3840, 2160, 60, 594000, 4400, 2250),
            drm(1920, 1080, 60, 74250, 2200, 1125, false, true), drm(1280, 720, 60, 74250, 1650, 750)};
}

// The base block of an EDID: maker SKG, product 0x1234, model year 2024, name "THIMSY TEST", its
// preferred mode the 2560x1440 above. Another productLow is another model; not valid: a wrong checksum,
// which gives no key.
std::string edid(uint8_t productLow = 0x34, bool valid = true) {
    uint8_t e[128] = {0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00};
    const char* pnp = "SKG";
    const uint16_t id = (uint16_t)(((pnp[0] - '@') << 10) | ((pnp[1] - '@') << 5) | (pnp[2] - '@'));
    e[8] = (uint8_t)(id >> 8);
    e[9] = (uint8_t)(id & 0xff);
    e[10] = productLow;
    e[11] = 0x12;
    e[16] = 0xff;          // model year
    e[17] = 2024 - 1990;
    e[18] = 1;
    e[19] = 4;
    const uint8_t dtd[18] = {0x56, 0x5e, 0x00, 0xa0, 0xa0, 0xa0, 0x29, 0x50};   // 241.5 MHz, 2560+160, 1440+41
    memcpy(e + 54, dtd, sizeof(dtd));
    const uint8_t name[18] = {0, 0, 0, 0xfc, 0, 'T', 'H', 'I', 'M', 'S', 'Y', ' ', 'T', 'E', 'S', 'T', '\n', ' '};
    memcpy(e + 72, name, sizeof(name));
    uint8_t sum = 0;
    for (int i = 0; i < 127; i++) sum = (uint8_t)(sum + e[i]);
    e[127] = (uint8_t)(0x100 - sum);
    if (!valid) e[127] ^= 1;
    return std::string((const char*)e, sizeof(e));
}

std::string cmd(Output& o, const std::string& args, bool* ok = nullptr) {
    std::string out;
    const bool r = o.command("gammaos-monitor-mode", args, &out);
    if (ok != nullptr) *ok = r;
    return out;
}

// Nano's render thread for a try on the worker: each frame's tick; when it asks, the re-splash (the
// pick, then lit).
std::string tryWithResplash(Output& o, const std::string& wh, int* pickedDrm) {
    std::string out;
    std::atomic<bool> done{false};
    std::thread worker([&] {
        out = cmd(o, "try " + wh);
        done = true;
    });
    while (!done) {
        if (o.tick()) {
            *pickedDrm = o.pick("HDMI-A-1", modes());
            o.lit(true);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    worker.join();
    return out;
}

}  // namespace

TEST(MonitorModes, ExactRate) {
    EXPECT_FLOAT_EQ(60.0f, mm::exactHz(drm(1920, 1080, 60, 148500, 2200, 1125)));
    EXPECT_NEAR(59.94f, mm::exactHz(drm(1920, 1080, 60, 148352, 2200, 1125)), 0.005f);
    EXPECT_FLOAT_EQ(75.0f, mm::exactHz(drm(1024, 768, 75, 0, 0, 0)));   // no timing: vrefresh
}

TEST(MonitorModes, SessionText) {
    std::map<std::string, android::monpolicy::Mode> m;
    android::monpolicy::Mode a;
    a.width = 1280;
    a.height = 720;
    a.hz = 59.94f;
    m["HDMI-A-1:none"] = a;
    const std::string text = mm::formatSession(m);
    EXPECT_EQ("HDMI-A-1:none 1280x720@59.94\n", text);
    EXPECT_EQ(1u, mm::parseSession(text + "junk\nX 1x1@1 extra\n").size());
    EXPECT_EQ(a, mm::parseSession(text)["HDMI-A-1:none"]);
}

TEST(MonitorModes, AutoTakesTheNativeSizeAndMarksIt) {
    FakeEnv env;
    env.files[mm::edidPath("HDMI-A-1")] = edid();
    Output o(&env);
    EXPECT_EQ(0, o.pick("HDMI-A-1", modes()));
    EXPECT_TRUE(env.has(mm::kRunningFile));
    EXPECT_EQ("2560x1440@59.95;auto", env.prop(mm::kMonitorModeProp));
    const std::string store = env.file(mm::kStoreFile);
    EXPECT_EQ(0u, store.find("applying ")) << store;
    o.lit(true);
    EXPECT_TRUE(o.busy());   // the marker's 20 s
    bool ok = false;
    const std::string list = cmd(o, "list", &ok);
    EXPECT_TRUE(ok);
    EXPECT_NE(std::string::npos, list.find("\nheld 2560x1440@59.95 auto\nactive 2560x1440@59.95\n")) << list;
    EXPECT_NE(std::string::npos, list.find("\nnative 2560x1440\n")) << list;
    EXPECT_EQ(std::string::npos, list.find("3840")) << list;
    EXPECT_NE(std::string::npos, list.find("\nmode 1920x1080@60\nmode 1920x1080@59.94\nmode 1280x720@60\n")) << list;
    env.now += android::monpolicy::kApplyingMs;
    EXPECT_FALSE(o.tick());
    EXPECT_FALSE(env.has(mm::kStoreFile));   // the marker went, nothing stored
    EXPECT_FALSE(o.busy());
    o.cleanExit();
    EXPECT_FALSE(env.has(mm::kRunningFile));
}

// A 768p TV, whose EDID's own timing is 1366x768 (85.5 MHz, 1792 x 798), and which takes 1080p too.
TEST(MonitorModes, AutoTakesA768pPanelsOwnSize) {
    const uint8_t dtd[18] = {0x66, 0x21, 0x56, 0xaa, 0x51, 0x00, 0x1e, 0x30};
    std::string e = edid();
    e.replace(54, sizeof(dtd), (const char*)dtd, sizeof(dtd));
    unsigned sum = 0;
    for (size_t i = 0; i < 127; i++) sum += (uint8_t)e[i];
    e[127] = (char)(uint8_t)(0x100 - (sum & 0xff));
    FakeEnv env;
    env.files[mm::edidPath("HDMI-A-1")] = e;
    Output o(&env);
    EXPECT_EQ(1, o.pick("HDMI-A-1", {drm(1920, 1080, 60, 148500, 2200, 1125),
                                     drm(1366, 768, 60, 85500, 1792, 798, true),
                                     drm(1280, 720, 60, 74250, 1650, 750)}));
    EXPECT_EQ("1366x768@59.79;auto", env.prop(mm::kMonitorModeProp));
}

TEST(MonitorModes, TrialSplashesAgainAndKeepStores) {
    FakeEnv env;
    env.files[mm::edidPath("HDMI-A-1")] = edid();
    Output o(&env);
    o.pick("HDMI-A-1", modes());
    o.lit(true);
    int picked = -1;
    EXPECT_EQ("trial 1920x1080@59.94 15 2560x1440@59.95\n", tryWithResplash(o, "1920 1080 59.94", &picked));
    EXPECT_EQ(2, picked);
    EXPECT_EQ("1920x1080@59.94;trial", env.prop(mm::kMonitorModeProp));
    bool ok = false;
    EXPECT_EQ("kept 1920x1080@59.94\n", cmd(o, "keep", &ok));
    EXPECT_TRUE(ok);
    EXPECT_FALSE(o.tick());   // kept: the mode it runs at already
    EXPECT_NE(std::string::npos, env.file(mm::kStoreFile).find(" 1920x1080@59.94\n"));
    o.cleanExit();

    // The next Nano holds it.
    Output next(&env);
    EXPECT_EQ(2, next.pick("HDMI-A-1", modes()));
    EXPECT_EQ("1920x1080@59.94;user", env.prop(mm::kMonitorModeProp));
}

TEST(MonitorModes, TrialRevertsWhenNotKept) {
    FakeEnv env;
    env.files[mm::edidPath("HDMI-A-1")] = edid();
    Output o(&env);
    o.pick("HDMI-A-1", modes());
    o.lit(true);
    int picked = -1;
    tryWithResplash(o, "1280 720 60", &picked);
    EXPECT_EQ(5, picked);
    env.now += android::monpolicy::kTrialMs;
    EXPECT_TRUE(o.tick());   // not kept in time: back to Auto
    EXPECT_EQ(0, o.pick("HDMI-A-1", modes()));
    o.lit(true);
    EXPECT_EQ("2560x1440@59.95;auto", env.prop(mm::kMonitorModeProp));
}

TEST(MonitorModes, AModeThatNeverLightsIsReverted) {
    FakeEnv env;
    env.files[mm::edidPath("HDMI-A-1")] = edid();
    Output o(&env);
    o.pick("HDMI-A-1", modes());
    o.lit(true);
    std::string out;
    std::thread worker([&] { out = cmd(o, "try 1280 720 60"); });
    while (!o.tick()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    o.pick("HDMI-A-1", modes());
    o.lit(false);   // the splash fell back to the panels
    env.now += android::monpolicy::kVerifyMs;
    while (!o.tick()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    worker.join();
    EXPECT_EQ("Error: the monitor didn't switch to 1280x720@60 within 3 s; back at 2560x1440@59.95;auto\n", out);
}

TEST(MonitorModes, ACrashDropsTheModeItWasApplying) {
    FakeEnv env;
    env.files[mm::edidPath("HDMI-A-1")] = edid();
    {
        Output o(&env);
        o.pick("HDMI-A-1", modes());
        o.lit(true);
        int picked = -1;
        tryWithResplash(o, "1280 720 60", &picked);
        cmd(o, "keep");
    }
    {
        Output o(&env);   // the next Nano marks the stored mode, then dies with it (no cleanExit)
        EXPECT_EQ(5, o.pick("HDMI-A-1", modes()));
        EXPECT_NE(std::string::npos, env.file(mm::kStoreFile).find("applying "));
    }
    Output after(&env);
    EXPECT_EQ(1, after.pick("HDMI-A-1", modes()));   // dropped; Auto without the native step
    EXPECT_EQ("1920x1080@60;auto", env.prop(mm::kMonitorModeProp));
    EXPECT_NE(std::string::npos, env.file(mm::kStoreFile).find("nonative "));
}

// A game started within the 20 s its mode is watched for: Nano ends by its exit path, so the kept mode
// stays the player's. (ACrashDropsTheModeItWasApplying is the same without the exit path.)
TEST(MonitorModes, AGameStartedAtOnceKeepsTheStoredMode) {
    FakeEnv env;
    env.files[mm::edidPath("HDMI-A-1")] = edid();
    {
        Output o(&env);
        o.pick("HDMI-A-1", modes());
        o.lit(true);
        int picked = -1;
        tryWithResplash(o, "1280 720 60", &picked);
        cmd(o, "keep");
        o.cleanExit();
    }
    {
        Output o(&env);   // Nano back from the game; the next one starts 5 s later
        EXPECT_EQ(5, o.pick("HDMI-A-1", modes()));
        o.lit(true);
        env.now += 5000;
        o.tick();
        EXPECT_NE(std::string::npos, env.file(mm::kStoreFile).find("applying "));
        o.cleanExit();
    }
    Output after(&env);
    EXPECT_EQ(5, after.pick("HDMI-A-1", modes()));
    EXPECT_EQ("1280x720@60;user", env.prop(mm::kMonitorModeProp));
    EXPECT_EQ(std::string::npos, env.file(mm::kStoreFile).find("nonative "));
}

// A full card: Nano reads the store again after every game, so a mode that is not on it is not kept. The
// trial ends at once, and the player is told.
TEST(MonitorModes, AModeThatCannotBeStoredGoesBack) {
    FakeEnv env;
    env.files[mm::edidPath("HDMI-A-1")] = edid();
    Output o(&env);
    o.pick("HDMI-A-1", modes());
    o.lit(true);
    env.refused = mm::kStoreFile;
    int picked = -1;
    tryWithResplash(o, "1280 720 60", &picked);
    EXPECT_EQ(5, picked);
    bool ok = true;
    EXPECT_EQ("Error: 1280x720@60 could not be saved; back at 2560x1440@59.95;auto\n", cmd(o, "keep", &ok));
    EXPECT_FALSE(ok);
    EXPECT_TRUE(o.tick());
    EXPECT_EQ(0, o.pick("HDMI-A-1", modes()));
    EXPECT_EQ("2560x1440@59.95;auto", env.prop(mm::kMonitorModeProp));
}

// Another monitor on the same connector, with a list of its own: its own mode, not the first one's. The
// first one back finds its stored mode by size and rate, wherever the list has it now.
TEST(MonitorModes, ASwappedMonitorGetsItsOwnMode) {
    const std::vector<DrmMode> tv = {drm(1920, 1080, 60, 148500, 2200, 1125, true),
                                     drm(1280, 720, 60, 74250, 1650, 750)};
    FakeEnv env;
    env.files[mm::edidPath("HDMI-A-1")] = edid();
    Output o(&env);
    o.pick("HDMI-A-1", modes());
    o.lit(true);
    int picked = -1;
    tryWithResplash(o, "1280 720 60", &picked);
    EXPECT_EQ("kept 1280x720@60\n", cmd(o, "keep"));
    env.files[mm::edidPath("HDMI-A-1")] = edid(0x35);
    EXPECT_EQ(0, o.pick("HDMI-A-1", tv));
    o.lit(true);
    EXPECT_EQ("1920x1080@60;auto", env.prop(mm::kMonitorModeProp));
    env.files[mm::edidPath("HDMI-A-1")] = edid();
    EXPECT_EQ(1, o.pick("HDMI-A-1", tv));
    EXPECT_EQ("1280x720@60;user", env.prop(mm::kMonitorModeProp));
}

// A monitor whose EDID is damaged has no key: its mode is kept until it is unplugged, and is not given to
// the next such monitor on the connector.
TEST(MonitorModes, ADamagedEdidIsStillThatMonitorsOwn) {
    FakeEnv env;
    env.files[mm::edidPath("HDMI-A-1")] = edid(0x34, false);
    Output o(&env);
    EXPECT_EQ(1, o.pick("HDMI-A-1", modes()));   // Auto, with no native size to go by
    o.lit(true);
    int picked = -1;
    tryWithResplash(o, "1280 720 60", &picked);
    EXPECT_EQ("kept 1280x720@60 until unplugged\n", cmd(o, "keep"));
    EXPECT_EQ(5, o.pick("HDMI-A-1", modes()));
    env.files[mm::edidPath("HDMI-A-1")] = edid(0x35, false);
    EXPECT_EQ(1, o.pick("HDMI-A-1", modes()));
}

TEST(MonitorModes, KeylessMonitorKeepsItsModeUntilNanoStartsOnThePanels) {
    FakeEnv env;   // no EDID
    {
        Output o(&env);
        o.pick("HDMI-A-1", modes());
        o.lit(true);
        int picked = -1;
        tryWithResplash(o, "1280 720 60", &picked);
        EXPECT_EQ("kept 1280x720@60 until unplugged\n", cmd(o, "keep"));
        EXPECT_EQ("HDMI-A-1:none 1280x720@60\n", env.file(mm::kSessionFile));
        EXPECT_FALSE(env.has(mm::kStoreFile));
        o.cleanExit();
    }
    {
        Output o(&env);   // Nano back from a game
        EXPECT_EQ(5, o.pick("HDMI-A-1", modes()));
        o.cleanExit();
    }
    Output panel(&env);   // unplugged: the session starts Nano on the panels
    panel.panels();
    EXPECT_FALSE(env.has(mm::kSessionFile));
}

// The live retarget (W40-D7c): Nano moves to the panels in place. Unplugged, the monitor is removed
// (its mode kept until unplugged goes); still plugged in (a dock notice), it stays known.
TEST(MonitorModes, ALiveMoveToThePanels) {
    FakeEnv env;   // no EDID: a mode kept until unplugged
    Output o(&env);
    env.writeFile(mm::statusPath("HDMI-A-1"), "connected\n");
    o.pick("HDMI-A-1", modes());
    o.lit(true);
    int picked = -1;
    tryWithResplash(o, "1280 720 60", &picked);
    EXPECT_EQ("kept 1280x720@60 until unplugged\n", cmd(o, "keep"));
    // The panel for a dock notice: the monitor is still there.
    o.panels();
    EXPECT_EQ("HDMI-A-1:none 1280x720@60\n", env.file(mm::kSessionFile));
    bool ok = false;
    cmd(o, "list", &ok);
    EXPECT_TRUE(ok);
    // Back on it: the kept mode.
    EXPECT_EQ(5, o.pick("HDMI-A-1", modes()));
    o.lit(true);
    // Unplugged: removed, and its mode with it.
    env.writeFile(mm::statusPath("HDMI-A-1"), "disconnected\n");
    o.panels();
    EXPECT_FALSE(env.has(mm::kSessionFile));
    EXPECT_EQ("Error: no monitor\n", cmd(o, "list", &ok));
    EXPECT_FALSE(ok);
    // Plugged in again: Auto, as for any new connect.
    env.writeFile(mm::statusPath("HDMI-A-1"), "connected\n");
    EXPECT_EQ(1, o.pick("HDMI-A-1", modes()));
    o.cleanExit();
}

TEST(MonitorModes, AStartOnThePanelsKeepsAPluggedInMonitorsMode) {
    FakeEnv env;
    env.writeFile(mm::kSessionFile, "HDMI-A-1:none 1280x720@60\nHDMI-A-2:none 1920x1080@60\n");
    env.writeFile(mm::statusPath("HDMI-A-1"), "connected\n");   // a dock notice: still plugged in
    env.writeFile(mm::statusPath("HDMI-A-2"), "disconnected\n");
    Output o(&env);
    o.panels();
    EXPECT_EQ("HDMI-A-1:none 1280x720@60\n", env.file(mm::kSessionFile));
}

TEST(MonitorModes, BeforeAnySplash) {
    FakeEnv env;
    Output o(&env);   // the overlay, or a home on the panels
    bool ok = true;
    EXPECT_EQ("Error: no monitor\n", cmd(o, "list", &ok));
    EXPECT_FALSE(ok);
    std::string out;
    EXPECT_FALSE(o.command("gammaos-main", "panel", &out));
    EXPECT_FALSE(o.tick());
    EXPECT_FALSE(o.busy());
    o.cleanExit();
    EXPECT_TRUE(env.files.empty());
}

// The way back from a kept mode that shows no picture, as Forget Monitor Resolutions says it: unplug the
// monitor, choose Forget, plug it in again. The device was restarted without the monitor (or a game was
// played on the panel) in between, so this Nano has held no monitor yet.
TEST(MonitorModes, ForgetWorksInANanoThatStartedOnThePanels) {
    FakeEnv env;
    env.files[mm::edidPath("HDMI-A-1")] = edid();
    {
        Output o(&env);
        o.pick("HDMI-A-1", modes());
        o.lit(true);
        int picked = -1;
        tryWithResplash(o, "1280 720 60", &picked);
        EXPECT_EQ("kept 1280x720@60\n", cmd(o, "keep"));
        o.cleanExit();
    }
    ASSERT_TRUE(env.has(mm::kStoreFile));
    Output panel(&env);
    panel.panels();
    bool ok = false;
    EXPECT_EQ("forgot 1 monitor\n", cmd(panel, "forget", &ok));
    EXPECT_TRUE(ok);
    EXPECT_FALSE(env.has(mm::kStoreFile));
    EXPECT_FALSE(env.has(mm::kRunningFile));
    EXPECT_FALSE(panel.busy());
    // Plugged in again: Auto.
    EXPECT_EQ(0, panel.pick("HDMI-A-1", modes()));
    EXPECT_EQ("2560x1440@59.95;auto", env.prop(mm::kMonitorModeProp));
    panel.cleanExit();
}

// And in the Nano that held the monitor until it was unplugged.
TEST(MonitorModes, ForgetWorksAfterALiveUnplug) {
    FakeEnv env;
    env.files[mm::edidPath("HDMI-A-1")] = edid();
    env.files[mm::statusPath("HDMI-A-1")] = "connected\n";
    Output o(&env);
    o.pick("HDMI-A-1", modes());
    o.lit(true);
    int picked = -1;
    tryWithResplash(o, "1280 720 60", &picked);
    EXPECT_EQ("kept 1280x720@60\n", cmd(o, "keep"));
    env.writeFile(mm::statusPath("HDMI-A-1"), "disconnected\n");
    o.panels();
    bool ok = false;
    EXPECT_EQ("forgot 1 monitor\n", cmd(o, "forget", &ok));
    EXPECT_TRUE(ok);
    env.writeFile(mm::statusPath("HDMI-A-1"), "connected\n");
    EXPECT_EQ(0, o.pick("HDMI-A-1", modes()));
    EXPECT_EQ("2560x1440@59.95;auto", env.prop(mm::kMonitorModeProp));
    o.cleanExit();
}

// The same after a Nano that died while its mode was settling: Auto still learns to skip the native size.
TEST(MonitorModes, ForgetOnThePanelsSettlesACrashFirst) {
    const std::string key(16, 'a');
    FakeEnv env;
    env.files[mm::kStoreFile] = "mode " + key + " 1280x720@60\napplying " + key + "\n";
    env.files[mm::kRunningFile] = "1\n";
    Output panel(&env);
    panel.panels();
    bool ok = false;
    EXPECT_EQ("forgot 0 monitors\n", cmd(panel, "forget", &ok));   // the crash had dropped its mode
    EXPECT_TRUE(ok);
    EXPECT_EQ("nonative " + key + "\n", env.file(mm::kStoreFile));
}

// In the overlay over an app on the monitor: the kept modes go, a mode kept until unplugged too, and what
// the monitor runs at stays published, as it does not change before the home is back.
TEST(MonitorModes, ForgetInTheOverlayLeavesThePublishedMode) {
    FakeEnv env;
    env.files[mm::kStoreFile] = "mode " + std::string(16, 'a') + " 1280x720@60\n";
    env.files[mm::kSessionFile] = "HDMI-A-1:none 1280x720@60\n";
    env.props[mm::kMonitorModeProp] = "1280x720@60;user";
    Output overlay(&env);
    bool ok = false;
    EXPECT_EQ("forgot 1 monitor\n", cmd(overlay, "forget", &ok));
    EXPECT_TRUE(ok);
    EXPECT_FALSE(env.has(mm::kStoreFile));
    EXPECT_FALSE(env.has(mm::kSessionFile));
    EXPECT_EQ("1280x720@60;user", env.prop(mm::kMonitorModeProp));
}

// A full card: the store keeps its modes, and the player is told.
TEST(MonitorModes, ForgetOnThePanelsThatCannotBeWritten) {
    const std::string a(16, 'a'), b(16, 'b');
    const std::string store = "mode " + a + " 1280x720@60\nnonative " + b + "\n";
    FakeEnv env;
    env.files[mm::kStoreFile] = store;
    env.refused = mm::kStoreFile;
    Output panel(&env);
    panel.panels();
    bool ok = true;
    EXPECT_EQ("Error: the change could not be saved\n", cmd(panel, "forget", &ok));
    EXPECT_FALSE(ok);
    EXPECT_EQ(store, env.file(mm::kStoreFile));
}

// A full card after a crash in the mode's first seconds: the settle drops the mode in memory only, so the
// file still holds it and the player is told, not "forgotten". A mode kept until unplugged stays too.
TEST(MonitorModes, ForgetOnThePanelsAfterACrashThatCannotBeWritten) {
    const std::string key(16, 'a');
    const std::string store = "mode " + key + " 1280x720@60\napplying " + key + "\n";
    const std::string session = "HDMI-A-1:none 1280x720@60\n";
    FakeEnv env;
    env.files[mm::kStoreFile] = store;
    env.files[mm::kSessionFile] = session;
    env.files[mm::kRunningFile] = "1\n";
    env.refused = mm::kStoreFile;
    Output overlay(&env);
    bool ok = true;
    EXPECT_EQ("Error: the change could not be saved\n", cmd(overlay, "forget", &ok));
    EXPECT_FALSE(ok);
    EXPECT_EQ(store, env.file(mm::kStoreFile));
    EXPECT_EQ(session, env.file(mm::kSessionFile));
    // Room again: it goes through.
    env.refused.clear();
    EXPECT_EQ("forgot 0 monitors\n", cmd(overlay, "forget", &ok));
    EXPECT_TRUE(ok);
    EXPECT_EQ("nonative " + key + "\n", env.file(mm::kStoreFile));
    EXPECT_FALSE(env.has(mm::kSessionFile));
}

// thimsy-session ends Nano with SIGTERM (its stop, and every power-off): an orderly end, so the
// running marker goes as at an exit and the next Nano does not count it as a crash. The first pick
// asks for it; the device's Env removes the file in the signal's handler and the process still ends
// by SIGTERM.
TEST(MonitorModes, TheSessionsSigtermIsAnOrderlyEnd) {
    FakeEnv env;
    Output o(&env);
    EXPECT_TRUE(env.atTerm.empty());
    o.pick("HDMI-A-1", modes());
    ASSERT_EQ(1u, env.atTerm.size());
    EXPECT_EQ(mm::kRunningFile, env.atTerm[0]);
    o.cleanExit();

    char dir[] = "/tmp/monitormodes-term-XXXXXX";
    ASSERT_NE(nullptr, mkdtemp(dir));
    const std::string marker = std::string(dir) + "/nano-running";
    const std::string other = std::string(dir) + "/monitor-modes";
    ASSERT_TRUE(Env::real()->writeFile(marker, "1\n"));
    ASSERT_TRUE(Env::real()->writeFile(other, "mode k 1280x720@60\n"));
    fflush(nullptr);
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        signal(SIGTERM, SIG_DFL);
        Env::real()->removeAtTerm(marker);
        raise(SIGTERM);
        _exit(42);   // not reached: the handler ends the process by the signal
    }
    int st = 0;
    ASSERT_EQ(child, waitpid(child, &st, 0));
    EXPECT_TRUE(WIFSIGNALED(st)) << st;
    EXPECT_EQ(SIGTERM, WTERMSIG(st));
    struct stat sb;
    EXPECT_NE(0, stat(marker.c_str(), &sb));   // removed
    EXPECT_EQ(0, stat(other.c_str(), &sb));    // nothing else touched

    // A process with its own SIGTERM handler (the overlay) keeps it.
    ASSERT_TRUE(Env::real()->writeFile(marker, "1\n"));
    fflush(nullptr);
    const pid_t own = fork();
    ASSERT_GE(own, 0);
    if (own == 0) {
        signal(SIGTERM, [](int) { _exit(7); });
        Env::real()->removeAtTerm(marker);
        raise(SIGTERM);
        _exit(42);
    }
    ASSERT_EQ(own, waitpid(own, &st, 0));
    EXPECT_TRUE(WIFEXITED(st)) << st;
    EXPECT_EQ(7, WEXITSTATUS(st));
    EXPECT_EQ(0, stat(marker.c_str(), &sb));
    unlink(marker.c_str());
    unlink(other.c_str());
    rmdir(dir);
}

// Review round 2, I7: thimsy-session's orphan stop sends SIGTERM twice, to Nano's group and then to
// Nano (session/start.rs's end_left_over), and Nano has many threads. The handler was installed with
// SA_RESETHAND, so from the moment one thread entered it the signal was back at its default action:
// the second SIGTERM, taken by another thread before the first had unlinked, ended Nano with the
// marker still there, and the next Nano settled as after a crash. The handler now stays installed
// until it has unlinked, and puts the default action back itself.
TEST(MonitorModes, ASecondSigtermCannotEndNanoBeforeTheMarkerIsRemoved) {
    char dir[] = "/tmp/monitormodes-term2-XXXXXX";
    ASSERT_NE(nullptr, mkdtemp(dir));
    const std::string marker = std::string(dir) + "/nano-running";
    struct stat sb;
    int st = 0;

    // The installed action: a handler, and not one the kernel takes off when it is entered.
    ASSERT_TRUE(Env::real()->writeFile(marker, "1\n"));
    fflush(nullptr);
    const pid_t asked = fork();
    ASSERT_GE(asked, 0);
    if (asked == 0) {
        signal(SIGTERM, SIG_DFL);
        Env::real()->removeAtTerm(marker);
        struct sigaction now = {};
        if (sigaction(SIGTERM, nullptr, &now) != 0) _exit(2);
        if (now.sa_handler == SIG_DFL || now.sa_handler == SIG_IGN) _exit(3);
        if ((now.sa_flags & SA_RESETHAND) != 0) _exit(4);
        _exit(0);
    }
    ASSERT_EQ(asked, waitpid(asked, &st, 0));
    ASSERT_TRUE(WIFEXITED(st)) << st;
    EXPECT_EQ(0, WEXITSTATUS(st));   // 4: the action is reset at the handler's entry

    // Two SIGTERMs back to back at a process with a second thread, as the orphan stop sends them:
    // whichever threads take them, the marker is gone and the end is still "killed by SIGTERM".
    for (int round = 0; round < 20; round++) {
        ASSERT_TRUE(Env::real()->writeFile(marker, "1\n"));
        int ready[2];
        ASSERT_EQ(0, pipe(ready));
        fflush(nullptr);
        const pid_t child = fork();
        ASSERT_GE(child, 0);
        if (child == 0) {
            close(ready[0]);
            signal(SIGTERM, SIG_DFL);
            pthread_t second;
            if (pthread_create(&second, nullptr, [](void*) -> void* {
                    while (pause() != 0) {
                    }
                    return nullptr;
                }, nullptr) != 0)
                _exit(2);
            Env::real()->removeAtTerm(marker);
            if (write(ready[1], "1", 1) != 1) _exit(3);
            for (;;) pause();
        }
        close(ready[1]);
        char c = 0;
        ASSERT_EQ(1, read(ready[0], &c, 1));
        close(ready[0]);
        kill(child, SIGTERM);
        kill(child, SIGTERM);
        ASSERT_EQ(child, waitpid(child, &st, 0));
        EXPECT_TRUE(WIFSIGNALED(st)) << st;
        EXPECT_EQ(SIGTERM, WTERMSIG(st));
        EXPECT_NE(0, stat(marker.c_str(), &sb)) << "round " << round;
    }
    unlink(marker.c_str());
    rmdir(dir);
}

// A Nano that starts on the panels holds no monitor: the mode the Nano before it published (it was
// on a monitor since unplugged) is cleared, as nano-144 publishes "" when the monitor goes. Without
// it the Output Resolution row shows a monitor whose every command answers "no monitor".
TEST(MonitorModes, AStartOnThePanelsPublishesNoMonitor) {
    FakeEnv env;
    env.files[mm::edidPath("HDMI-A-1")] = edid();
    {
        Output o(&env);
        o.pick("HDMI-A-1", modes());
        o.lit(true);
        EXPECT_EQ("2560x1440@59.95;auto", env.prop(mm::kMonitorModeProp));
        o.cleanExit();   // a game is launched; the property stays for the overlay over it
    }
    EXPECT_EQ("2560x1440@59.95;auto", env.prop(mm::kMonitorModeProp));
    Output panel(&env);   // unplugged meanwhile: the session starts Nano on the panels
    panel.panels();
    EXPECT_EQ("", env.prop(mm::kMonitorModeProp));
    bool ok = true;
    EXPECT_EQ("Error: no monitor\n", cmd(panel, "list", &ok));
    EXPECT_FALSE(ok);
}

// Dual Screen (nano-144's gammaosDual(): the mode setting reads "dual"; on Linux also only while the
// session's leases work, Cap::DualScreen): a mode under 50 Hz is not listed and a try of it is
// refused, as on nano-144. Docked, and "dual" without the capability (the session stays docked), it is.
TEST(MonitorModes, DualScreenOffersNoModeUnder50Hz) {
    std::vector<DrmMode> list = modes();
    list.push_back(drm(1920, 1080, 30, 74250, 2200, 1125));   // 30 Hz
    {
        FakeEnv env;
        env.props[mm::kDisplayModeProp] = "dual";   // no capability: docked
        Output o(&env);
        o.pick("HDMI-A-1", list);
        o.lit(true);
        EXPECT_NE(std::string::npos, cmd(o, "list").find("\nmode 1920x1080@30\n"));
        o.cleanExit();
    }
    FakeEnv env;
    env.props[mm::kDisplayModeProp] = "dual";
    env.props[mm::kDualCapProp] = "1";
    Output o(&env);
    o.pick("HDMI-A-1", list);
    o.lit(true);
    const std::string listed = cmd(o, "list");
    EXPECT_EQ(std::string::npos, listed.find("1920x1080@30")) << listed;
    EXPECT_NE(std::string::npos, listed.find("\nmode 1920x1080@60\n")) << listed;
    bool ok = true;
    const std::string refused = cmd(o, "try 1920 1080 30", &ok);
    EXPECT_FALSE(ok);
    EXPECT_NE(std::string::npos, refused.find("below 50 Hz in Dual Screen")) << refused;
    o.cleanExit();
}

// Main Screen asks the session (DUAL-2, CU-DUAL-14) and answers as system_server prints.
TEST(MonitorModes, MainScreenAsksTheSession) {
    using nanolinux::actions::SessionReply;
    std::vector<std::string> asked;
    SessionReply reply;
    reply.state = SessionReply::State::Ok;
    const nanolinux::actions::SessionAsk ask = [&](const std::string& verb, int timeoutMs) {
        asked.push_back(verb);
        EXPECT_EQ(timeoutMs, mm::kMainWaitMs);
        return reply;
    };
    std::string out;
    EXPECT_TRUE(mm::mainCommand("try panel", ask, &out));
    EXPECT_EQ(out, "trial panel 15\n");
    EXPECT_EQ(nanoscreen::mainTrialSeconds(out), 15);
    EXPECT_TRUE(mm::mainCommand("keep", ask, &out));
    EXPECT_EQ(out, "ok\n");
    EXPECT_EQ(asked, std::vector<std::string>({"dual-main:try panel", "dual-main:keep"}));
    reply.state = SessionReply::State::Error;
    reply.error = "game";
    EXPECT_FALSE(mm::mainCommand("try panel game org.ppsspp.ppsspp", ask, &out));
    EXPECT_STREQ(nanoscreen::mainRefusalMessage(out), "Close the game to change the main screen");
    EXPECT_TRUE(nanoscreen::displayCallAnswered(false, out));    // refused: nothing to take back
    reply.error = "trial";
    EXPECT_FALSE(mm::mainCommand("try panel", ask, &out));
    EXPECT_STREQ(nanoscreen::mainRefusalMessage(out), "Wait a moment, then try again");
    reply.state = SessionReply::State::Unanswered;
    EXPECT_FALSE(mm::mainCommand("try panel", ask, &out));
    EXPECT_STREQ(nanoscreen::mainRefusalMessage(out), "Wait a moment, then try again");
    EXPECT_FALSE(nanoscreen::displayCallAnswered(false, out));   // the session may still make the swap: Nano reverts it
    EXPECT_FALSE(mm::mainCommand("try panel", nullptr, &out));
}

// A mode that hangs the device as it is set: the player holds the power button, and the next start must
// find the applying mark, or the same mode hangs it again. So a write is on the disk when it returns: the
// file is synced, renamed, and then its folder is synced, which puts the rename there.
TEST(MonitorModes, StoredMeansOnTheDisk) {
    char made[] = "/tmp/monitormodes-sync-XXXXXX";
    ASSERT_NE(nullptr, mkdtemp(made));
    char real[PATH_MAX];
    ASSERT_NE(nullptr, realpath(made, real));
    const std::string dir = real;
    Synced synced;
    synced.target = dir + "/monitor-modes";
    gSynced = &synced;
    const bool ok = Env::real()->writeFile(synced.target, "applying k\n");
    gSynced = nullptr;
    EXPECT_TRUE(ok);
    ASSERT_EQ(2u, synced.paths.size());
    EXPECT_NE(dir, synced.paths[0].first);   // the temporary file, before the rename
    EXPECT_FALSE(synced.paths[0].second);
    EXPECT_EQ(dir, synced.paths[1].first);
    EXPECT_TRUE(synced.paths[1].second);
    std::string text;
    EXPECT_TRUE(Env::real()->readFile(synced.target, &text));
    EXPECT_EQ("applying k\n", text);
    unlink(synced.target.c_str());
    rmdir(dir.c_str());
}

// Dual Screen with the built-in screen as the main one, the monitor still plugged in: Forget Monitor
// Resolutions there does not blank the screens for a mode Nano is not showing. Back on the monitor, the
// pick has it.
TEST(MonitorModes, ForgetOnThePanelsBesideAMonitorDoesNotSplashAgain) {
    FakeEnv env;
    env.files[mm::edidPath("HDMI-A-1")] = edid();
    env.files[mm::statusPath("HDMI-A-1")] = "connected\n";
    Output o(&env);
    o.pick("HDMI-A-1", modes());
    o.lit(true);
    int picked = -1;
    tryWithResplash(o, "1280 720 60", &picked);
    EXPECT_EQ("kept 1280x720@60\n", cmd(o, "keep"));
    EXPECT_FALSE(o.tick());
    o.panels();
    EXPECT_EQ("forgot 1 monitor\n", cmd(o, "forget"));
    EXPECT_FALSE(o.tick());
    EXPECT_EQ(0, o.pick("HDMI-A-1", modes()));
    o.lit(true);
    EXPECT_EQ("2560x1440@59.95;auto", env.prop(mm::kMonitorModeProp));
    // A monitor that is named and did not light is still tried again.
    o.lit(false);
    EXPECT_EQ("auto 2560x1440@59.95;auto\n", cmd(o, "auto"));
    EXPECT_TRUE(o.tick());
    o.cleanExit();
}
