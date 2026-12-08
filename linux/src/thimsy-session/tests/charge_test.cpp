// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Charge module (modules/Charge.h; CU-CHARGE-SCREEN) through a ModuleHost with a fake Services
// that holds Nano as the session does (launchReady at once, Nano not having started) and keeps each
// child's exit callback, so a test ends the charge screen as thimsy-charge would: Power held (exit
// 0), the charger out 10 s (exit 3), a crash. Also its command line from device.json.
#include <signal.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "modules/Charge.h"
#include "session_power_fakes.h"

using namespace thimsy;
using namespace thimsy::session;

namespace {

const char kDevice[] =
    "{\"panel\":{\"width\":480,\"height\":640,\"rotation\":90},"
    "\"power\":{\"key\":{\"match\":{\"name\":\"rk805 pwrkey\"},\"code\":\"KEY_POWER\"}}}";

int exitStatus(int code) { return (code & 0xff) << 8; }

class ChargeServices : public power_test::FakeServices {
 public:
    explicit ChargeServices(const std::string& deviceJson) : FakeServices(deviceJson) {}

    pid_t spawn(SpawnSpec spec, ExitFn onExit) override {
        spawned.push_back(spec);
        if (nextPid <= 0) return -1;
        exits[nextPid] = onExit;
        return nextPid++;
    }
    // As Session::holdNanoForLaunch before Nano's first start: the supervisor begins the launch at
    // once, so the module hears onLaunchReady before the call returns.
    std::string holdNanoForLaunch() override {
        ++holds;
        if (!refuse.empty()) return refuse;
        held = true;
        if (host) host->launchReady();
        return "";
    }
    void cancelLaunch() override { held = false; }
    void launchEnded() override {
        ++ended;
        held = false;
    }

    ModuleHost* host = nullptr;
    std::map<pid_t, ExitFn> exits;
    std::string refuse;
    bool held = false;
    int holds = 0;
    int ended = 0;
};

struct ChargeRig {
    explicit ChargeRig(const std::string& deviceJson = kDevice) : services(deviceJson) {
        std::vector<std::unique_ptr<Module>> mods;
        mods.push_back(makeChargeModule());
        host.reset(new ModuleHost(std::move(mods)));
        services.host = host.get();
    }
    void chargerBoot() { services.store().set(kKeyBootReason, "charger"); }
    void start() { host->start(services); }
    void exit(pid_t pid, int status) {
        auto it = services.exits.find(pid);
        ASSERT_TRUE(it != services.exits.end());
        it->second(pid, status);
    }
    std::string state() { return services.store().get(kKeyChargeState); }

    ChargeServices services;
    std::unique_ptr<ModuleHost> host;
};

}  // namespace

TEST(Charge, AnyOtherBootDoesNothing) {
    ChargeRig r;
    r.start();
    EXPECT_EQ(r.services.holds, 0);
    EXPECT_TRUE(r.services.spawned.empty());
    EXPECT_EQ(r.state(), "");
    EXPECT_EQ(r.host->nextDeadline(), kNever);   // no timer: nothing more runs
    ChargeRig r2;
    r2.services.store().set(kKeyBootReason, "alarm");
    r2.start();
    EXPECT_EQ(r2.services.holds, 0);
}

TEST(Charge, AChargerBootHoldsNanoAndStartsTheScreen) {
    ChargeRig r;
    r.chargerBoot();
    r.start();
    EXPECT_EQ(r.services.holds, 1);
    EXPECT_TRUE(r.services.held);
    ASSERT_EQ(r.services.spawned.size(), 1u);
    const std::vector<std::string> want = {r.services.tool(kChargeTool), "--rotation", "90", "--power-key",
                                           "rk805 pwrkey"};
    EXPECT_EQ(r.services.spawned[0].argv, want);
    EXPECT_EQ(r.services.spawned[0].logFile.substr(r.services.spawned[0].logFile.size() - 26),
              "/run/thimsy/log/charge.log");
    EXPECT_EQ(r.state(), "charging");
    EXPECT_EQ(r.services.read(kChargePidFile), "700\n");
    EXPECT_EQ(r.services.ended, 0);
    EXPECT_TRUE(r.services.logged("charge screen started (700)"));
}

TEST(Charge, PowerHeldStartsNano) {
    ChargeRig r;
    r.chargerBoot();
    r.start();
    r.exit(700, exitStatus(kChargeExitBoot));
    EXPECT_EQ(r.services.ended, 1);
    EXPECT_FALSE(r.services.held);
    EXPECT_EQ(r.state(), "boot");
    EXPECT_FALSE(r.services.exists(kChargePidFile));
    EXPECT_TRUE(r.services.requests.empty());
    EXPECT_TRUE(r.services.logged("charge screen over (Power held): starting Nano"));
}

TEST(Charge, TheChargerOutPowersOffWithNanoStillHeld) {
    ChargeRig r;
    r.chargerBoot();
    r.start();
    r.exit(700, exitStatus(kChargeExitPowerOff));
    EXPECT_EQ(r.services.requests, std::vector<std::string>{"poweroff"});
    EXPECT_EQ(r.services.ended, 0);
    EXPECT_TRUE(r.services.held);
    EXPECT_EQ(r.state(), "poweroff");
    EXPECT_FALSE(r.services.exists(kChargePidFile));
}

TEST(Charge, AScreenThatFailsOrDiesBootsOn) {
    ChargeRig r;
    r.chargerBoot();
    r.start();
    r.exit(700, exitStatus(1));   // no display, no power key
    EXPECT_EQ(r.services.ended, 1);
    EXPECT_EQ(r.state(), "boot");
    EXPECT_TRUE(r.services.logged("thimsy-charge exited 1"));

    ChargeRig r2;
    r2.chargerBoot();
    r2.start();
    r2.exit(700, SIGSEGV);   // killed by a signal
    EXPECT_EQ(r2.services.ended, 1);
    EXPECT_TRUE(r2.services.requests.empty());
    EXPECT_TRUE(r2.services.logged("thimsy-charge died"));
}

TEST(Charge, AScreenThatCannotStartBootsOn) {
    ChargeRig r;
    r.services.nextPid = -1;
    r.chargerBoot();
    r.start();
    EXPECT_EQ(r.services.holds, 1);
    // Not inside start(): the session's supervisor has not started yet (it would spawn Nano too
    // early, and then a second one). The launch ends from the loop's first tick.
    EXPECT_EQ(r.services.ended, 0);
    EXPECT_TRUE(r.services.held);
    r.host->tick();
    EXPECT_EQ(r.services.ended, 1);
    EXPECT_FALSE(r.services.held);
    EXPECT_EQ(r.state(), "boot");
    EXPECT_TRUE(r.services.logged("thimsy-charge did not start"));
}

TEST(Charge, ARefusedHoldBootsOn) {
    ChargeRig r;
    r.services.refuse = "shutting down";
    r.chargerBoot();
    r.start();
    EXPECT_TRUE(r.services.spawned.empty());
    EXPECT_EQ(r.state(), "boot");
    EXPECT_TRUE(r.services.logged("cannot hold Nano for the charge screen (shutting down): booting on"));
}

TEST(Charge, ASessionStartedAgainAfterTheScreenEndedDoesNotShowItAgain) {
    for (const char* ended : {"boot", "poweroff"}) {
        ChargeRig r;
        r.chargerBoot();
        r.services.store().set(kKeyChargeState, ended);
        r.start();
        EXPECT_EQ(r.services.holds, 0) << ended;
        EXPECT_TRUE(r.services.spawned.empty()) << ended;
    }
}

TEST(Charge, ASessionStartedAgainWhileChargingStartsTheScreenAgain) {
    ChargeRig r;
    r.chargerBoot();
    r.services.store().set(kKeyChargeState, "charging");
    // An earlier session's pid file naming a process that is not thimsy-charge any more (and, under
    // the test's root, no such process at all): nothing is signalled.
    r.services.write(kChargePidFile, "4242\n");
    r.services.write("/proc/4242/comm", "sh\n");
    r.start();
    EXPECT_FALSE(r.services.logged("stopping the charge screen"));
    ASSERT_EQ(r.services.spawned.size(), 1u);
    EXPECT_EQ(r.services.read(kChargePidFile), "700\n");
}

TEST(Charge, AnExitOfAnotherChildIsIgnored) {
    ChargeRig r;
    r.chargerBoot();
    r.start();
    // The module hears only its own child; a stale callback for an old pid changes nothing.
    r.services.exits[699] = r.services.exits[700];
    r.exit(699, exitStatus(0));
    EXPECT_EQ(r.services.ended, 0);
    EXPECT_EQ(r.state(), "charging");
}

TEST(ChargeArgv, FromTheDeviceFacts) {
    json::Value dev;
    ASSERT_TRUE(json::parse(kDevice, &dev));
    EXPECT_EQ(chargeArgv("/usr/bin/thimsy-charge", dev, true),
              (std::vector<std::string>{"/usr/bin/thimsy-charge", "--rotation", "90", "--power-key", "rk805 pwrkey",
                                        "--suspend"}));
    json::Value none;
    EXPECT_EQ(chargeArgv("t", none, false), std::vector<std::string>{"t"});
    json::Value odd;
    ASSERT_TRUE(json::parse("{\"panel\":{\"rotation\":45},\"power\":{\"key\":{\"match\":{\"name\":\"\"}}}}", &odd));
    EXPECT_EQ(chargeArgv("t", odd, false), std::vector<std::string>{"t"});
}

TEST(ChargeArgv, TheEndFromTheWaitStatus) {
    EXPECT_EQ(chargeEndFor(exitStatus(0)), ChargeEnd::Boot);
    EXPECT_EQ(chargeEndFor(exitStatus(3)), ChargeEnd::PowerOff);
    EXPECT_EQ(chargeEndFor(exitStatus(1)), ChargeEnd::Boot);
    EXPECT_EQ(chargeEndFor(SIGKILL), ChargeEnd::Boot);
}
