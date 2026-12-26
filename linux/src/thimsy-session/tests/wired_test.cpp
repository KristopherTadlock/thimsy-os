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
constexpr const char* kFrame = wired::kFirstFrameKey;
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
    rig.setKey(kFrame, "1");
}

}  // namespace

TEST(Wired, NamesAsAndroids) {
    EXPECT_TRUE(wired::wiredName("eth0"));
    EXPECT_TRUE(wired::wiredName("eth9"));
    for (const char* n : {"eth10", "eth", "ethx", "usb0", "rndis0", "ncm0", "wlan0", "lo", "veth0", ""})
        EXPECT_FALSE(wired::wiredName(n)) << n;
}

TEST(Wired, ACableAtStartAsksForAnAddressAtNanosFirstFrame) {
    Rig rig;
    adapter(rig, "eth0", 2, "1", 2);
    rig.start(makeWiredModule());
    changed(rig);
    EXPECT_TRUE(rig.svc.spawned.empty());   // before Nano's first frame nothing runs
    rig.setKey(kFrame, "0");
    EXPECT_TRUE(rig.svc.spawned.empty());
    rig.setKey(kFrame, "1");   // rcD, which starts now too, is not waited for
    ASSERT_EQ(rig.svc.spawned.size(), 1u);
    EXPECT_EQ(rig.svc.spawned[0].argv[1], rig.svc.root() + "/usr/share/thimsy/net/wired-action");
    EXPECT_EQ(settle(rig), (Runs{"eth0 link", "eth0 up"}));
    changed(rig);   // nothing is different
    EXPECT_EQ(settle(rig).size(), 2u);
    rig.setKey(kDone, "1");
    rig.setKey(kFrame, "0");   // Nano starts again
    rig.setKey(kFrame, "1");
    EXPECT_EQ(settle(rig).size(), 2u);
}

TEST(Wired, WithNoFirstFrameItStartsAtRcDsEnd) {
    Rig rig;
    adapter(rig, "eth0", 2, "1", 2);
    rig.start(makeWiredModule());
    rig.setKey(kDone, "1");
    EXPECT_EQ(settle(rig), (Runs{"eth0 link", "eth0 up"}));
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
    EXPECT_EQ(rig.svc.spawned.size(), 1u);
    rig.svc.finish(0, 0);   // its late end changes nothing
    rig.advance(wired::kRetryMs);
    EXPECT_EQ(settle(rig), (Runs{"eth0 link", "eth0 link", "eth0 up"}));
}

TEST(Wired, AFailedLinkIsTriedAgain) {
    // A USB driver that refuses to open just after the adapter was plugged in: without its link up the
    // kernel never sees the cable.
    Rig rig;
    adapter(rig, "eth0", 5, "", 0);
    startUp(rig);
    rig.svc.finish(0, 1);
    EXPECT_TRUE(rig.svc.logged("eth0 link: exit 1"));
    changed(rig);   // other news in between does not hurry it
    EXPECT_EQ(rig.svc.spawned.size(), 1u);
    rig.advance(wired::kRetryMs);
    ASSERT_EQ(rig.svc.spawned.size(), 2u);
    adapter(rig, "eth0", 5, "1", 1);
    EXPECT_EQ(settle(rig), (Runs{"eth0 link", "eth0 link", "eth0 up"}));
}

TEST(Wired, AfterThreeMoreTriesAFailingScriptWaitsForAChange) {
    Rig rig;
    adapter(rig, "eth0", 5, "0", 1);
    startUp(rig);
    for (int i = 0; i < 10; ++i) {
        if (rig.svc.spawned.size() > static_cast<size_t>(i)) rig.svc.finish(i, 1);
        rig.advance(wired::kRetryMs);
    }
    EXPECT_EQ(rig.svc.spawned.size(), 1u + wired::kRetries);
    EXPECT_TRUE(rig.svc.logged("eth0 link: given up until something changes"));
    adapter(rig, "eth0", 6, "1", 1);   // plugged in again
    changed(rig);
    rig.svc.finish(rig.svc.spawned.size() - 1, 0);
    EXPECT_EQ(rig.svc.spawnedArgs(2).back(), "eth0 up");
}

namespace {

// eth0's link fails until it is given up.
void giveUpTheLink(Rig& rig) {
    for (int i = 0; i <= wired::kRetries; ++i) {
        ASSERT_EQ(rig.svc.spawnedArgs(2).back(), "eth0 link");
        rig.svc.finish(rig.svc.spawned.size() - 1, 1);
        rig.advance(wired::kRetryMs);
    }
    ASSERT_EQ(rig.svc.spawned.size(), 1u + wired::kRetries);
    ASSERT_TRUE(rig.svc.logged("eth0 link: given up until something changes"));
}

}  // namespace

TEST(Wired, ALinkGivenUpIsTriedAgainAtAWake) {
    Rig rig;
    adapter(rig, "eth0", 5, "", 0);
    startUp(rig);
    giveUpTheLink(rig);
    const size_t n = rig.svc.spawned.size();
    rig.wake();
    rig.advance(wired::kSettleMs);
    ASSERT_EQ(rig.svc.spawned.size(), n + 1);
    adapter(rig, "eth0", 5, "1", 1);   // the same adapter, its link up now
    rig.svc.finish(n, 0);
    rig.svc.finish(n + 1, 0);
    const Runs runs = rig.svc.spawnedArgs(2);
    EXPECT_EQ(Runs(runs.begin() + n, runs.end()), (Runs{"eth0 link", "eth0 up"}));
    changed(rig);   // it is no longer one that was given up
    EXPECT_EQ(rig.svc.spawned.size(), n + 2);
}

TEST(Wired, ALinkGivenUpIsTriedAgainWhenAnInterfaceComesAndMayBeGivenUpAgain) {
    Rig rig;
    adapter(rig, "eth0", 5, "", 0);
    startUp(rig);
    giveUpTheLink(rig);
    const size_t n = rig.svc.spawned.size();
    changed(rig);
    for (size_t i = n; i < rig.svc.spawned.size(); ++i) {
        rig.svc.finish(i, 1);
        rig.advance(wired::kRetryMs);
    }
    EXPECT_EQ(rig.svc.spawned.size(), 2 * n);
    EXPECT_EQ(rig.svc.spawnedArgs(2).back(), "eth0 link");
}

TEST(Wired, ALinkGivenUpIsNotTriedAtEveryNetlinkMessage) {
    // A Wi-Fi scan gives them too: it would never end.
    Rig rig;
    rig.svc.realHw = true;
    adapter(rig, "eth0", 5, "", 0);
    startUp(rig);
    giveUpTheLink(rig);
    const size_t n = rig.svc.spawned.size();
    ASSERT_EQ(rig.svc.watched.size(), 1u);
    rig.host->fdReady(*rig.svc.watched.begin());
    rig.advance(wired::kSettleMs);
    EXPECT_EQ(rig.svc.spawned.size(), n);
}

TEST(Wired, ALinkGivenUpAndPluggedInAgainIsAnAdapterLikeAnyOther) {
    Rig rig;
    adapter(rig, "eth0", 5, "", 0);
    startUp(rig);
    giveUpTheLink(rig);
    const size_t n = rig.svc.spawned.size();
    adapter(rig, "eth0", 6, "1", 1);
    changed(rig);
    rig.svc.finish(n, 0);
    rig.svc.finish(n + 1, 0);
    changed(rig);
    const Runs runs = rig.svc.spawnedArgs(2);
    EXPECT_EQ(Runs(runs.begin() + n, runs.end()), (Runs{"eth0 link", "eth0 up"}));
}

TEST(Wired, AScriptThatCouldNotStartIsTriedAgainAndHoldsNoOtherAdapterUp) {
    Rig rig;
    adapter(rig, "eth0", 5, "0", 1);
    startUp(rig);
    settle(rig);
    adapter(rig, "eth0", 5, "1", 2);
    rig.svc.failSpawn = true;
    changed(rig);
    EXPECT_TRUE(rig.svc.logged("eth0 up: could not start the script"));
    rig.svc.failSpawn = false;
    adapter(rig, "eth1", 6, "1", 1);
    changed(rig);
    EXPECT_EQ(settle(rig), (Runs{"eth0 link", "eth1 link", "eth1 up"}));
    rig.advance(wired::kRetryMs);
    EXPECT_EQ(settle(rig).back(), "eth0 up");
}

TEST(Wired, AFailedDownIsTriedAgain) {
    Rig rig;
    adapter(rig, "eth0", 5, "1", 2);
    startUp(rig);
    settle(rig);
    adapter(rig, "eth0", 5, "0", 3);
    changed(rig);
    rig.svc.finish(2, 1);
    rig.advance(wired::kRetryMs);
    EXPECT_EQ(settle(rig), (Runs{"eth0 link", "eth0 up", "eth0 down", "eth0 down"}));
}
