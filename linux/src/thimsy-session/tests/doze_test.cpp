// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Doze module (modules/Doze.h; CU-W40-D7-4, nano-144's DockWake): docked to a TV on outside power
// a sleep dozes and sys.thimsy.dock.idle says so; undocking or unplugging lets the doze go; on battery
// or undocked nothing is held; the request "wake" ends a doze with the screen on and does nothing
// awake; device.json power.dock_wake false turns it off.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/AudioRoute.h"
#include "core/DisplayRoute.h"
#include "gtest/gtest.h"
#include "modules/Doze.h"
#include "modules/PlugWake.h"
#include "session_power_fakes.h"
#include "thimsy/padd_protocol.h"

using namespace thimsy;
using namespace thimsy::session;
using power_test::Rig;
namespace pp = thimsy::padd;

namespace {

void power(Rig* r, bool online) {
    r->services.supply("battery", "Battery", {{"capacity", "60"}, {"status", online ? "Charging" : "Discharging"}});
    r->services.supply("ac", "Mains", {{"online", online ? "1" : "0"}});
}

std::string idle(Rig* r) { return r->services.store().get(pp::kDockIdleKey); }

std::string wake(Rig* r, const std::string& arg = "") {
    Request q;
    q.verb = Verb::Module;
    q.name = pp::kDockWakeVerb;
    q.module = 0;
    q.arg = arg;
    return r->host->request(q);
}

}  // namespace

TEST(DockDoze, TheRule) {
    EXPECT_TRUE(DockDoze::holds(true, true));
    EXPECT_FALSE(DockDoze::holds(true, false));    // on battery: nano-144's dock does nothing
    EXPECT_FALSE(DockDoze::holds(false, true));    // undocked
    EXPECT_TRUE(DockDoze::idle(true, true, true));
    EXPECT_FALSE(DockDoze::idle(true, true, false));
    EXPECT_FALSE(DockDoze::idle(false, true, true));
}

TEST(DozeModule, DockedOnPowerASleepDozesAndSaysSo) {
    Rig r(makeDozeModule());
    power(&r, true);
    r.services.store().set(kKeyDisplayHdmi, "1");
    r.start();
    EXPECT_EQ(idle(&r), "0");   // awake
    EXPECT_EQ(r.host->dozeReason(), "Doze: docked on outside power: a controller's button wakes it");
    r.setKey(pp::kPowerStateKey, "sleeping");
    EXPECT_EQ(idle(&r), "1");
    EXPECT_EQ(wake(&r), "ok");
    ASSERT_EQ(r.services.wakes.size(), 1u);
    r.setKey(pp::kPowerStateKey, "awake");
    EXPECT_EQ(idle(&r), "0");
}

TEST(DozeModule, AMonitorInAnyDisplayModeCountsAsDocked) {
    Rig r(makeDozeModule());
    power(&r, true);
    r.services.store().set(kKeyDisplayDocked, "1");
    r.start();
    EXPECT_NE(r.host->dozeReason(), "");
}

TEST(DozeModule, OnBatteryOrUndockedNothingIsHeld) {
    Rig r(makeDozeModule());
    power(&r, false);
    r.services.store().set(kKeyDisplayHdmi, "1");
    r.start();
    EXPECT_EQ(r.host->dozeReason(), "");
    r.setKey(pp::kPowerStateKey, "sleeping");
    EXPECT_EQ(idle(&r), "0");
    Rig u(makeDozeModule());
    power(&u, true);
    u.start();
    EXPECT_EQ(u.host->dozeReason(), "");
}

TEST(DozeModule, UnplugOrUndockWhileDozingLetsTheSleepComplete) {
    Rig r(makeDozeModule());
    power(&r, true);
    r.services.store().set(kKeyDisplayHdmi, "1");
    r.start();
    r.setKey(pp::kPowerStateKey, "sleeping");
    const int before = r.services.dozeChanges;
    power(&r, false);
    r.uevent();
    EXPECT_EQ(r.host->dozeReason(), "");
    EXPECT_EQ(r.services.dozeChanges, before + 1);
    EXPECT_EQ(idle(&r), "0");   // padd and Nano stop waking it on a button
    power(&r, true);
    r.uevent();
    EXPECT_EQ(idle(&r), "1");
    r.setKey(kKeyDisplayHdmi, "0");
    EXPECT_EQ(r.host->dozeReason(), "");
    EXPECT_EQ(idle(&r), "0");
}

// RK817's driver tells of the pulled cable while the battery still reads "Charging", and of nothing after.
TEST(DozeModule, AnUnplugWithAStaleStatusLetsTheDozeGo) {
    Rig r(makeDozeModule());
    power(&r, true);
    r.services.store().set(kKeyDisplayHdmi, "1");
    r.start();
    EXPECT_NE(r.host->dozeReason(), "");
    r.services.supply("ac", "Mains", {{"online", "0"}});
    r.uevent();
    EXPECT_EQ(r.host->dozeReason(), "");
}

TEST(DozeModule, WakeAwakeDoesNothing) {
    Rig r(makeDozeModule());
    power(&r, true);
    r.services.store().set(kKeyDisplayHdmi, "1");
    r.start();
    EXPECT_EQ(wake(&r), "ok");
    EXPECT_TRUE(r.services.wakes.empty());
    EXPECT_EQ(wake(&r, "x"), "error:wake takes no argument");
}

TEST(DozeModule, DeviceJsonTurnsItOff) {
    Rig r(makeDozeModule(), R"({"power": {"dock_wake": false}})");
    power(&r, true);
    r.services.store().set(kKeyDisplayHdmi, "1");
    r.start();
    EXPECT_EQ(r.host->dozeReason(), "");
    r.setKey(pp::kPowerStateKey, "sleeping");
    EXPECT_EQ(idle(&r), "0");
}

// Doze hears an unplug before PlugWake (name order) and lets go; PlugWake then holds the doze for its
// look 10 s later. The session asks who holds it once both have heard (the e2e DockedDozeUnplugged).
TEST(DozeModule, AnUnplugWhileDozingIsPlugWakesToCheck) {
    std::vector<std::unique_ptr<Module>> mods;
    mods.push_back(makePlugWakeModule());
    mods.push_back(makeDozeModule());
    Rig r(std::move(mods));
    power(&r, true);
    r.services.store().set(kKeyDisplayHdmi, "1");
    r.start();
    r.setKey(pp::kPowerStateKey, "sleeping");
    r.advance(30000);
    EXPECT_EQ(r.host->dozeReason(), "Doze: docked on outside power: a controller's button wakes it");
    power(&r, false);
    r.uevent();
    EXPECT_EQ(r.host->dozeReason(), "PlugWake: an unplug is being checked");
    r.advance(9999);
    EXPECT_TRUE(r.services.wakes.empty());
    r.advance(1);
    EXPECT_EQ(r.services.wakes.size(), 1u);
    EXPECT_EQ(r.host->dozeReason(), "");
}
