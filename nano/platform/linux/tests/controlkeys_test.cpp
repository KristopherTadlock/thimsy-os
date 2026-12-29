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

// The control keys (ControlKeys.h) on a scratch property store.

#include "ControlKeys.h"

#include <string.h>

#include <set>
#include <string>
#include <vector>

#include <cutils/properties.h>

#include "compat_test_util.h"

using namespace nanolinux::controlkeys;

namespace {

std::string get(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

class ControlKeysTest : public ::testing::Test {
 protected:
    void SetUp() override {
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir)));
        Handlers h;
        h.sessionRequest = [this](const std::string& v) { requests.push_back(v); };
        h.launch = [this](const LaunchRequest& r) { launches.push_back(r); };
        h.runHook = [this](const std::string& a) { hooks.push_back(a); };
        h.nowMs = [this]() { return now; };
        install(h);
    }
    void TearDown() override { uninstall(); }

    compat_test::ScratchDir dir;
    std::vector<std::string> requests, hooks;
    std::vector<LaunchRequest> launches;
    long long now = 1000;
};

}  // namespace

TEST(ControlKeysTable, RowsAreWellFormed) {
    const std::set<std::string> verbs = {"sleep", "poweroff", "reboot", "quit-game", "scrape", "restart-nano"};
    std::set<std::string> seen;
    for (size_t i = 0; i < kControlRowCount; i++) {
        const Row& r = kControlRows[i];
        EXPECT_GT(strlen(r.key), 0u);
        EXPECT_TRUE(seen.insert(std::string(r.key) + "=" + r.value).second) << r.key;
        if (r.action == Action::Session) {
            EXPECT_TRUE(verbs.count(r.arg) == 1) << r.arg;
        } else if (r.action == Action::Hook) {
            EXPECT_GT(strlen(r.arg), 0u);
        } else {
            EXPECT_STREQ(r.arg, "");
        }
    }
}

TEST(ControlKeysRequest, Sequence) {
    EXPECT_EQ(nextRequest("", "sleep"), std::string("1:sleep"));
    EXPECT_EQ(nextRequest("41:restart-nano", "sleep"), std::string("42:sleep"));
    EXPECT_EQ(nextRequest("sleep", "sleep"), std::string("1:sleep"));
    EXPECT_EQ(nextRequest("7", "scrape"), std::string("1:scrape"));
}

TEST_F(ControlKeysTest, DosleepRequestsSleepAndResets) {
    property_set("sys.gammaos.nano.dosleep", "1");
    ASSERT_EQ(requests.size(), 1u);
    EXPECT_EQ(requests[0], std::string("sleep"));
    EXPECT_EQ(get("sys.gammaos.nano.dosleep"), std::string("0"));
    property_set("sys.gammaos.nano.dosleep", "0");   // Nano's own clear on wake
    EXPECT_EQ(requests.size(), 1u);
}

// W40-D7d (CU-W40-D7-4, controlkeys.d/dock-wake.inc): Nano's wake from its home's own sleep loop
// ends the session's docked doze, its request "wake"; the reset stays.
TEST_F(ControlKeysTest, DowakeAsksTheSessionToWakeAndResets) {
    property_set("sys.gammaos.nano.dowake", "1");
    EXPECT_EQ(requests, (std::vector<std::string>{"wake"}));
    EXPECT_EQ(get("sys.gammaos.nano.dowake"), std::string("0"));
    property_set("sys.gammaos.nano.dowake", "0");
    EXPECT_EQ(requests.size(), 1u);
}

// S-4b (CU-SEAM-SYS, controlkeys.d/sys.inc): the hook's fixedperf actions write sysfs as root, so
// they are the session's perf:fixed-on and perf:fixed-off, not a hook Nano runs. kControlRows itself
// keeps its Hook rows; the fragment replaces them.
TEST_F(ControlKeysTest, FixedperfIsASessionRequest) {
    property_set("sys.gammaos.nano.fixedperf", "1");
    property_set("sys.gammaos.nano.fixedperf", "0");
    std::vector<std::string> want = {"perf:fixed-on", "perf:fixed-off"};
    EXPECT_EQ(requests, want);
    EXPECT_TRUE(hooks.empty());
    EXPECT_EQ(get("sys.gammaos.nano.fixedperf"), std::string("0"));   // the store keeps the write
}

// S-4 (CU-SEAM-SYS): a write of the user's performance mode applies it, as Android's vendor governor
// trigger does; a value the trigger ignores is only kept.
TEST_F(ControlKeysTest, PerformanceModeWritesArePerfRequests) {
    property_set("persist.gammaos.performance_mode", "max");
    property_set("persist.gammaos.performance_mode", "powersave");
    property_set("persist.gammaos.performance_mode", "stock");
    property_set("persist.gammaos.performance_mode", "turbo");
    std::vector<std::string> want = {"perf:max", "perf:powersave", "perf:stock"};
    EXPECT_EQ(requests, want);
    EXPECT_EQ(refusedCount(), 0u);
    EXPECT_TRUE(hooks.empty());
    EXPECT_EQ(get("persist.gammaos.performance_mode"), std::string("turbo"));
}

TEST_F(ControlKeysTest, LaunchHandshakeIsOneRequest) {
    property_set("sys.gammaos.nano.launch_app", "org.libretro.RetroArch");
    property_set("sys.gammaos.nano.launch_core", "snes9x");
    property_set("sys.gammaos.nano.launch_rom", "/storage/1234-ABCD/snes/a.sfc");
    property_set("sys.gammaos.nano.do_launch", "1");
    property_set("service.bootanim.nano_retroarch", "1");   // the same launch
    ASSERT_EQ(launches.size(), 1u);
    EXPECT_EQ(launches[0].trigger, std::string("sys.gammaos.nano.do_launch"));
    EXPECT_EQ(launches[0].keys["sys.gammaos.nano.launch_core"], std::string("snes9x"));
    EXPECT_EQ(launches[0].keys["sys.gammaos.nano.launch_rom"], std::string("/storage/1234-ABCD/snes/a.sfc"));
    now += 5000;   // later, the same keys again: a new launch
    property_set("sys.gammaos.nano.do_launch", "1");
    EXPECT_EQ(launches.size(), 2u);
    property_set("sys.gammaos.nano.launch_rom", "/storage/1234-ABCD/snes/b.sfc");
    property_set("service.bootanim.nano_retroarch", "1");   // different keys: a new launch at once
    EXPECT_EQ(launches.size(), 3u);
    property_set("sys.gammaos.nano.do_launch", "0");
    EXPECT_EQ(launches.size(), 3u);
}

TEST_F(ControlKeysTest, SetLaunchHandlerReplacesOnlyTheLaunch) {
    std::vector<std::string> other;
    setLaunchHandler([&](const LaunchRequest& r) { other.push_back(r.trigger); });
    property_set("sys.gammaos.nano.do_launch", "1");
    EXPECT_TRUE(launches.empty());
    EXPECT_EQ(other, (std::vector<std::string>{"sys.gammaos.nano.do_launch"}));
    property_set("sys.gammaos.nano.dosleep", "1");
    EXPECT_EQ(requests, (std::vector<std::string>{"sleep"}));  // the other handlers stay
    setLaunchHandler(nullptr);   // the default: a log line
    now += 5000;
    property_set("service.bootanim.nano_retroarch", "1");
    EXPECT_EQ(other.size(), 1u);
    EXPECT_TRUE(launches.empty());
}

TEST_F(ControlKeysTest, FirstFrameOnce) {
    property_set("sys.gammaos.nano.drm_active", "0");
    EXPECT_EQ(get("sys.thimsy.nano.first_frame"), std::string());
    property_set("sys.gammaos.nano.drm_active", "1");
    EXPECT_EQ(get("sys.thimsy.nano.first_frame"), std::string("1"));
    EXPECT_EQ(get("sys.boot_completed"), std::string("1"));
    property_set("sys.thimsy.nano.first_frame", "0");
    property_set("sys.gammaos.nano.drm_active", "1");   // re-acquired after a game: not a first frame
    EXPECT_EQ(get("sys.thimsy.nano.first_frame"), std::string("0"));
}

TEST_F(ControlKeysTest, AndroidOnlyKeysAreRefusedOnce) {
    property_set("ctl.start", "bootanim");
    property_set("ctl.start", "bootanim");
    property_set("ctl.restart", "nano-typec-guard");
    EXPECT_EQ(refusedCount(), 2u);
    EXPECT_EQ(get("ctl.start"), std::string("bootanim"));   // still stored
    property_set("sys.gammaos.nano.restart", "0");     // a clear is not a message
    EXPECT_EQ(refusedCount(), 2u);
    property_set("sys.gammaos.nano.restart", "1");
    EXPECT_EQ(refusedCount(), 3u);
    EXPECT_TRUE(requests.empty() && launches.empty() && hooks.empty());
}

TEST_F(ControlKeysTest, TheSetupWizardTriggerIsRefusedOnce) {
    // parity-01: Android's setup.sh trigger starts nothing on Linux; the store keeps the value.
    property_set("persist.gammaos.setupwizard_run", "1");
    property_set("persist.gammaos.setupwizard_run", "1");
    EXPECT_EQ(refusedCount(), 1u);
    EXPECT_EQ(get("persist.gammaos.setupwizard_run"), std::string("1"));
    EXPECT_TRUE(requests.empty() && launches.empty() && hooks.empty());
}

TEST_F(ControlKeysTest, TheSummonKeysAreAccepted) {
    // OVERLAY-NANO (controlkeys.d/overlay.inc): padd mirrors them and nano --overlay reads them, so
    // they are neither refused nor acted on.
    property_set("sys.gammaos.nano.show_overlay", "1");
    property_set("sys.gammaos.nano.qs_summon", "1");
    EXPECT_EQ(refusedCount(), 0u);
    EXPECT_EQ(get("sys.gammaos.nano.qs_summon"), std::string("1"));   // stored, as every write
    EXPECT_TRUE(requests.empty() && launches.empty() && hooks.empty());
}

TEST_F(ControlKeysTest, NanoActionRebootAndShutdownAreRequests) {
    // NanoMenu::prepareShutdown ends in nano_action=<action>: the menu's Reboot and Power Off,
    // the PS3 quick actions, the power-hold and the DRM-sleep timeout.
    property_set("service.bootanim.nano_action", "shutdown");
    property_set("service.bootanim.nano_action", "reboot");
    std::vector<std::string> want = {"poweroff", "reboot"};
    EXPECT_EQ(requests, want);
    EXPECT_EQ(refusedCount(), 0u);
    // Android and recovery have no Linux counterpart.
    property_set("service.bootanim.nano_action", "android");
    property_set("service.bootanim.nano_action", "recovery");
    EXPECT_EQ(refusedCount(), 1u);
    EXPECT_EQ(requests, want);
    EXPECT_TRUE(launches.empty() && hooks.empty());
}

TEST_F(ControlKeysTest, NanoActionSafeModeIsTheSessionsSafeMode) {
    // The legacy power screen's Safe Mode writes the key itself (CU-W40-C8-4).
    property_set("service.bootanim.nano_action", "safemode");
    EXPECT_EQ(requests, (std::vector<std::string>{"reboot:safe"}));
    EXPECT_EQ(refusedCount(), 0u);
}

TEST_F(ControlKeysTest, DefaultSessionRequestWritesTheKey) {
    uninstall();
    Handlers h;
    h.runHook = [this](const std::string& a) { hooks.push_back(a); };
    install(h);
    property_set("sys.gammaos.nano.dosleep", "1");
    EXPECT_EQ(get("sys.thimsy.session.request"), std::string("1:sleep"));
    property_set("sys.gammaos.nano.dosleep", "1");
    EXPECT_EQ(get("sys.thimsy.session.request"), std::string("2:sleep"));
    // The default launcher only logs.
    property_set("sys.gammaos.nano.do_launch", "1");
}

// The session was still waking the device (Wi-Fi comes back) when the player started a game: the launch
// was written over the performance mode asked back at the wake, and the game ran on the sleep's clocks.
TEST_F(ControlKeysTest, ALaunchKeepsWhatTheSessionHasNotReadYet) {
    uninstall();
    install(Handlers());
    property_set("sys.thimsy.session.request", "13:sleep");
    property_set("sys.thimsy.session.taken", "13");
    sessionRequest("wake");
    EXPECT_EQ(get("sys.thimsy.session.request"), "14:wake");
    sessionRequest("perf:stock");
    EXPECT_EQ(get("sys.thimsy.session.request"), "14:wake\n15:perf:stock");
    sessionRequest("perf:stock");   // Nano's exit for the launch asks for the mode once more
    sessionRequest("launch");
    EXPECT_EQ(get("sys.thimsy.session.request"), "14:wake\n16:perf:stock\n17:launch");
    property_set("sys.thimsy.session.taken", "17");
    sessionRequest("volume:40");
    EXPECT_EQ(get("sys.thimsy.session.request"), "18:volume:40");
}

// Only what the new request replaces is left out.
TEST(ControlKeysRequest, ANewerValueReplacesTheOlder) {
    // The slider dragged while a card mounts: the last level alone.
    EXPECT_EQ(requestValue("4:perf:fixed-off\n5:volume:30", "3", "volume:40"), "4:perf:fixed-off\n6:volume:40");
    // A game's fixed mode and the user's mode are two settings.
    EXPECT_EQ(requestValue("4:perf:max", "3", "perf:fixed-off"), "4:perf:max\n5:perf:fixed-off");
    EXPECT_EQ(requestValue("4:perf:max", "3", "perf:stock"), "5:perf:stock");
    // Power pressed twice while the session was busy: it must not sleep after the wake.
    EXPECT_EQ(requestValue("4:perf:powersave\n5:sleep", "3", "wake"), "4:perf:powersave\n6:wake");
    // Two drives are two requests.
    EXPECT_EQ(requestValue("4:eject:AAAA-0001", "3", "eject:BBBB-0002"), "4:eject:AAAA-0001\n5:eject:BBBB-0002");
}

TEST(ControlKeysRequest, WhatWasReadIsNotAskedAgain) {
    EXPECT_EQ(requestValue("4:launch\n5:perf:max", "4", "volume:40"), "5:perf:max\n6:volume:40");
    // The one read last is no longer in the key: a newer volume replaced it.
    EXPECT_EQ(requestValue("4:launch\n6:volume:40", "5", "perf:max"), "6:volume:40\n7:perf:max");
    // A request written by hand has no number: it is not repeated, and the numbers begin again after it.
    EXPECT_EQ(requestValue("pad-shell", "12", "launch"), "1:launch");
    EXPECT_EQ(requestValue("1:perf:max", "12", "launch"), "1:perf:max\n2:launch");
    // A session that does not say what it read gets one request, as before.
    EXPECT_EQ(requestValue("4:perf:max", "", "launch"), "5:launch");
}

TEST(ControlKeysRequest, TheOldestGoWhenTheStoreHasNoRoom) {
    const std::string drive = "take-ownership:0b1c2d3e-0000-4000-8000-00000000abcd";   // 51 bytes
    EXPECT_EQ(requestValue("4:" + drive + "\n5:perf:max", "3", "eject:0b1c2d3e-0000-4000-8000-00000000abcd"),
              "5:perf:max\n6:eject:0b1c2d3e-0000-4000-8000-00000000abcd");
}
