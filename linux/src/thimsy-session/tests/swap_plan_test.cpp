// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The swap file's sizes and times (nano/NanoSwapPlan.h; CU-MEMORY) and its cover's rules
// (core/SwapCover.h): one test for each concrete case.
#include <string>

#include "NanoSwapPlan.h"
#include "core/SwapCover.h"
#include "gtest/gtest.h"

using namespace android::swapplan;
using thimsy::session::swapDriveOf;
using thimsy::session::uncoveredMount;

namespace {
constexpr int64_t G = kGiB, M = kMiB;
}

TEST(SwapSizes, TheAreaIsTheMainMemoryAndNeverMore) {
    EXPECT_EQ(areaBytes(2 * G), 2 * G);
    EXPECT_EQ(areaBytes(2 * G + 4095), 2 * G);
    EXPECT_EQ(areaBytes(0), 0);
    EXPECT_EQ(areaBytes(-1), 0);
}

TEST(SwapSizes, TheDriveKeepsFivePercentOrOneGigabyteWhicheverIsMore) {
    EXPECT_EQ(reserveBytes(8 * G), G);          // 5 % is 410 MB
    EXPECT_EQ(reserveBytes(20 * G), G);         // the same either way
    EXPECT_EQ(reserveBytes(400 * G), 20 * G);
    EXPECT_FALSE(driveShort(20 * G, 400 * G));
    EXPECT_TRUE(driveShort(20 * G - 1, 400 * G));
}

TEST(SwapSizes, ByMemory) {
    struct Row {
        int64_t ram, low, grow;
    };
    for (const Row& r : {Row{G, 128 * M, 64 * M}, Row{2 * G, 256 * M, 128 * M}, Row{4 * G, 512 * M, 256 * M},
                         Row{8 * G, G, 256 * M}, Row{16 * G, G, 256 * M}, Row{512 * M, 128 * M, 64 * M}}) {
        EXPECT_EQ(lowBytes(r.ram), r.low);
        EXPECT_EQ(growBytes(r.ram), r.grow);
    }
}

TEST(SwapGrowth, FromNothingInStepsUpToTheMemory) {
    const int64_t area = 2 * G + 40 * M;
    int64_t file = 0;
    int steps = 0;
    while (nextFileBytes(file, area, 100 * G, 200 * G, false) != file) {
        file = nextFileBytes(file, area, 100 * G, 200 * G, false);
        ASSERT_LE(file, area);
        ASSERT_LT(++steps, 40);
    }
    EXPECT_EQ(file, area);   // the last step is what was left
    EXPECT_EQ(steps, 17);
}

TEST(SwapGrowth, StopsAtTheReserve) {
    const int64_t area = 2 * G, drive = 100 * G, keep = 5 * G;
    EXPECT_EQ(nextFileBytes(0, area, keep + 128 * M, drive, false), 128 * M);
    EXPECT_EQ(nextFileBytes(0, area, keep + 50 * M, drive, false), 48 * M);   // what there is
    EXPECT_EQ(nextFileBytes(0, area, keep + 7 * M, drive, false), 0);         // not worth it
    EXPECT_EQ(nextFileBytes(0, area, keep, drive, false), 0);
    EXPECT_EQ(nextFileBytes(64 * M, area, keep - G, drive, false), 64 * M);
}

TEST(SwapGrowth, AfterGivingBackItWaitsForClearlyMoreRoom) {
    const int64_t area = 2 * G, drive = 100 * G, keep = 5 * G;
    EXPECT_EQ(nextFileBytes(0, area, keep + 255 * M, drive, true), 0);
    EXPECT_EQ(nextFileBytes(0, area, keep + 256 * M, drive, true), 128 * M);
}

TEST(SwapBlocks, AStepFitsOnlyWhenEveryBlockItMayTakeIsInTheFile) {
    const int64_t file = 64 * M, blocks = file / kPage, area = G;
    EXPECT_FALSE(stepFits(0, kStepPages, 0, area));   // no file
    EXPECT_TRUE(stepFits(blocks - kStepPages - 1, kStepPages, file, area));
    EXPECT_FALSE(stepFits(blocks - kStepPages, kStepPages, file, area));   // block 0 may be left out
    EXPECT_TRUE(stepFits(area / kPage - 1, kStepPages, area, area));       // as large as the area: always
}

TEST(SwapBlocks, ThePeakNeverFallsWhileBlocksMayBeInUse) {
    EXPECT_EQ(peakAfter(0, 0, 1024, 64 * M), 1025);
    EXPECT_EQ(peakAfter(5000, 10, 1024, 64 * M), 5000);   // most were freed: the high ones may still be used
    EXPECT_EQ(peakAfter(0, 16000, 1024, 64 * M), 64 * M / kPage);
}

TEST(SwapBlocks, TheFileIsCutToThePeakAndGoesWhenEmpty) {
    EXPECT_EQ(trimmedBytes(0, 9000, 128 * M), 0);
    EXPECT_EQ(trimmedBytes(1, 1025, 128 * M), 5 * M);
    EXPECT_EQ(trimmedBytes(1, 128 * M / kPage, 128 * M), 128 * M);
}

TEST(SwapWhen, Levels) {
    const int64_t area = 2 * G;   // low 256 MB
    EXPECT_EQ(levelOf(256 * M, area), 0);
    EXPECT_EQ(levelOf(256 * M - 1, area), 1);
    EXPECT_EQ(levelOf(128 * M - 1, area), 2);
    EXPECT_EQ(levelOf(64 * M - 1, area), 3);
    EXPECT_FALSE(enough(383 * M, area));
    EXPECT_TRUE(enough(384 * M, area));
}

TEST(SwapWhen, WritingNeedsSomethingWorthMovingUnlessItIsPressing) {
    const int64_t area = 2 * G;
    EXPECT_FALSE(worthWriting(1, 127 * M, area));
    EXPECT_TRUE(worthWriting(2, 128 * M, area));
    EXPECT_TRUE(worthWriting(3, 0, area));
    EXPECT_FALSE(worthWriting(0, G, area));
}

TEST(SwapWhen, LooksMoreOftenTheLessThereIs) {
    EXPECT_EQ(lookMs(false, G, 2 * G), 30000);
    EXPECT_EQ(lookMs(true, G, 2 * G), 5000);
    EXPECT_EQ(lookMs(true, 127 * M, 2 * G), 1000);
    EXPECT_EQ(lookMs(false, 127 * M, 2 * G), 1000);
}

TEST(SwapWhen, SwappinessHasTwoMarksSoItDoesNotFlicker) {
    const int64_t area = 2 * G;
    EXPECT_EQ(swappinessFor(G, area, 60), kSwappinessCalm);   // the kernel's own value at the start
    EXPECT_EQ(swappinessFor(511 * M, area, kSwappinessCalm), kSwappinessShort);
    EXPECT_EQ(swappinessFor(600 * M, area, kSwappinessShort), kSwappinessShort);
    EXPECT_EQ(swappinessFor(600 * M, area, kSwappinessCalm), kSwappinessCalm);
    EXPECT_EQ(swappinessFor(640 * M, area, kSwappinessShort), kSwappinessCalm);
}

TEST(SwapWhen, TheCardRestsAtLeastAsLongAsAStepTook) {
    EXPECT_EQ(pauseMs(1, 100), 1000);
    EXPECT_EQ(pauseMs(1, 3000), 3000);
    EXPECT_EQ(pauseMs(2, 100), 100);
    EXPECT_EQ(pauseMs(3, 3000), 0);
    EXPECT_EQ(pauseMs(1, 3600000), 10000);
}

TEST(SwapAges, OldestFirstAndMoreOfThemTheMoreItPresses) {
    for (size_t i = 1; i < kAgeCount; ++i) EXPECT_LT(kAges[i], kAges[i - 1]);
    EXPECT_EQ(kAges[agesFor(1) - 1], 600);
    EXPECT_EQ(kAges[agesFor(2) - 1], 120);
    EXPECT_EQ(agesFor(3), kAgeCount);
    EXPECT_EQ(agesFor(0), size_t(0));
}

TEST(SwapAges, WithoutASleepTheKernelsAgeIsTheSame) {
    AgeClock c;
    c.look(5000, 5000);
    EXPECT_EQ(c.kernelAge(600, 5000, 5000), 600);
    EXPECT_EQ(c.kernelAge(5000, 5000, 5000), 0);   // nothing is as old as the start
}

TEST(SwapAges, ANightAsleepDoesNotMakeThePagesOld) {
    AgeClock c;
    c.look(3000, 3000);
    c.look(3010, 3010 + 28800);   // eight hours in between
    // Ten minutes awake, asked right after: the pages used before the sleep are not ten minutes old.
    EXPECT_EQ(c.kernelAge(600, 3010, 31810), 29400);
    // An hour later the sleep is no longer inside the ten minutes.
    EXPECT_EQ(c.kernelAge(600, 6700, 6700 + 28800), 600);
    EXPECT_EQ(c.kernelAge(3600, 6500, 6500 + 28800), 32400);
}

TEST(SwapAges, AfterARestartOfTheSessionEverySleepCountsAsJustNow) {
    AgeClock c;
    c.look(9000, 9000 + 50000);
    EXPECT_EQ(c.kernelAge(600, 9000, 59000), 50600);
}

TEST(SwapAges, ManySleepsAreKeptOnTheSafeSide) {
    AgeClock c;
    int64_t asleep = 0;
    for (int i = 1; i <= 100; ++i) {
        asleep += 100;
        c.look(1000 + i, 1000 + i + asleep);
    }
    EXPECT_EQ(c.kernelAge(600, 1100, 1100 + asleep), 600 + asleep);
}

TEST(SwapBudget, OneAreaAnHourAndAsMuchAgainWhenItPresses) {
    HourBudget b;
    EXPECT_EQ(b.left(0, G, false), G);
    b.add(10, 700 * M);
    b.add(900, 300 * M);
    EXPECT_EQ(b.left(1000, G, false), 24 * M);
    EXPECT_EQ(b.left(1000, G, true), G + 24 * M);
    b.add(1000, 2 * G);
    EXPECT_EQ(b.left(1000, G, true), 0);
    EXPECT_EQ(b.left(3600 + 600, G, false), 0);   // the first has passed, the other two not
    EXPECT_EQ(b.left(3600 + 1500, G, false), G);
}

TEST(SwapFold, OnlyWhenItFitsAndIsWorthIt) {
    const int64_t area = 2 * G, file = 256 * M, quarter = file / kPage / 4;
    EXPECT_TRUE(foldWanted(300 * M, 600 * M, quarter, file, area, false));
    EXPECT_FALSE(foldWanted(300 * M, 600 * M, quarter + 1, file, area, false));
    EXPECT_TRUE(foldWanted(300 * M, 600 * M, quarter + 1, file, area, true));   // the drive is short
    EXPECT_FALSE(foldWanted(300 * M, 555 * M, quarter, file, area, true));      // no room to spare
    EXPECT_FALSE(foldWanted(300 * M, G, 0, file, area, true));                  // an empty file just goes
    EXPECT_FALSE(foldWanted(300 * M, G, 0, 0, area, true));
}

TEST(SwapSetting, AutomaticUnlessOff) {
    for (const char* v : {"", "auto", "256", "4096", "1"}) EXPECT_TRUE(settingOn(v));
    EXPECT_TRUE(settingOn(nullptr));
    EXPECT_FALSE(settingOn("0"));
}

// ---- The cover ----

TEST(SwapCover, TheDriveIsTheBootCardsWritableExfatOne) {
    auto volume = [](const char* path, const char* fs, const char* state, bool boot, bool ro) {
        return std::string("{\"path\":\"") + path + "\",\"fs\":\"" + fs + "\",\"state\":\"" + state +
               "\",\"boot_disk\":" + (boot ? "true" : "false") + ",\"read_only\":" + (ro ? "true" : "false") + "}";
    };
    auto doc = [](const std::string& list) { return "{\"version\":1,\"volumes\":[" + list + "]}"; };
    EXPECT_EQ(swapDriveOf(doc(volume("/storage/SD2", "exfat", "mounted", false, false) + "," +
                              volume("/storage/GAMES", "exfat", "mounted", true, false))),
              "/storage/GAMES");
    EXPECT_EQ(swapDriveOf(doc(volume("/storage/GAMES", "ext4", "mounted", true, false))), "");
    EXPECT_EQ(swapDriveOf(doc(volume("/storage/GAMES", "exfat", "mounted", true, true))), "");
    EXPECT_EQ(swapDriveOf(doc(volume("/storage/GAMES", "exfat", "unmounted", true, false))), "");
    EXPECT_EQ(swapDriveOf("not json"), "");
}

TEST(SwapCover, EveryMountOfTheDriveNeedsItsOwn) {
    const std::string drive = "50 20 179:5 / /storage/GAMES rw - exfat /dev/mmcblk1p5 rw\n";
    const std::string cover = "60 50 0:44 / /storage/GAMES/.thimsy-swap ro - tmpfs tmpfs ro\n";
    const std::string slot = "70 20 179:5 / /run/thimsy/usb/slot0 rw - exfat /dev/mmcblk1p5 rw\n";
    const std::string slotCover = "71 70 0:45 / /run/thimsy/usb/slot0/.thimsy-swap ro - tmpfs tmpfs ro\n";
    EXPECT_EQ(uncoveredMount(drive + cover, "179:5"), "");
    EXPECT_EQ(uncoveredMount(drive, "179:5"), "/storage/GAMES");
    EXPECT_EQ(uncoveredMount(drive + cover + slot, "179:5"), "/run/thimsy/usb/slot0");
    EXPECT_EQ(uncoveredMount(drive + cover + slot + slotCover, "179:5"), "");
    EXPECT_EQ(uncoveredMount(drive, "179:9"), "");   // another drive
}

TEST(SwapCover, ACoverOnTheMountBelowDoesNotCount) {
    // The drive mounted again at the same place: the cover hangs on the lower one.
    EXPECT_EQ(uncoveredMount("50 20 179:5 / /storage/G rw - exfat d rw\n"
                             "60 50 0:44 / /storage/G/.thimsy-swap ro - tmpfs t ro\n"
                             "61 50 179:5 / /storage/G rw - exfat d rw\n",
                             "179:5"),
              "/storage/G");
}

TEST(SwapCover, AFolderBesideItIsFineAndTheFolderItselfIsNot) {
    EXPECT_EQ(uncoveredMount("50 20 179:5 /roms /roms rw - exfat d rw\n", "179:5"), "");
    EXPECT_EQ(uncoveredMount("50 20 179:5 /.thimsy-swap /x rw - exfat d rw\n", "179:5"), "/x");
    EXPECT_EQ(uncoveredMount("50 20 179:5 /.thimsy-swapped /x rw - exfat d rw\n", "179:5"), "");
}

