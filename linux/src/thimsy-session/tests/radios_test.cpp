// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The radio requests (core/RadioVerbs.h) and the Radios module (modules/Radios.h): the verbs and
// their refusals, the scripts each runs, one at a time in order, the answers from their exit
// statuses, Bluetooth's "none", a wired interface refused, and a script that runs too long.
#include <string>
#include <vector>

#include "core/RadioVerbs.h"
#include "gtest/gtest.h"
#include "modules/Radios.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;
using thimsy::session::radios::Job;
namespace radios = thimsy::session::radios;

TEST(RadioVerbs, Names) {
    EXPECT_TRUE(radios::validIface("wlan0"));
    EXPECT_TRUE(radios::validIface("wlp1s0.2"));
    EXPECT_TRUE(radios::validIface("abcdefghijklmno"));    // 15
    EXPECT_FALSE(radios::validIface("abcdefghijklmnop"));  // 16
    EXPECT_FALSE(radios::validIface(""));
    EXPECT_FALSE(radios::validIface("."));
    EXPECT_FALSE(radios::validIface(".."));
    EXPECT_FALSE(radios::validIface("-x"));
    EXPECT_FALSE(radios::validIface("wl/an"));
    EXPECT_FALSE(radios::validIface("wlan 0"));
    EXPECT_FALSE(radios::validIface("wlan0;"));
    EXPECT_TRUE(radios::validNetId("6869"));
    EXPECT_TRUE(radios::validNetId(std::string(64, 'f')));
    EXPECT_FALSE(radios::validNetId(std::string(65, 'f')));
    EXPECT_FALSE(radios::validNetId(""));
    EXPECT_FALSE(radios::validNetId("6869A"));   // wpa-action takes lower case only
    EXPECT_FALSE(radios::validNetId("68 69"));
}

TEST(RadioVerbs, Parse) {
    Job j;
    std::string err;
    ASSERT_TRUE(radios::parse("wifi:", "on", &j, &err));
    EXPECT_EQ(j.kind, Job::Kind::WifiOn);
    ASSERT_TRUE(radios::parse("wifi:", "off", &j, &err));
    EXPECT_EQ(j.kind, Job::Kind::WifiOff);
    ASSERT_TRUE(radios::parse("wifi:", "follow", &j, &err));
    EXPECT_EQ(j.kind, Job::Kind::WifiFollow);
    ASSERT_TRUE(radios::parse("wifi:", "apply:wlan0:6869", &j, &err));
    EXPECT_EQ(j.kind, Job::Kind::WifiApply);
    EXPECT_EQ(j.iface, "wlan0");
    EXPECT_EQ(j.id, "6869");
    ASSERT_TRUE(radios::parse("bt:", "on", &j, &err));
    EXPECT_EQ(j.kind, Job::Kind::BtOn);
    ASSERT_TRUE(radios::parse("bt:", "off", &j, &err));
    EXPECT_EQ(j.kind, Job::Kind::BtOff);

    EXPECT_FALSE(radios::parse("wifi:", "", &j, &err));
    EXPECT_FALSE(radios::parse("wifi:", "ON", &j, &err));
    EXPECT_FALSE(radios::parse("wifi:", "apply:wlan0", &j, &err));
    EXPECT_EQ(err, "wifi:apply takes <iface>:<id>");
    EXPECT_FALSE(radios::parse("wifi:", "apply:../x:6869", &j, &err));
    EXPECT_EQ(err, "bad interface name");
    EXPECT_FALSE(radios::parse("wifi:", "apply:wlan0:68:69", &j, &err));
    EXPECT_EQ(err, "bad network id");
    EXPECT_FALSE(radios::parse("wifi:", "apply:wlan0:", &j, &err));
    EXPECT_FALSE(radios::parse("bt:", "pair", &j, &err));
    EXPECT_FALSE(radios::parse("perf:", "on", &j, &err));
}

TEST(RadioVerbs, ArgvAndResults) {
    Job on{Job::Kind::WifiOn, "", ""};
    EXPECT_EQ(radios::argvFor(on, "/r"), (std::vector<std::string>{"/bin/sh", "/r/etc/init.d/deferred/D30net", "start"}));
    Job follow{Job::Kind::WifiFollow, "", ""};
    EXPECT_EQ(radios::argvFor(follow, ""),
              (std::vector<std::string>{"/bin/sh", "/etc/init.d/deferred/D30net", "follow"}));
    EXPECT_EQ(radios::describe(follow), "wifi:follow");
    Job apply{Job::Kind::WifiApply, "wlan0", "6869"};
    EXPECT_EQ(radios::argvFor(apply, ""),
              (std::vector<std::string>{"/bin/sh", "/usr/share/thimsy/net/wpa-action", "wlan0", "APPLY", "6869"}));
    Job bt{Job::Kind::BtOff, "", ""};
    EXPECT_EQ(radios::argvFor(bt, ""), (std::vector<std::string>{"/bin/sh", "/etc/init.d/deferred/D35bluetooth", "stop"}));

    EXPECT_EQ(radios::resultFor(on, 0, false), "ok");
    EXPECT_EQ(radios::resultFor(on, 1, false), "error:exit 1");
    EXPECT_EQ(radios::resultFor(on, 3, false), "error:exit 3");   // only bt:on's 3 means none
    EXPECT_EQ(radios::resultFor(Job{Job::Kind::BtOn, "", ""}, 3, false), "error:none");
    EXPECT_EQ(radios::resultFor(on, -1, false), "error:could not run");
    EXPECT_EQ(radios::resultFor(on, 0, true), "error:timed out");
    EXPECT_EQ(radios::describe(apply), "wifi:apply:wlan0:6869");
}

namespace {

void withBluetoothScript(Rig& rig) { ASSERT_TRUE(rig.svc.write("/etc/init.d/deferred/D35bluetooth", "#!/bin/sh\n")); }

}  // namespace

TEST(Radios, RunsTheScriptsOneAtATimeAndAnswersWhenEachEnds) {
    Rig rig;
    withBluetoothScript(rig);
    rig.start(makeRadiosModule());
    ASSERT_TRUE(rig.running("Radios"));
    EXPECT_EQ(rig.ask("1:wifi:on"), "");
    EXPECT_EQ(rig.ask("2:bt:on"), "");
    // The second waits for the first.
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    EXPECT_EQ(rig.svc.spawnedArgs(2), (std::vector<std::string>{"start"}));
    EXPECT_NE(rig.svc.spawned[0].argv[1].find("/etc/init.d/deferred/D30net"), std::string::npos);
    EXPECT_TRUE(rig.svc.answers.empty());
    ASSERT_TRUE(rig.svc.finish(0, 0));
    EXPECT_EQ(rig.svc.answers, (std::vector<std::string>{"1:ok"}));
    ASSERT_EQ(rig.svc.spawned.size(), 2u);
    EXPECT_NE(rig.svc.spawned[1].argv[1].find("D35bluetooth"), std::string::npos);
    ASSERT_TRUE(rig.svc.finish(1, 3));
    EXPECT_EQ(rig.svc.answers, (std::vector<std::string>{"1:ok", "2:error:none"}));
}

TEST(Radios, ApplyOnlyOnAWirelessInterface) {
    Rig rig;
    ASSERT_TRUE(rig.svc.write("/sys/class/net/wlan0/wireless/x", ""));
    ASSERT_TRUE(rig.svc.write("/sys/class/net/eth0/address", "00:11:22:33:44:55\n"));
    rig.start(makeRadiosModule());
    EXPECT_EQ(rig.ask("3:wifi:apply:eth0:6869"), "error:not a wireless interface");
    EXPECT_EQ(rig.ask("4:wifi:apply:lo:6869"), "error:not a wireless interface");
    EXPECT_EQ(rig.ask("5:wifi:apply:wlan0:6869"), "");
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    EXPECT_EQ(rig.svc.spawnedArgs(2), (std::vector<std::string>{"wlan0 APPLY 6869"}));
    ASSERT_TRUE(rig.svc.finish(0, 1));
    EXPECT_EQ(rig.svc.answers, (std::vector<std::string>{"5:error:exit 1"}));
    EXPECT_TRUE(rig.svc.logged("wifi:apply:wlan0:6869: exit 1"));
}

TEST(Radios, RefusesBadRequestsAtOnce) {
    Rig rig;
    rig.start(makeRadiosModule());
    EXPECT_EQ(rig.ask("1:wifi:scan"), "error:wifi takes on, off or apply");
    EXPECT_EQ(rig.ask("2:wifi:apply:wlan0:ZZ"), "error:bad network id");
    EXPECT_EQ(rig.ask("3:bt:toggle"), "error:bt takes on or off");
    EXPECT_TRUE(rig.svc.spawned.empty());
}

TEST(Radios, NoBluetoothScriptMeansNone) {
    Rig rig;
    rig.start(makeRadiosModule());
    EXPECT_EQ(rig.ask("1:bt:on"), "error:none");
    EXPECT_EQ(rig.ask("2:bt:off"), "ok");
    EXPECT_TRUE(rig.svc.spawned.empty());
}

TEST(Radios, AScriptThatRunsTooLongIsAnsweredAndTheNextRuns) {
    Rig rig;
    rig.start(makeRadiosModule());
    EXPECT_EQ(rig.ask("1:wifi:on"), "");
    EXPECT_EQ(rig.ask("2:wifi:off"), "");
    rig.advance(radios::kScriptMs - 1);
    EXPECT_TRUE(rig.svc.answers.empty());
    rig.advance(1);
    EXPECT_EQ(rig.svc.answers, (std::vector<std::string>{"1:error:timed out"}));
    ASSERT_EQ(rig.svc.spawned.size(), 2u);
    EXPECT_EQ(rig.svc.spawnedArgs(2), (std::vector<std::string>{"start", "stop"}));
    // The first one's late end changes nothing.
    ASSERT_TRUE(rig.svc.finish(0, 0));
    EXPECT_EQ(rig.svc.answers.size(), 1u);
    ASSERT_TRUE(rig.svc.finish(1, 0));
    EXPECT_EQ(rig.svc.answers, (std::vector<std::string>{"1:error:timed out", "2:ok"}));
}

namespace {

void netEvent(Rig& rig, const char* action, const std::string& name) {
    Uevent ev;
    ev.action = action;
    ev.subsystem = "net";
    ev.devpath = "/devices/platform/fe000000.mmc/mmc_host/mmc3/net/" + name;
    rig.host->uevent(ev);
}

}  // namespace

TEST(RadioVerbs, WifiNames) {
    EXPECT_TRUE(radios::wifiName("wlan0"));
    EXPECT_TRUE(radios::wifiName("wlan10"));
    for (const char* n : {"wlan", "wlanx", "wlan0x", "eth0", "p2p-dev-wlan0", "phy0", ""}) EXPECT_FALSE(radios::wifiName(n)) << n;
}

// D30net gave up on the interface after 5 s; it came later.
TEST(Radios, ALateWlanStartsWifiWhenTheSwitchIsOn) {
    Rig rig;
    rig.start(makeRadiosModule());
    rig.setKey(radios::kFirstFrameKey, "1");
    rig.setKey(radios::kWifiSwitchKey, "1");
    netEvent(rig, "add", "wlan0");
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    EXPECT_NE(rig.svc.spawned[0].argv[1].find("D30net"), std::string::npos);
    EXPECT_EQ(rig.svc.spawnedArgs(2), (std::vector<std::string>{"start"}));
    // Nano's own request waits its turn, and only it is answered.
    EXPECT_EQ(rig.ask("4:wifi:off"), "");
    ASSERT_TRUE(rig.svc.finish(0, 1));
    EXPECT_TRUE(rig.svc.answers.empty());
    EXPECT_TRUE(rig.svc.logged("wifi:on: exit 1"));
    ASSERT_TRUE(rig.svc.finish(1, 0));
    EXPECT_EQ(rig.svc.answers, (std::vector<std::string>{"4:ok"}));
}

TEST(Radios, ALateWlanStartsNothingWhileTheSwitchIsOff) {
    Rig rig;
    rig.start(makeRadiosModule());
    rig.setKey(radios::kFirstFrameKey, "1");
    netEvent(rig, "add", "wlan0");   // never set, as on a new card
    rig.setKey(radios::kWifiSwitchKey, "0");
    netEvent(rig, "add", "wlan0");
    EXPECT_TRUE(rig.svc.spawned.empty());
}

TEST(Radios, OnlyAWlanInterfaceThatComesCounts) {
    Rig rig;
    rig.start(makeRadiosModule());
    rig.setKey(radios::kWifiSwitchKey, "1");
    netEvent(rig, "add", "wlan0");   // before Nano's first frame: rcD runs D30net itself
    EXPECT_TRUE(rig.svc.spawned.empty());
    rig.setKey(radios::kFirstFrameKey, "1");
    netEvent(rig, "remove", "wlan0");
    netEvent(rig, "add", "eth0");
    EXPECT_TRUE(rig.svc.spawned.empty());
}

TEST(Radios, AScriptThatCannotStartIsAnswered) {
    Rig rig;
    rig.start(makeRadiosModule());
    rig.svc.failSpawn = true;
    EXPECT_EQ(rig.ask("1:wifi:on"), "");
    EXPECT_EQ(rig.svc.answers, (std::vector<std::string>{"1:error:could not run"}));
}
