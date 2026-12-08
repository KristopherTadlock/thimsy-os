// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// BtSleep (modules/BtSleep.h) through the module host with a fake Services: a temporary store and
// root (the bluetoothd pidfile and its /proc comm), a runner that records `bluetoothctl power off`,
// and the sleep plan's module steps run in order.
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/Module.h"
#include "core/SleepPlan.h"
#include "gtest/gtest.h"
#include "io/Sysfs.h"
#include "modules/BtSleep.h"
#include "thimsy/config.h"
#include "thimsy/json.h"

using namespace thimsy;
using namespace thimsy::session;

namespace {

void removeTree(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        if (DIR* d = opendir(path.c_str())) {
            while (struct dirent* e = readdir(d)) {
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
                removeTree(path + "/" + e->d_name);
            }
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}

std::string tempDir() {
    const char* t = getenv("TMPDIR");
    std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-btsleep-test-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    return mkdtemp(buf.data()) ? std::string(buf.data()) : std::string();
}

void writeFile(const std::string& path, const std::string& text) {
    for (size_t i = 1; i < path.size(); i++) {
        if (path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    }
    FILE* f = fopen(path.c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fputs(text.c_str(), f);
    fclose(f);
}

class FakeServices : public Services {
 public:
    FakeServices() : root_(tempDir()), sysfs_(root_) {
        ConfigStore::Roots roots;
        roots.persistFile = root_ + "/storage/.config/thimsy/persist.props";
        roots.runDir = root_ + "/run/thimsy/props";
        store_ = ConfigStore::open(roots);
    }
    ~FakeServices() override {
        store_.reset();
        if (!root_.empty()) removeTree(root_);
    }

    ConfigStore& store() override { return *store_; }
    Ms now() const override { return clock; }
    const Sysfs& sysfs() const override { return sysfs_; }
    bool fakeHw() const override { return true; }
    const json::Value& device() const override { return device_; }
    const std::string& family() const override { return family_; }
    std::string tool(const std::string& nameOrPath) const override { return "/tools/" + nameOrPath; }
    pid_t spawn(SpawnSpec spec, ExitFn onExit) override {
        spawned.push_back(spec);
        exits.push_back(onExit);
        return 700 + (pid_t)spawned.size();
    }
    void log(const std::string& msg) override { logs.push_back(msg); }
    void kmsg(const std::string& msg) override { logs.push_back("kmsg " + msg); }
    void request(const std::string&) override {}
    void answer(const Request&, const std::string&) override {}
    int gamePgid() const override { return 0; }
    bool nanoRunning() const override { return true; }
    void dozeReasonsChanged() override {}
    Env gameEnvironment(const GameInfo&) override { return Env(); }

    const std::string& root() const { return root_; }

    Ms clock = 50000;
    std::vector<SpawnSpec> spawned;
    std::vector<ExitFn> exits;
    std::vector<std::string> logs;

 private:
    std::string root_;
    Sysfs sysfs_;
    std::unique_ptr<ConfigStore> store_;
    json::Value device_;
    std::string family_ = "h700";
};

class BtSleepTest : public testing::Test {
 protected:
    void SetUp() override {
        std::vector<std::unique_ptr<Module>> mods;
        auto* m = new BtSleepModule([this](const SpawnSpec& spec, int timeoutMs) {
            std::string line;
            for (const std::string& a : spec.argv) line += (line.empty() ? "" : " ") + a;
            ran.push_back(line);
            timeouts.push_back(timeoutMs);
            return runStatus;
        });
        module = m;
        mods.emplace_back(m);
        host.reset(new ModuleHost(std::move(mods)));
        host->start(services);
    }
    void TearDown() override {
        if (host) host->stop();
    }

    // Bluetooth on as D35bluetooth leaves it: device.json has it, the switch is on, bluetoothd runs.
    void bluetoothOn() {
        services.store().set("ro.thimsy.device.bluetooth", "true");
        services.store().set("persist.thimsy.bluetooth.enabled", "1");
        writeFile(services.root() + "/run/bluetoothd.pid", "4242\n");
        writeFile(services.root() + "/proc/4242/comm", "bluetoothd\n");
    }

    // A whole sleep and wake: the plan's module steps, in the plan's order.
    void sleepAndWake() {
        SleepContext c;
        c.hasBacklight = true;
        c.wifiRunning = true;
        c.stateOffered = "mem";
        c.moduleSteps = host->sleepSteps();
        const SleepPlan p = planSleep(c);
        for (const Step& s : p.sleep) {
            if (s.kind == StepKind::Module) host->runSleepStep(s.hook);
        }
        for (const Step& s : p.wake) {
            if (s.kind == StepKind::Module) host->runSleepStep(s.hook);
        }
    }

    FakeServices services;
    std::unique_ptr<ModuleHost> host;
    BtSleepModule* module = nullptr;
    std::vector<std::string> ran;
    std::vector<int> timeouts;
    int runStatus = 0;
};

}  // namespace

TEST_F(BtSleepTest, StepsSitAfterWifiOnBothSides) {
    SleepContext c;
    c.hasBacklight = true;
    c.wifiRunning = true;
    c.stateOffered = "mem";
    c.moduleSteps = host->sleepSteps();
    ASSERT_EQ(c.moduleSteps.size(), 2u);
    const SleepPlan p = planSleep(c);
    auto indexOf = [](const std::vector<Step>& steps, StepKind kind) {
        for (size_t i = 0; i < steps.size(); i++) {
            if (steps[i].kind == kind) return (int)i;
        }
        return -1;
    };
    const int wifiOff = indexOf(p.sleep, StepKind::Script), btOff = indexOf(p.sleep, StepKind::Module);
    const int blOff = indexOf(p.sleep, StepKind::BacklightOff), suspend = indexOf(p.sleep, StepKind::Suspend);
    ASSERT_GE(wifiOff, 0);
    EXPECT_LT(wifiOff, btOff);
    EXPECT_LT(btOff, blOff);
    EXPECT_LT(btOff, suspend);
    EXPECT_EQ(describe(p.sleep[btOff]), "module BtSleep bt-off");
    const int wifiOn = indexOf(p.wake, StepKind::Script), btOn = indexOf(p.wake, StepKind::Module);
    EXPECT_LT(wifiOn, btOn);
    EXPECT_LT(btOn, (int)p.wake.size() - 1);   // before sys.thimsy.power.state=awake
}

TEST_F(BtSleepTest, BluetoothOffStartsNothing) {
    sleepAndWake();
    EXPECT_TRUE(ran.empty());
    EXPECT_TRUE(services.spawned.empty());
    // The switch on, but no bluetoothd (D35bluetooth found no controller): nothing either.
    services.store().set("ro.thimsy.device.bluetooth", "true");
    services.store().set("persist.thimsy.bluetooth.enabled", "1");
    sleepAndWake();
    EXPECT_TRUE(ran.empty());
    // A pidfile whose process is something else (a reused pid).
    writeFile(services.root() + "/run/bluetoothd.pid", "4242\n");
    writeFile(services.root() + "/proc/4242/comm", "sh\n");
    sleepAndWake();
    EXPECT_TRUE(ran.empty());
    EXPECT_TRUE(services.spawned.empty());
}

TEST_F(BtSleepTest, PowersOffForTheSleepAndOnAfter) {
    bluetoothOn();
    SleepContext c;
    c.stateOffered = "mem";
    c.moduleSteps = host->sleepSteps();
    const SleepPlan p = planSleep(c);
    for (const Step& s : p.sleep) {
        if (s.kind == StepKind::Module) host->runSleepStep(s.hook);
    }
    EXPECT_EQ(ran, (std::vector<std::string>{"/tools/bluetoothctl power off"}));
    EXPECT_EQ(timeouts, (std::vector<int>{BtSleepModule::kPowerOffTimeoutMs}));
    EXPECT_LT(BtSleepModule::kPowerOffTimeoutMs, 1000);   // a sleep step stays under a second
    EXPECT_TRUE(module->poweredOff());
    for (const Step& s : p.wake) {
        if (s.kind == StepKind::Module) host->runSleepStep(s.hook);
    }
    // No agent: bluetoothctl power on, not waited for.
    ASSERT_EQ(services.spawned.size(), 1u);
    EXPECT_EQ(services.spawned[0].argv, (std::vector<std::string>{"/tools/bluetoothctl", "power", "on"}));
    EXPECT_FALSE(module->poweredOff());
    EXPECT_EQ(services.store().get("sys.thimsy.bt.resume"), "");
}

TEST_F(BtSleepTest, TheAgentPowersOnAndReconnects) {
    bluetoothOn();
    services.store().set("sys.thimsy.btagent.ready", "1");
    writeFile(services.root() + "/run/thimsy-btagent.pid", "4343\n");
    writeFile(services.root() + "/proc/4343/comm", "thimsy-btagent\n");
    sleepAndWake();
    EXPECT_EQ(ran, (std::vector<std::string>{"/tools/bluetoothctl power off"}));
    EXPECT_TRUE(services.spawned.empty());
    EXPECT_EQ(services.store().get("sys.thimsy.bt.resume"), "50000");
    // The next wake writes a new value, so the agent sees a change.
    services.clock = 90000;
    sleepAndWake();
    EXPECT_EQ(services.store().get("sys.thimsy.bt.resume"), "90000");
}

// The agent was killed or crashed: its ready key stays 1, but its pidfile names no live agent. The
// session powers the controller on itself.
TEST_F(BtSleepTest, AReadyKeyWithoutALiveAgentPowersOnAlone) {
    bluetoothOn();
    services.store().set("sys.thimsy.btagent.ready", "1");
    sleepAndWake();
    ASSERT_EQ(services.spawned.size(), 1u);
    EXPECT_EQ(services.spawned[0].argv, (std::vector<std::string>{"/tools/bluetoothctl", "power", "on"}));
    EXPECT_EQ(services.store().get("sys.thimsy.bt.resume"), "");
    // A pidfile whose pid is now another process.
    writeFile(services.root() + "/run/thimsy-btagent.pid", "4343\n");
    writeFile(services.root() + "/proc/4343/comm", "sh\n");
    sleepAndWake();
    EXPECT_EQ(services.spawned.size(), 2u);
    EXPECT_EQ(services.store().get("sys.thimsy.bt.resume"), "");
}

TEST_F(BtSleepTest, AFailedPowerOffStillPowersOnAfter) {
    bluetoothOn();
    runStatus = 1;
    sleepAndWake();
    EXPECT_EQ(ran.size(), 1u);
    EXPECT_EQ(services.spawned.size(), 1u);
}

TEST_F(BtSleepTest, TurnedOffMeanwhileStaysOff) {
    bluetoothOn();
    SleepContext c;
    c.stateOffered = "mem";
    c.moduleSteps = host->sleepSteps();
    const SleepPlan p = planSleep(c);
    for (const Step& s : p.sleep) {
        if (s.kind == StepKind::Module) host->runSleepStep(s.hook);
    }
    services.store().set("persist.thimsy.bluetooth.enabled", "0");
    for (const Step& s : p.wake) {
        if (s.kind == StepKind::Module) host->runSleepStep(s.hook);
    }
    EXPECT_TRUE(services.spawned.empty());
    EXPECT_FALSE(module->poweredOff());
}
