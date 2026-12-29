// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Wlan module (modules/Wlan.h) over a temporary sysfs: sys.thimsy.net.wifi at the start, with a
// slow driver, with none, with a USB stick plugged in and pulled, and after a driver crash; the
// stick's driver loaded, at the start and at the plug; and Wi-Fi asked to follow the interfaces.
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "modules/Wlan.h"
#include "session_sys_fake.h"
#include "thimsy/uevent.h"

using namespace sessionsys_test;

namespace {

constexpr const char* kWlan0 = "/sys/class/net/wlan0";

std::string wifi(Rig& rig) { return rig.svc.store().get(wlan::kKey); }

void addInterface(Rig& rig, const std::string& name) {
    ASSERT_TRUE(rig.svc.write("/sys/class/net/" + name + "/address", "00:11:22:33:44:55\n"));
}

void event(Rig& rig, const std::string& action, const std::string& name = "wlan0") {
    Uevent ev;
    ev.action = action;
    ev.subsystem = "net";
    ev.env["INTERFACE"] = name;
    rig.host->uevent(ev);
}

// wlan0 appears (a stick plugged in, a driver that got there).
void plugIn(Rig& rig) {
    addInterface(rig, "wlan0");
    event(rig, "add");
}

void pull(Rig& rig) {
    removeTree(rig.svc.root() + kWlan0);
    event(rig, "remove");
}

}  // namespace

TEST(Wlan, AnInterfaceAtTheStartIsWifi) {
    Rig rig;
    addInterface(rig, "lo");
    addInterface(rig, "wlan0");
    rig.start(makeWlanModule());
    EXPECT_EQ(wifi(rig), "1");
}

TEST(Wlan, NoneSaysSoOnlyAfterTheWait) {
    Rig rig;
    addInterface(rig, "lo");
    addInterface(rig, "eth0");   // a dock's adapter is no Wi-Fi
    rig.start(makeWlanModule());
    EXPECT_EQ(wifi(rig), "");    // unset: Nano shows its rows
    rig.advance(wlan::kSettleMs - 1);
    EXPECT_EQ(wifi(rig), "");
    rig.advance(1);
    EXPECT_EQ(wifi(rig), "0");
}

TEST(Wlan, ADriverThatLoadsSlowlyIsNeverNone) {
    Rig rig;
    rig.start(makeWlanModule());
    rig.advance(wlan::kSettleMs / 2);
    plugIn(rig);
    EXPECT_EQ(wifi(rig), "1");
    rig.advance(wlan::kSettleMs * 2);
    EXPECT_EQ(wifi(rig), "1");
}

// BOOT-1S 1.3: the slot of the built-in chip gets its power after the menu, and a first start's menu
// may come long after the session.
TEST(Wlan, NothingIsSaidWhileTheLateDriversAreStillToCome) {
    Rig rig;
    ASSERT_TRUE(rig.svc.write("/run/thimsy/boot/late-modules", "2.1\n"));
    rig.start(makeWlanModule());
    rig.advance(wlan::kSettleMs * 6);
    EXPECT_EQ(wifi(rig), "");
    ASSERT_TRUE(rig.svc.write("/sys/bus/sdio/devices/mmc2:0001:1/class", "0x07\n"));   // its power is on
    plugIn(rig);
    EXPECT_EQ(wifi(rig), "1");
    ASSERT_TRUE(rig.svc.write("/run/thimsy/boot/late-modules-done", "70.0\n"));
    // Built in, so a driver that crashes later hides nothing.
    pull(rig);
    rig.advance(wlan::kSettleMs * 3);
    EXPECT_EQ(wifi(rig), "1");
}

TEST(Wlan, WithTheLateDriversInAndNoWifiItSaysNone) {
    Rig rig;
    ASSERT_TRUE(rig.svc.write("/run/thimsy/boot/late-modules", "2.1\n"));
    rig.start(makeWlanModule());
    rig.advance(wlan::kSettleMs + 1);
    ASSERT_TRUE(rig.svc.write("/run/thimsy/boot/late-modules-done", "14.0\n"));
    EXPECT_EQ(wifi(rig), "");
    rig.advance(wlan::kSettleMs);
    EXPECT_EQ(wifi(rig), "0");
}

TEST(Wlan, ABuiltInChipWithoutItsDriverIsWifi) {
    Rig rig;
    ASSERT_TRUE(rig.svc.write("/sys/bus/sdio/devices/mmc2:0001:1/class", "0x07\n"));
    rig.start(makeWlanModule());
    EXPECT_EQ(wifi(rig), "1");
    rig.advance(wlan::kSettleMs * 2);
    EXPECT_EQ(wifi(rig), "1");
}

TEST(Wlan, AStickPluggedInAndPulled) {
    Rig rig;
    rig.start(makeWlanModule());
    rig.advance(wlan::kSettleMs);
    ASSERT_EQ(wifi(rig), "0");
    plugIn(rig);
    EXPECT_EQ(wifi(rig), "1");   // at once
    pull(rig);
    EXPECT_EQ(wifi(rig), "1");
    rig.advance(wlan::kSettleMs);
    EXPECT_EQ(wifi(rig), "0");
    plugIn(rig);
    EXPECT_EQ(wifi(rig), "1");
}

TEST(Wlan, AStickOffTheBusForAMomentStays) {
    Rig rig;
    rig.start(makeWlanModule());
    rig.advance(wlan::kSettleMs);
    plugIn(rig);
    pull(rig);   // a wake
    rig.advance(wlan::kSettleMs / 2);
    plugIn(rig);
    rig.advance(wlan::kSettleMs * 2);
    EXPECT_EQ(wifi(rig), "1");
}

TEST(Wlan, AWiredAdapterIsNoWifi) {
    Rig rig;
    rig.start(makeWlanModule());
    rig.advance(wlan::kSettleMs);
    addInterface(rig, "eth0");
    event(rig, "add", "eth0");
    EXPECT_EQ(wifi(rig), "0");
}

// Wi-Fi was there at the start: the interface that goes is a crashed driver's, and the rows stay.
TEST(Wlan, ACrashedDriverKeepsWifi) {
    Rig rig;
    addInterface(rig, "wlan0");
    rig.start(makeWlanModule());
    pull(rig);
    rig.advance(wlan::kSettleMs * 3);
    EXPECT_EQ(wifi(rig), "1");
}

// ---- The stick's driver --------------------------------------------------------------------------

namespace {

constexpr const char* kStick = "usb:v0BDApC811d0200dc00dsc00dp00icFFiscFFipFFin02";
constexpr const char* kKeyboard = "usb:v046DpC31Cd6400dc00dsc00dp00ic03isc01ip01in00";

void withModules(Rig& rig) {
    ASSERT_TRUE(rig.svc.write("/proc/sys/kernel/osrelease", "7.3.5\n"));
    ASSERT_TRUE(rig.svc.write("/lib/modules/7.3.5/modules.alias",
                              "alias usb:v0BDApC811d*dc*dsc*dp*icFFiscFFipFFin* rtw88_8821cu\n"
                              "alias usb:v*p*d*dc*dsc*dp*ic03isc*ip*in* usbhid\n"));
}

void plugUsb(Rig& rig, const std::string& modalias, const std::string& devtype = "usb_interface") {
    Uevent ev;
    ev.action = "add";
    ev.subsystem = "usb";
    ev.devtype = devtype;
    ev.env["MODALIAS"] = modalias;
    rig.host->uevent(ev);
}

using Names = std::vector<std::string>;

}  // namespace

TEST(Wlan, AStickPluggedInGetsItsDriver) {
    Rig rig;
    withModules(rig);
    rig.start(makeWlanModule());
    rig.advance(0);
    plugUsb(rig, kStick);
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    EXPECT_EQ(rig.svc.spawned[0].argv, (Names{"/tools/modprobe", "rtw88_8821cu"}));
    ASSERT_TRUE(rig.svc.finish(0, 1));
    EXPECT_TRUE(rig.svc.logged("modprobe rtw88_8821cu failed (1)"));
}

TEST(Wlan, NothingElsePluggedInLoadsAModule) {
    Rig rig;
    withModules(rig);
    rig.start(makeWlanModule());
    rig.advance(0);
    plugUsb(rig, kKeyboard);           // a driver of the kernel's, but no Wi-Fi
    plugUsb(rig, kStick, "usb_device");
    plugUsb(rig, "");
    EXPECT_TRUE(rig.svc.spawned.empty());
}

TEST(Wlan, ADriverThatIsLoadedIsNotLoadedAgain) {
    Rig rig;
    withModules(rig);
    ASSERT_TRUE(rig.svc.write("/sys/module/rtw88_8821cu/refcnt", "0\n"));
    rig.start(makeWlanModule());
    plugUsb(rig, kStick);
    EXPECT_TRUE(rig.svc.spawned.empty());
}

TEST(Wlan, AStickThatIsInAtTheBootGetsItsDriver) {
    Rig rig;
    withModules(rig);
    ASSERT_TRUE(rig.svc.write("/sys/bus/usb/devices/1-1/idVendor", "0bda\n"));
    ASSERT_TRUE(rig.svc.write("/sys/bus/usb/devices/1-1:1.2/modalias", std::string(kStick) + "\n"));
    ASSERT_TRUE(rig.svc.write("/sys/bus/usb/devices/1-2:1.0/modalias", std::string(kKeyboard) + "\n"));
    rig.start(makeWlanModule());
    rig.advance(0);   // the session's first turn, its uevents open
    EXPECT_EQ(rig.svc.spawnedArgs(), Names{"rtw88_8821cu"});
}

TEST(Wlan, AnInterfaceThatHasADriverIsLeftAlone) {
    Rig rig;
    withModules(rig);
    ASSERT_TRUE(rig.svc.write("/sys/bus/usb/devices/1-1:1.2/modalias", std::string(kStick) + "\n"));
    ASSERT_TRUE(rig.svc.write("/sys/bus/usb/devices/1-1:1.2/driver/module", ""));
    rig.start(makeWlanModule());
    rig.advance(0);
    EXPECT_TRUE(rig.svc.spawned.empty());
}

// ---- Wi-Fi follows the interfaces ----------------------------------------------------------------

namespace {

constexpr const char* kBooted = "sys.thimsy.boot.deferred_done";

void afterTheBoot(Rig& rig, const std::string& wifiSwitch) {
    rig.svc.store().set(wlan::kSwitchKey, wifiSwitch);
    rig.svc.store().set(kBooted, "0");
    rig.start(makeWlanModule());
    rig.advance(0);
    rig.setKey(kBooted, "1");
}

}  // namespace

TEST(Wlan, WifiFollowsAStickThatComesAndGoes) {
    Rig rig;
    afterTheBoot(rig, "1");
    EXPECT_TRUE(rig.svc.requests.empty());   // rcD's D30net did it
    plugIn(rig);
    rig.advance(wlan::kFollowMs - 1);
    EXPECT_TRUE(rig.svc.requests.empty());
    rig.advance(1);
    EXPECT_EQ(rig.svc.requests, Names{"wifi:follow"});
    pull(rig);
    rig.advance(wlan::kFollowMs);
    EXPECT_EQ(rig.svc.requests, (Names{"wifi:follow", "wifi:follow"}));
}

// A wake: the stick drops off the bus and is back at once.
TEST(Wlan, AStickBackAtOnceIsFollowedOnce) {
    Rig rig;
    afterTheBoot(rig, "1");
    pull(rig);
    rig.advance(wlan::kFollowMs / 2);
    plugIn(rig);
    rig.advance(wlan::kFollowMs);
    EXPECT_EQ(rig.svc.requests, Names{"wifi:follow"});
}

TEST(Wlan, NothingIsStartedWhileWifiIsOff) {
    Rig rig;
    afterTheBoot(rig, "0");
    plugIn(rig);
    rig.advance(wlan::kFollowMs);
    EXPECT_TRUE(rig.svc.requests.empty());
}

TEST(Wlan, AWiredAdapterChangesNothingAboutWifi) {
    Rig rig;
    afterTheBoot(rig, "1");
    addInterface(rig, "eth0");
    event(rig, "add", "eth0");
    rig.advance(wlan::kFollowMs);
    EXPECT_TRUE(rig.svc.requests.empty());
}

// An interface that came while rcD ran may have come too late for its D30net, which waits 5 s.
TEST(Wlan, OneThatCameDuringTheBootIsFollowedAfterIt) {
    Rig rig;
    rig.svc.store().set(wlan::kSwitchKey, "1");
    rig.svc.store().set(kBooted, "0");
    rig.start(makeWlanModule());
    plugIn(rig);
    rig.advance(wlan::kFollowMs);
    EXPECT_TRUE(rig.svc.requests.empty());
    rig.setKey(kBooted, "1");
    EXPECT_EQ(rig.svc.requests, Names{"wifi:follow"});
}

TEST(Wlan, ASessionStartedAgainLooksOnce) {
    Rig rig;
    rig.svc.store().set(wlan::kSwitchKey, "1");
    rig.svc.store().set(kBooted, "1");
    addInterface(rig, "wlan0");
    rig.start(makeWlanModule());
    rig.advance(0);
    EXPECT_EQ(rig.svc.requests, Names{"wifi:follow"});
}
