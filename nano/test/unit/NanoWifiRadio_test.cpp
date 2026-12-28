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

// The Wi-Fi radio just switched on and the scan the player asked for (NanoWifiRadio.h): the first
// setup on the RG ARC-D scanned with the radio off and showed an empty "Wi-Fi is off" list.

#include <gtest/gtest.h>

#include <vector>

#include "NanoWifiRadio.h"

using namespace nanowifi;

TEST(WifiRadio, ASwitchedRadioIsShownAsAskedUntilItsTimeIsUp) {
    EXPECT_TRUE(radioShown(false, 1, 1000, 13000));    // still coming on: not "Wi-Fi is off"
    EXPECT_TRUE(radioPending(1, 1000, 13000));
    EXPECT_FALSE(radioShown(false, 1, 13000, 13000));  // it never came: the truth
    EXPECT_FALSE(radioPending(1, 13000, 13000));
    EXPECT_FALSE(radioShown(true, 0, 1000, 13000));    // the same for off
}

TEST(WifiRadio, NothingAskedShowsWhatIsReported) {
    EXPECT_TRUE(radioShown(true, -1, 1000, 13000));
    EXPECT_FALSE(radioShown(false, -1, 1000, 13000));
    EXPECT_FALSE(radioPending(-1, 1000, 13000));
}

TEST(WifiRadio, TheScanPageWaitsForTheFirstNetworksOfARadioItTurnedOn) {
    EXPECT_FALSE(scanPageDone(2500, 2500, true, 0, true));   // the empty list the player saw
    EXPECT_FALSE(scanPageDone(9000, 2500, true, 0, true));
    EXPECT_TRUE(scanPageDone(6000, 2500, true, 4, true));
    EXPECT_FALSE(scanPageDone(1000, 2500, true, 4, true));   // never shorter than its dwell
}

TEST(WifiRadio, TheScanPageEndsWhenNothingComes) {
    EXPECT_TRUE(scanPageDone(kScanPageMaxMs, 2500, true, 0, true));
    EXPECT_TRUE(scanPageDone(2500, 2500, true, 0, false));   // the scan is over
}

TEST(WifiRadio, ARadioThatWasOnKeepsTheShortDwell) {
    EXPECT_FALSE(scanPageDone(2499, 2500, false, 0, true));
    EXPECT_TRUE(scanPageDone(2500, 2500, false, 0, true));
}

TEST(WifiRadio, AScanWithTheRadioOnRunsAsBefore) {
    // A scan, 3 s, a look; then 30 looks 3 s apart with a scan at the first and every fifth after it.
    ScanPlan p;
    std::vector<int> scans;
    int n = 0;
    for (;; n++) {
        const ScanPlan::Step s = p.next(true, false, 0);
        if (s.done) break;
        EXPECT_EQ(s.tenths, 30);
        if (s.scan) scans.push_back(n);
        ASSERT_LT(n, 100);
    }
    EXPECT_EQ(n, 31);
    EXPECT_EQ(scans, (std::vector<int>{0, 1, 6, 11, 16, 21, 26}));
}

TEST(WifiRadio, NetworksEndTheScanAfterOneRound) {
    ScanPlan p;
    ScanPlan::Step s = p.next(true, false, 5);   // the last known list: a scan is still sent
    EXPECT_FALSE(s.done);
    EXPECT_TRUE(s.scan);
    EXPECT_TRUE(p.next(true, false, 5).done);
}

TEST(WifiRadio, ARadioThatComesOnIsScannedAtOnce) {
    ScanPlan p;
    EXPECT_TRUE(p.next(false, true, 0).scan);   // lost on Linux: nothing runs yet
    for (int i = 0; i < 4; i++) {
        const ScanPlan::Step s = p.next(false, true, 0);
        EXPECT_FALSE(s.done);
        EXPECT_FALSE(s.scan);
        EXPECT_EQ(s.tenths, 10);
    }
    ScanPlan::Step s = p.next(true, false, 0);
    EXPECT_TRUE(s.scan);
    EXPECT_EQ(s.tenths, 30);
    EXPECT_TRUE(p.next(true, false, 0).scan);   // and once more 3 s later
    EXPECT_TRUE(p.next(true, false, 3).done);
}

TEST(WifiRadio, SavedNetworksDoNotReplaceTheFirstScan) {
    // The radio comes on and the list has saved networks at once: the air is still looked at.
    ScanPlan p;
    (void)p.next(false, true, 0);
    ScanPlan::Step s = p.next(true, false, 2);
    EXPECT_FALSE(s.done);
    EXPECT_TRUE(s.scan);
    EXPECT_TRUE(p.next(true, false, 2).done);
}

TEST(WifiRadio, SavedNetworksOfARadioStillOffDoNotEndTheScan) {
    // Android's bridge may list the saved networks before the radio is on.
    ScanPlan p;
    (void)p.next(false, true, 2);
    for (int i = 0; i < 3; i++) {
        const ScanPlan::Step s = p.next(false, true, 2);
        EXPECT_FALSE(s.done);
        EXPECT_FALSE(s.scan);
    }
    EXPECT_TRUE(p.next(true, false, 2).scan);
    EXPECT_TRUE(p.next(true, false, 2).done);
    // The hold is over and the radio never came: the list stands as it is.
    ScanPlan q;
    (void)q.next(false, true, 2);
    EXPECT_TRUE(q.next(false, false, 2).done);
}

namespace {

// A connect's wait on a pretend clock: the radio comes on at ONAT, the hold ends at HOLD, a newer
// attempt takes over at NEWER.
struct Wait {
    int now = 0;
    bool waited;
    Wait(int onAt, int hold, int newer) {
        waited = waitForRadio([&] { return now < hold; }, [&] { return now >= onAt; },
                              [&] { return now < newer; }, [&](int ms) { now += ms; });
    }
};
constexpr int kNever = 1 << 30;

}  // namespace

TEST(WifiRadio, AConnectWaitsForARadioStillComingOn) {
    // The setup, a network entered by hand with Wi-Fi off.
    const Wait w(3000, (int)kRadioHoldMs, kNever);
    EXPECT_TRUE(w.waited);
    EXPECT_EQ(w.now, 3000);
}

TEST(WifiRadio, AConnectWithTheRadioOnDoesNotWait) {
    EXPECT_FALSE(Wait(0, (int)kRadioHoldMs, kNever).waited);
    EXPECT_FALSE(Wait(kNever, 0, kNever).waited);   // nobody switched it: no wait, the platform says why
}

TEST(WifiRadio, AConnectsWaitEnds) {
    EXPECT_EQ(Wait(kNever, (int)kRadioHoldMs, kNever).now, kRadioHoldMs);   // no Wi-Fi adapter
    EXPECT_EQ(Wait(kNever, (int)kRadioHoldMs, 2000).now, 2000);             // a newer attempt
}

TEST(WifiRadio, ARadioThatNeverComesEndsTheScan) {
    ScanPlan p;
    int n = 0;
    while (!p.next(false, n < 12, 0).done) ASSERT_LT(++n, 100);
    EXPECT_LE(n, 12 + 31);
}

TEST(WifiRadio, ARadioThatComesAndGoesEndsTheScan) {
    ScanPlan p;
    int n = 0;
    while (!p.next(n % 2 == 1, false, 0).done) ASSERT_LT(++n, 200);
}
