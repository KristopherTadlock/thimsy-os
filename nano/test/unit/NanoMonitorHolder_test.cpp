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

// NanoMonitorHolder: nano-144's `cmd display gammaos-monitor-mode` verbs, its applying markers and
// sys.gammaos.display.monitor_mode, over a fake platform whose monitor switches when the test says.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "NanoMonitorHolder.h"

using namespace android;
using monhold::Holder;
using monhold::Monitor;
using monpolicy::Mode;

namespace {

const std::string kKey(64, 'a');

class FakePlatform : public monhold::Platform {
 public:
    std::atomic<int64_t> now{100000};
    std::mutex mu;
    std::string store;
    std::vector<std::string> published;
    std::atomic<int> applies{0};
    bool uhdOn = false;
    std::atomic<bool> full{false};   // the store cannot be written

    int64_t nowMs() override { return now.load(); }
    std::string readStore() override {
        std::lock_guard<std::mutex> lk(mu);
        return store;
    }
    bool writeStore(const std::string& text) override {
        if (full) return false;
        std::lock_guard<std::mutex> lk(mu);
        store = text;
        return true;
    }
    void publish(const std::string& value) override {
        std::lock_guard<std::mutex> lk(mu);
        published.push_back(value);
    }
    void apply() override { applies++; }
    bool uhd() override { return uhdOn; }
    bool dual() override { return false; }

    std::string stored() {
        std::lock_guard<std::mutex> lk(mu);
        return store;
    }
};

Mode mode(int w, int h, float hz) {
    Mode m;
    m.width = w;
    m.height = h;
    m.hz = hz;
    return m;
}

// A 1440p monitor that also runs 1080p and 720p; it connected at 1440p 60. Its EDID isn't its own
// (no native size), so Auto is the plain rule's; NativeStep has the native one.
Monitor monitor(const std::string& key) {
    Monitor m;
    m.uniqueId = "HDMI-A-1:" + (key.empty() ? std::string("edid") : key);
    m.key = key;
    m.modes = {mode(2560, 1440, 60), mode(2560, 1440, 144), mode(1920, 1080, 60), mode(1920, 1080, 120),
               mode(1280, 720, 60)};
    m.atConnect = 0;
    return m;
}

std::string run(Holder& h, const std::string& args, int* status = nullptr) {
    int s = -1;
    std::string out = h.command(args, &s);
    if (status != nullptr) *status = s;
    return out;
}

// Runs `try ARGS` on another thread, as Nano's worker does; when the Holder asks for a mode, the
// monitor switches to the held one if switchTo is true.
std::string tryOn(Holder& h, FakePlatform& p, const std::string& args, bool switchTo, int* status) {
    const int before = p.applies.load();
    std::string out;
    std::thread t([&] { out = h.command("try " + args, status); });
    if (switchTo) {
        while (p.applies.load() == before) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        h.activeChanged(h.heldIndex());
    } else {
        // The monitor stays where it was; the verify is due at VERIFY_MS.
        while (p.applies.load() == before) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        p.now += monpolicy::kVerifyMs;
        h.tick();
    }
    t.join();
    return out;
}

}  // namespace

TEST(NanoMonitorHolder, NoMonitor) {
    FakePlatform p;
    Holder h(&p);
    h.start(true);
    int status = -1;
    EXPECT_EQ("Error: no monitor\n", run(h, "list", &status));
    EXPECT_EQ(1, status);
    EXPECT_EQ("Error: no monitor\n", run(h, "auto", &status));
    EXPECT_EQ("no trial\n", run(h, "revert", &status));
    EXPECT_EQ(0, status);
    EXPECT_EQ("Error: no trial is running\n", run(h, "keep", &status));
    EXPECT_EQ(1, status);
    EXPECT_EQ("forgot 0 monitors\n", run(h, "forget", &status));
    EXPECT_EQ(0, status);
    EXPECT_EQ(-1, h.heldIndex());
    EXPECT_EQ("", h.propValue());
}

TEST(NanoMonitorHolder, Usage) {
    FakePlatform p;
    Holder h(&p);
    h.start(true);
    int status = -1;
    EXPECT_EQ("Error: try takes a width, a height and a refresh rate, e.g. try 2560 1440 60\n",
              run(h, "try 2560 1440", &status));
    EXPECT_EQ(1, status);
    EXPECT_EQ(
        "Error: gammaos-monitor-mode takes list, try WIDTH HEIGHT REFRESH-RATE, keep, revert, auto or forget\n",
        run(h, "", &status));
    EXPECT_EQ(1, status);
    EXPECT_EQ(
        "Error: gammaos-monitor-mode takes list, try WIDTH HEIGHT REFRESH-RATE, keep, revert, auto or forget\n",
        run(h, "sideways", &status));
}

TEST(NanoMonitorHolder, ConnectHoldsAuto) {
    FakePlatform p;
    Holder h(&p);
    h.start(true);
    h.connected(monitor(kKey));
    EXPECT_EQ(2, h.heldIndex());   // the 1080p cap at 60 Hz
    EXPECT_EQ("1920x1080@60;auto", h.propValue());
    h.activeChanged(2);
    int status = -1;
    EXPECT_EQ("monitor HDMI-A-1:" + kKey + "\nkey " + kKey +
                  "\nheld 1920x1080@60 auto\nactive 1920x1080@60\nauto 1920x1080@60\nnative none\n"
                  "nativeauto on\nstored none\nrevert 1920x1080@60\ntrial none\nmode 2560x1440@144\nmode 2560x1440@60\nmode 1920x1080@120\n"
                  "mode 1920x1080@60\nmode 1280x720@60\n",
              run(h, "list", &status));
    EXPECT_EQ(0, status);
    h.removed();
    EXPECT_EQ("", h.propValue());
    EXPECT_EQ(-1, h.heldIndex());
}

TEST(NanoMonitorHolder, TryAndKeep) {
    FakePlatform p;
    Holder h(&p);
    h.start(true);
    h.connected(monitor(kKey));
    h.activeChanged(h.heldIndex());
    int status = -1;
    EXPECT_EQ("trial 1280x720@60 15 1920x1080@60\n", tryOn(h, p, "1280 720 60", true, &status));
    EXPECT_EQ(0, status);
    EXPECT_EQ("1280x720@60;trial", h.propValue());
    EXPECT_EQ("kept 1280x720@60\n", run(h, "keep", &status));
    EXPECT_EQ(0, status);
    EXPECT_EQ("1280x720@60;user", h.propValue());
    EXPECT_EQ("mode " + kKey + " 1280x720@60\n", p.stored());

    // Stored: the next connect holds it, and marks it as applying until it has run APPLYING_MS.
    Holder again(&p);
    again.start(true);
    again.connected(monitor(kKey));
    EXPECT_EQ(4, again.heldIndex());
    EXPECT_EQ("mode " + kKey + " 1280x720@60\napplying " + kKey + "\n", p.stored());
    again.activeChanged(4);
    p.now += monpolicy::kApplyingMs;
    again.tick();
    EXPECT_EQ("mode " + kKey + " 1280x720@60\n", p.stored());
}

TEST(NanoMonitorHolder, RefusedAndReverted) {
    FakePlatform p;
    Holder h(&p);
    h.start(true);
    h.connected(monitor(kKey));
    h.activeChanged(h.heldIndex());
    int status = -1;
    const std::string refused = run(h, "try 3840 2160 60", &status);
    EXPECT_EQ(1, status);
    EXPECT_EQ(0u, refused.find("Error: 3840x2160@60: ")) << refused;
    EXPECT_EQ("trial 1920x1080@120 15 1920x1080@60\n", tryOn(h, p, "1920 1080 120", true, &status));
    EXPECT_EQ("reverted to 1920x1080@60;auto\n", run(h, "revert", &status));
    EXPECT_EQ(0, status);
    EXPECT_EQ("", p.stored());
    EXPECT_EQ("no trial\n", run(h, "revert", &status));
}

TEST(NanoMonitorHolder, TrialThatNeverSwitches) {
    FakePlatform p;
    Holder h(&p);
    h.start(true);
    h.connected(monitor(kKey));
    h.activeChanged(h.heldIndex());
    int status = -1;
    EXPECT_EQ("Error: the monitor didn't switch to 1280x720@60 within 3 s; back at 1920x1080@60;auto\n",
              tryOn(h, p, "1280 720 60", false, &status));
    EXPECT_EQ(1, status);
    EXPECT_EQ("1920x1080@60;auto", h.propValue());
}

TEST(NanoMonitorHolder, TrialTimesOut) {
    FakePlatform p;
    Holder h(&p);
    h.start(true);
    h.connected(monitor(kKey));
    h.activeChanged(h.heldIndex());
    int status = -1;
    tryOn(h, p, "1280 720 60", true, &status);
    p.now += monpolicy::kTrialMs;
    h.tick();
    EXPECT_EQ("1920x1080@60;auto", h.propValue());
    EXPECT_EQ("Error: no trial is running\n", run(h, "keep", &status));
}

TEST(NanoMonitorHolder, KeylessKeepLastsUntilUnplugged) {
    FakePlatform p;
    Holder h(&p);
    h.start(true);
    h.connected(monitor(""));
    h.activeChanged(h.heldIndex());
    int status = -1;
    tryOn(h, p, "1280 720 60", true, &status);
    EXPECT_EQ("kept 1280x720@60 until unplugged\n", run(h, "keep", &status));
    EXPECT_EQ("", p.stored());
    EXPECT_EQ(4, h.heldIndex());
    h.removed();
    h.connected(monitor(""));
    EXPECT_EQ(2, h.heldIndex());
}

TEST(NanoMonitorHolder, AutoAndForget) {
    FakePlatform p;
    p.store = "mode " + kKey + " 1280x720@60\nmode " + std::string(64, 'b') + " 1920x1080@60\n";
    Holder h(&p);
    h.start(true);
    h.connected(monitor(kKey));
    h.activeChanged(h.heldIndex());
    int status = -1;
    EXPECT_EQ("auto 1920x1080@60;auto\n", run(h, "auto", &status));
    EXPECT_EQ("mode " + std::string(64, 'b') + " 1920x1080@60\n", p.stored());
    EXPECT_EQ("forgot 1 monitor\n", run(h, "forget", &status));
    EXPECT_EQ("", p.stored());
}

TEST(NanoMonitorHolder, CrashDropsAStoredModeThatWasApplying) {
    FakePlatform p;
    p.store = "mode " + kKey + " 1280x720@60\napplying " + kKey + "\n";
    Holder h(&p);
    h.start(false);
    EXPECT_EQ("nonative " + kKey + "\n", p.stored());
    h.connected(monitor(kKey));
    // Auto without the native step; stored none.
    EXPECT_EQ(2, h.heldIndex());

    FakePlatform clean;
    clean.store = "mode " + kKey + " 1280x720@60\napplying " + kKey + "\n";
    Holder kept(&clean);
    kept.start(true);
    EXPECT_EQ("mode " + kKey + " 1280x720@60\n", clean.stored());
}

TEST(NanoMonitorHolder, NativeStep) {
    FakePlatform p;
    Holder h(&p);
    h.start(true);
    Monitor m = monitor(kKey);
    m.nativeWidth = 2560;
    m.nativeHeight = 1440;
    h.connected(m);
    // Auto takes the EDID's native size, and marks it as applying until it has held APPLYING_MS.
    EXPECT_EQ(0, h.heldIndex());
    EXPECT_EQ("2560x1440@60;auto", h.propValue());
    EXPECT_EQ("applying " + kKey + "\n", p.stored());
    h.activeChanged(0);
    p.now += monpolicy::kApplyingMs - 1;
    h.tick();
    EXPECT_EQ("applying " + kKey + "\n", p.stored());
    p.now += 1;
    h.tick();
    EXPECT_EQ("", p.stored());

    // A crash before it got through: the next start drops it and Auto skips the native step.
    h.removed();
    p.store = "applying " + kKey + "\n";
    Holder next(&p);
    next.start(false);
    next.connected(m);
    EXPECT_EQ(2, next.heldIndex());
    int status = -1;
    EXPECT_NE(std::string::npos, run(next, "list", &status).find("\nnativeauto off\n"));
}

// A 1366 x 768 TV that takes 1080p too: Auto runs it at its own size, under the applying marker as every
// native pick; a kept mode wins.
TEST(NanoMonitorHolder, A768pPanelRunsAtItsOwnSize) {
    FakePlatform p;
    Holder h(&p);
    h.start(true);
    Monitor m = monitor(kKey);
    m.modes = {mode(1920, 1080, 60), mode(1366, 768, 59.79f), mode(1280, 720, 60)};
    m.atConnect = 1;
    m.nativeWidth = 1366;
    m.nativeHeight = 768;
    h.connected(m);
    EXPECT_EQ(1, h.heldIndex());
    EXPECT_EQ("1366x768@59.79;auto", h.propValue());
    EXPECT_EQ("applying " + kKey + "\n", p.stored());

    // A crash before it got through: 1080p from then on.
    Holder next(&p);
    next.start(false);
    next.connected(m);
    EXPECT_EQ(0, next.heldIndex());
    next.activeChanged(next.heldIndex());
    int status = -1;
    // The list names the TV's own size, for Output Resolution to offer it; tried and kept, it is back.
    EXPECT_NE(std::string::npos, run(next, "list", &status).find("\nnative 1366x768\nnativeauto off\n"));
    EXPECT_EQ("trial 1366x768@59.79 15 1920x1080@60\n", tryOn(next, p, "1366 768 59.79", true, &status));
    EXPECT_EQ("kept 1366x768@59.79\n", run(next, "keep", &status));
    EXPECT_EQ("1366x768@59.79;user", next.propValue());

    FakePlatform kept;
    kept.store = "mode " + kKey + " 1280x720@60\n";
    Holder user(&kept);
    user.start(true);
    user.connected(m);
    EXPECT_EQ("1280x720@60;user", user.propValue());
}

// The store cannot be written (a full card): the verbs that change a stored mode say so and change nothing,
// as the next Nano reads the old store.
TEST(NanoMonitorHolder, AStoreThatCannotBeWritten) {
    FakePlatform p;
    p.store = "mode " + kKey + " 1280x720@60\n";
    Holder h(&p);
    h.start(true);
    h.connected(monitor(kKey));
    h.activeChanged(h.heldIndex());
    p.now += monpolicy::kApplyingMs;
    h.tick();
    p.full = true;
    int status = -1;
    EXPECT_EQ("trial 1920x1080@120 15 1280x720@60\n", tryOn(h, p, "1920 1080 120", true, &status));
    EXPECT_EQ("Error: 1920x1080@120 could not be saved; back at 1280x720@60;user\n", run(h, "keep", &status));
    EXPECT_EQ(1, status);
    EXPECT_EQ(4, h.heldIndex());
    EXPECT_EQ("Error: the change could not be saved; still at 1280x720@60;user\n", run(h, "auto", &status));
    EXPECT_EQ(1, status);
    EXPECT_EQ(4, h.heldIndex());
    EXPECT_EQ("Error: the change could not be saved\n", run(h, "forget", &status));
    EXPECT_EQ(1, status);
    EXPECT_EQ("1280x720@60;user", h.propValue());
    EXPECT_EQ("mode " + kKey + " 1280x720@60\n", p.stored());
    // Room again: Auto goes through.
    p.full = false;
    EXPECT_EQ("auto 1920x1080@60;auto\n", run(h, "auto", &status));
    EXPECT_EQ("", p.stored());
}

// A crash on a full card: start() drops the mode in memory, but the file keeps it, and a Nano that starts
// after a clean end would hold it again. Forget says that it could not be saved.
TEST(NanoMonitorHolder, ForgetAfterACrashOnAFullCard) {
    const std::string left = "mode " + kKey + " 1280x720@60\napplying " + kKey + "\n";
    FakePlatform p;
    p.store = left;
    p.full = true;
    Holder h(&p);
    h.start(false);
    h.connected(monitor(kKey));
    int status = -1;
    EXPECT_EQ("Error: the change could not be saved\n", run(h, "forget", &status));
    EXPECT_EQ(1, status);
    EXPECT_EQ(left, p.stored());
    // Room again: Forget goes through, and Auto still skips the native step.
    p.full = false;
    EXPECT_EQ("forgot 0 monitors\n", run(h, "forget", &status));
    EXPECT_EQ(0, status);
    EXPECT_EQ("nonative " + kKey + "\n", p.stored());
}
