// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Wired module (modules/Wired.h, DECISIONS.md CU-FIRST-BOOT-9 to 12): which interfaces are a
// wired network, when it starts, and the script runs a cable, an adapter and a wake give, over a
// fake /sys/class/net.
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "modules/Wired.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;

namespace {

constexpr const char* kDone = "sys.thimsy.boot.deferred_done";
using Runs = std::vector<std::string>;

void adapter(Rig& rig, const std::string& name, int ifindex, const char* carrier, int changes,
             const std::string& devtype = "") {
    const std::string d = "/sys/class/net/" + name + "/";
    ASSERT_TRUE(rig.svc.write(d + "ifindex", std::to_string(ifindex) + "\n"));
    ASSERT_TRUE(rig.svc.write(d + "carrier", std::string(carrier) + "\n"));
    ASSERT_TRUE(rig.svc.write(d + "carrier_changes", std::to_string(changes) + "\n"));
    ASSERT_TRUE(rig.svc.write(d + "uevent", (devtype.empty() ? "" : "DEVTYPE=" + devtype + "\n") + "INTERFACE=" + name + "\n"));
}

// The kernel says something changed; the look follows once it has settled.
void changed(Rig& rig) {
    Uevent ev;
    ev.action = "change";
    ev.subsystem = "net";
    rig.host->uevent(ev);
    rig.advance(wired::kSettleMs);
}

// Ends every script as it is started; the runs so far ("eth0 link", ...).
Runs settle(Rig& rig) {
    for (size_t i = 0; i < rig.svc.spawned.size(); ++i) rig.svc.finish(i, 0);
    return rig.svc.spawnedArgs(2);
}

void startUp(Rig& rig) {
    rig.start(makeWiredModule());
    ASSERT_TRUE(rig.running("Wired"));
    rig.setKey(kDone, "1");
}

}  // namespace

TEST(Wired, NamesAsAndroids) {
    EXPECT_TRUE(wired::wiredName("eth0"));
    EXPECT_TRUE(wired::wiredName("eth9"));
    for (const char* n : {"eth10", "eth", "ethx", "usb0", "rndis0", "ncm0", "wlan0", "lo", "veth0", ""})
        EXPECT_FALSE(wired::wiredName(n)) << n;
}

TEST(Wired, ACableAtStartAsksForAnAddressOnceTheDeferredServicesRan) {
    Rig rig;
    adapter(rig, "eth0", 2, "1", 2);
    rig.start(makeWiredModule());
    changed(rig);
    EXPECT_TRUE(rig.svc.spawned.empty());   // before Nano's first frame nothing runs
    rig.setKey(kDone, "0");
    EXPECT_TRUE(rig.svc.spawned.empty());
    rig.setKey(kDone, "1");
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    EXPECT_EQ(rig.svc.spawned[0].argv[1], rig.svc.root() + "/usr/share/thimsy/net/wired-action");
    EXPECT_EQ(settle(rig), (Runs{"eth0 link", "eth0 up"}));
    changed(rig);   // nothing is different
    EXPECT_EQ(settle(rig).size(), 2u);
}

TEST(Wired, ARespawnedSessionStartsAtOnceAndTakesDownWhatIsLeft) {
    Rig rig;
    rig.svc.store().set(kDone, "1");
    ASSERT_TRUE(rig.svc.write("/run/thimsy/net/resolv.eth0", "nameserver 192.168.1.1\n"));
    ASSERT_TRUE(rig.svc.write("/run/thimsy/net/resolv.eth1", "nameserver 192.168.1.1\n"));
    ASSERT_TRUE(rig.svc.write("/run/thimsy/net/resolv.wifi", "nameserver 192.168.1.1\n"));
    adapter(rig, "eth0", 2, "1", 2);
    rig.start(makeWiredModule());
    // eth1's adapter went while no session ran.
    EXPECT_EQ(settle(rig), (Runs{"eth0 down", "eth0 link", "eth0 up", "eth1 down"}));
}

TEST(Wired, TheCablePluggedLaterAndPulled) {
    Rig rig;
    startUp(rig);
    EXPECT_TRUE(rig.svc.spawned.empty());
    adapter(rig, "eth0", 5, "", 0);   // plugged in, its link not up: carrier cannot be read
    changed(rig);
    EXPECT_EQ(settle(rig), (Runs{"eth0 link"}));
    adapter(rig, "eth0", 5, "0", 1);
    changed(rig);
    EXPECT_EQ(settle(rig), (Runs{"eth0 link"}));
    adapter(rig, "eth0", 5, "1", 2);
    changed(rig);
    EXPECT_EQ(settle(rig), (Runs{"eth0 link", "eth0 up"}));
    adapter(rig, "eth0", 5, "0", 3);
    changed(rig);
    EXPECT_EQ(settle(rig), (Runs{"eth0 link", "eth0 up", "eth0 down"}));
    adapter(rig, "eth0", 5, "1", 4);
    changed(rig);
    EXPECT_EQ(settle(rig).back(), "eth0 up");
}

TEST(Wired, ACableIsSeenByTheKernelsLinkMessages) {
    Rig rig;
    rig.svc.realHw = true;
    startUp(rig);
    ASSERT_EQ(rig.svc.watched.size(), 1u);
    adapter(rig, "eth0", 5, "0", 1);
    const int fd = *rig.svc.watched.begin();
    rig.host->fdReady(fd);
    rig.advance(wired::kSettleMs - 100);
    rig.host->fdReady(fd);   // a second message does not put the look off
    EXPECT_TRUE(rig.svc.spawned.empty());
    rig.advance(100);
    EXPECT_EQ(rig.svc.spawnedArgs(2), (Runs{"eth0 link"}));
    rig.host->stop();
    EXPECT_TRUE(rig.svc.watched.empty());
}

TEST(Wired, TheAdapterPulled) {
    Rig rig;
    adapter(rig, "eth0", 5, "1", 2);
    startUp(rig);
    settle(rig);
    removeTree(rig.svc.root() + "/sys/class/net/eth0");
    changed(rig);
    EXPECT_EQ(settle(rig), (Runs{"eth0 link", "eth0 up", "eth0 down"}));
    changed(rig);
    EXPECT_EQ(settle(rig).size(), 3u);
}

TEST(Wired, ACableMovedBetweenTwoLooksIsAnotherNetwork) {
    Rig rig;
    adapter(rig, "eth0", 5, "1", 2);
    startUp(rig);
    settle(rig);
    adapter(rig, "eth0", 5, "1", 4);   // out and in again
    changed(rig);
    EXPECT_EQ(settle(rig), (Runs{"eth0 link", "eth0 up", "eth0 up"}));
    adapter(rig, "eth0", 6, "1", 1);   // another adapter under the same name
    changed(rig);
    EXPECT_EQ(settle(rig), (Runs{"eth0 link", "eth0 up", "eth0 up", "eth0 down", "eth0 link", "eth0 up"}));
}

TEST(Wired, TheGadgetWifiAndOtherLinksAreLeftAlone) {
    Rig rig;
    adapter(rig, "usb0", 3, "1", 2, "gadget");
    adapter(rig, "eth1", 4, "1", 2, "gadget");
    adapter(rig, "eth2", 5, "1", 2, "wlan");
    adapter(rig, "usb1", 6, "1", 2);
    adapter(rig, "rndis0", 7, "1", 2);
    adapter(rig, "wlan0", 8, "1", 2, "wlan");
    adapter(rig, "lo", 1, "1", 0);
    startUp(rig);
    changed(rig);
    EXPECT_TRUE(rig.svc.spawned.empty());
}

TEST(Wired, AWakeAsksAnewOnlyWhereACableIs) {
    Rig rig;
    adapter(rig, "eth0", 5, "1", 2);
    adapter(rig, "eth1", 6, "0", 1);
    startUp(rig);
    EXPECT_EQ(settle(rig), (Runs{"eth0 link", "eth0 up", "eth1 link"}));
    rig.wake();
    rig.advance(wired::kSettleMs);
    EXPECT_EQ(settle(rig), (Runs{"eth0 link", "eth0 up", "eth1 link", "eth0 up"}));
}

TEST(Wired, AirplaneModeDoesNotTouchIt) {
    Rig rig;
    rig.svc.store().set("persist.thimsy.airplane", "1");
    adapter(rig, "eth0", 5, "1", 2);
    startUp(rig);
    EXPECT_EQ(settle(rig), (Runs{"eth0 link", "eth0 up"}));
}

TEST(Wired, OneScriptAtATimeAndAStuckOneIsEnded) {
    Rig rig;
    adapter(rig, "eth0", 5, "1", 2);
    startUp(rig);
    changed(rig);
    EXPECT_EQ(rig.svc.spawnedArgs(2), (Runs{"eth0 link"}));
    rig.advance(wired::kScriptMs);
    EXPECT_TRUE(rig.svc.logged("eth0 link: still running after 30 s; ended"));
    EXPECT_EQ(rig.svc.spawnedArgs(2), (Runs{"eth0 link", "eth0 up"}));
    rig.svc.finish(0, 0);   // the first one's late end changes nothing
    EXPECT_EQ(rig.svc.spawned.size(), 2u);
}

TEST(Wired, AFailedScriptIsLoggedAndNotRepeatedByItself) {
    Rig rig;
    adapter(rig, "eth0", 5, "0", 1);
    startUp(rig);
    rig.svc.finish(0, 1);
    EXPECT_TRUE(rig.svc.logged("eth0 link: exit 1"));
    EXPECT_EQ(rig.svc.spawned.size(), 1u);
    rig.svc.failSpawn = true;
    adapter(rig, "eth0", 5, "1", 2);
    changed(rig);
    EXPECT_TRUE(rig.svc.logged("eth0 up: could not start the script"));
}
