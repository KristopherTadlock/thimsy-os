// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The SystemName module (modules/SystemName.h): the name's rules, the host name it sets (under
// --fake-hw, <root>/run/fake-hw/hostname), the resolved key it publishes, and the Bluetooth name it
// asks bluetoothctl for while Bluetooth runs, with its retries.
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "modules/SystemName.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;
using namespace thimsy::session::systemname;

TEST(SystemNameRules, DisplayNameFallsBackToTheModelThenThimsy) {
    EXPECT_EQ(displayName("Kris's RG35XX", "RG35XX Plus"), "Kris's RG35XX");
    EXPECT_EQ(displayName("", "RG35XX Plus"), "RG35XX Plus");
    EXPECT_EQ(displayName("   ", "RG35XX Plus"), "RG35XX Plus");
    EXPECT_EQ(displayName("", ""), "Thimsy");
}

TEST(SystemNameRules, HostnameIsOneLowercaseLabel) {
    EXPECT_EQ(hostnameFor("Kris's RG-35XX Plus"), "kris-s-rg-35xx-plus");
    EXPECT_EQ(hostnameFor("  --Thimsy--  "), "thimsy");
    EXPECT_EQ(hostnameFor("Café Pad 2"), "caf-pad-2");
    EXPECT_EQ(hostnameFor("日本語"), "thimsy");
    EXPECT_EQ(hostnameFor(""), "thimsy");
    const std::string longName(100, 'a');
    EXPECT_EQ(hostnameFor(longName), std::string(63, 'a'));
    // The 63rd character would be the '-' before "c": the cut leaves no '-' at the end.
    EXPECT_EQ(hostnameFor(std::string(62, 'b') + " c"), std::string(62, 'b'));
}

TEST(SystemNameRules, BluetoothAliasKeepsTheNameWithinBlueZsLimit) {
    EXPECT_EQ(bluetoothAlias("Kris's RG35XX"), "Kris's RG35XX");
    EXPECT_EQ(bluetoothAlias("a\tb\nc"), "abc");
    std::string many;
    for (int i = 0; i < 100; ++i) many += "é";   // two bytes each
    EXPECT_EQ(bluetoothAlias("x" + many).size(), 201u);   // within the limit: kept whole
    std::string big = "x";
    for (int i = 0; i < 150; ++i) big += "é";             // 301 bytes
    const std::string a = bluetoothAlias(big);
    EXPECT_EQ(a.size(), 247u);                            // 248 would split an é
    EXPECT_EQ(a.substr(0, 3), "x\xc3\xa9");
}

namespace {

// Bluetooth as D35bluetooth leaves it running.
void bluetoothRuns(Rig& rig) {
    rig.svc.store().set(kHasBluetooth, "true");
    rig.svc.store().set(kBtEnabled, "1");
    rig.svc.write("/run/bluetoothd.pid", "4242\n");
    rig.svc.write("/proc/4242/comm", "bluetoothd\n");
}

std::vector<std::string> aliasCall(const std::string& name) {
    return {"/tools/bluetoothctl", "--timeout", "5", "system-alias", name};
}

}  // namespace

TEST(SystemName, StartSetsTheHostNameFromTheModel) {
    Rig rig;
    rig.svc.store().set(kModelKey, "RG35XX Plus");
    rig.start(makeSystemNameModule());
    ASSERT_TRUE(rig.running("SystemName"));
    EXPECT_EQ(rig.svc.read(kFakeHostname), "rg35xx-plus\n");
    EXPECT_EQ(rig.svc.store().get(kResolvedKey), "RG35XX Plus");
    EXPECT_TRUE(rig.svc.logged("host name rg35xx-plus"));
    EXPECT_TRUE(rig.svc.spawned.empty());   // no Bluetooth: nothing started
}

TEST(SystemName, AChangeSetsTheHostNameAndTheBluetoothName) {
    Rig rig;
    bluetoothRuns(rig);
    rig.svc.store().set(kNameKey, "Living Room");
    rig.start(makeSystemNameModule());
    EXPECT_EQ(rig.svc.read(kFakeHostname), "living-room\n");
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    EXPECT_EQ(rig.svc.spawned[0].argv, aliasCall("Living Room"));
    ASSERT_TRUE(rig.svc.finish(0, 0));
    EXPECT_TRUE(rig.svc.logged("Bluetooth name Living Room"));

    rig.setKey(kNameKey, "Kris's Pad");
    EXPECT_EQ(rig.svc.read(kFakeHostname), "kris-s-pad\n");
    EXPECT_EQ(rig.svc.store().get(kResolvedKey), "Kris's Pad");
    ASSERT_EQ(rig.svc.spawned.size(), 2u);
    EXPECT_EQ(rig.svc.spawned[1].argv, aliasCall("Kris's Pad"));
}

TEST(SystemName, AChangeDuringARunAsksOnceMoreWithTheNewestName) {
    Rig rig;
    bluetoothRuns(rig);
    rig.start(makeSystemNameModule());
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    rig.setKey(kNameKey, "One");
    rig.setKey(kNameKey, "Two");
    EXPECT_EQ(rig.svc.spawned.size(), 1u);
    ASSERT_TRUE(rig.svc.finish(0, 0));
    ASSERT_EQ(rig.svc.spawned.size(), 2u);
    EXPECT_EQ(rig.svc.spawned[1].argv, aliasCall("Two"));
}

TEST(SystemName, AControllerNotThereYetIsAskedAgainAFewTimes) {
    Rig rig;
    bluetoothRuns(rig);
    rig.svc.store().set(kNameKey, "Pad");
    rig.start(makeSystemNameModule());
    for (int i = 0; i < kTries; ++i) {
        ASSERT_EQ(rig.svc.spawned.size(), static_cast<size_t>(i + 1));
        ASSERT_TRUE(rig.svc.finish(i, 1));
        rig.advance(kRetryMs);
    }
    EXPECT_EQ(rig.svc.spawned.size(), static_cast<size_t>(kTries));
    EXPECT_TRUE(rig.svc.logged("Bluetooth name not set: bluetoothctl exit 1"));
}

TEST(SystemName, NoBluetoothctlStopsAsking) {
    Rig rig;
    bluetoothRuns(rig);
    rig.start(makeSystemNameModule());
    ASSERT_TRUE(rig.svc.finish(0, 127));
    rig.advance(kRetryMs * 5);
    EXPECT_EQ(rig.svc.spawned.size(), 1u);
    EXPECT_TRUE(rig.svc.logged("no bluetoothctl"));
}

TEST(SystemName, BluetoothTurnedOnLaterGetsTheName) {
    Rig rig;
    rig.svc.store().set(kNameKey, "Pad");
    rig.start(makeSystemNameModule());
    EXPECT_TRUE(rig.svc.spawned.empty());
    // The switch turns on, then bluetoothd comes up and the agent says it is ready.
    rig.svc.store().set(kHasBluetooth, "true");
    rig.setKey(kBtEnabled, "1");
    EXPECT_TRUE(rig.svc.spawned.empty());   // bluetoothd is not up yet
    rig.svc.write("/run/bluetoothd.pid", "4242\n");
    rig.svc.write("/proc/4242/comm", "bluetoothd\n");
    rig.setKey(kAgentReady, "1");
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    EXPECT_EQ(rig.svc.spawned[0].argv, aliasCall("Pad"));
}

TEST(SystemName, AReusedPidIsNotBluetoothd) {
    Rig rig;
    rig.svc.store().set(kHasBluetooth, "true");
    rig.svc.store().set(kBtEnabled, "1");
    rig.svc.write("/run/bluetoothd.pid", "4242\n");
    rig.svc.write("/proc/4242/comm", "sh\n");
    rig.start(makeSystemNameModule());
    EXPECT_TRUE(rig.svc.spawned.empty());
}
