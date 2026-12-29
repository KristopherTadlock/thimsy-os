// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// NanoSwapPlan: the arithmetic of compressed memory and of the swap file on the games drive
// (docs/linux/DECISIONS.md CU-MEMORY). No system calls and no clock of its own: what is asked is what
// is given. On Linux thimsy-session's Swap module decides with it when something is to be done, and
// thimsy-swap, which does it, how much. Android does not include it yet; its sizes are meant to be the
// same there. Header-only and dual-licensed, as NanoWriteBufferCap.h is and for the same reason.
//
// The words used here:
//   area   the swap area, as large as the memory (MemTotal). A page in it is held compressed in memory
//          or lies on the card, never both, so the file can never be larger than the memory.
//   file   the part of the area the file on the games drive has room for now; 0 when there is none.
//   used   the blocks of 4 KiB in the file that hold a page.
//   peak   one more than the highest block that may be in use: the file can be cut down to it.
//   low    the free memory (MemAvailable) below which old pages go to the card.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace android {
namespace swapplan {

constexpr int64_t kKiB = 1024;
constexpr int64_t kMiB = 1024 * kKiB;
constexpr int64_t kGiB = 1024 * kMiB;
constexpr int64_t kPage = 4 * kKiB;
constexpr int64_t kStepBytes = 4 * kMiB;       // written in one go, then a pause
constexpr int64_t kStepPages = kStepBytes / kPage;
constexpr int64_t kWindowPages = 4 * kStepPages;   // looked through at once when any age will do

inline int64_t minOf(int64_t a, int64_t b) { return a < b ? a : b; }
inline int64_t maxOf(int64_t a, int64_t b) { return a > b ? a : b; }
inline int64_t clampOf(int64_t v, int64_t lo, int64_t hi) { return minOf(maxOf(v, lo), hi); }
inline int64_t downTo(int64_t v, int64_t unit) { return v / unit * unit; }
inline int64_t upTo(int64_t v, int64_t unit) { return (v + unit - 1) / unit * unit; }

// ---- Sizes ----

// The owner's rule: at most the main memory.
inline int64_t areaBytes(int64_t memTotal) { return memTotal <= 0 ? 0 : downTo(memTotal, kPage); }

// The owner's rule: 5 % of the drive or 1 GB, whichever is greater, always stays free.
inline int64_t reserveBytes(int64_t driveTotal) { return maxOf(driveTotal / 20, kGiB); }

// How much the file grows by.
inline int64_t growBytes(int64_t area) { return clampOf(downTo(area / 16, kMiB), 64 * kMiB, 256 * kMiB); }

// Below this much free memory, old pages go to the card.
inline int64_t lowBytes(int64_t area) { return clampOf(area / 8, 128 * kMiB, kGiB); }

// The file's next size, or `file` when it cannot grow: a whole step, less when the drive has less to
// give, and nothing under one write step. gaveBack: the file was cut because the drive was short, so
// it grows again only when there is clearly more room (or it would grow and shrink in turn).
inline int64_t nextFileBytes(int64_t file, int64_t area, int64_t driveFree, int64_t driveTotal, bool gaveBack) {
    if (file >= area) return file;
    const int64_t spare = driveFree - reserveBytes(driveTotal);
    const int64_t step = growBytes(area);
    if (gaveBack && spare < 2 * step) return file;
    const int64_t want = minOf(step, area - file);
    if (spare >= want) return file + want;
    const int64_t less = downTo(spare, kStepBytes);
    return less >= 2 * kStepBytes ? file + less : file;
}

// The drive has less free than must stay free: the file gives back what it can.
inline bool driveShort(int64_t driveFree, int64_t driveTotal) { return driveFree < reserveBytes(driveTotal); }

// ---- Blocks ----
// The kernel puts a page into the lowest free block, so after a step of `step` pages no block above
// used + step was taken (one more on kernels that never use block 0).

inline bool stepFits(int64_t used, int64_t step, int64_t file, int64_t area) {
    return file > 0 && (file >= area || (used + step + 1) * kPage <= file);
}
inline int64_t peakAfter(int64_t peak, int64_t used, int64_t step, int64_t file) {
    return minOf(maxOf(peak, used + step + 1), file / kPage);
}
// What the file can be cut down to.
inline int64_t trimmedBytes(int64_t used, int64_t peak, int64_t file) {
    return used == 0 ? 0 : minOf(upTo(peak * kPage, kMiB), file);
}

// ---- When ----

// 0: nothing. 1: under the mark. 2: under half of it. 3: under a quarter, a program is about to wait.
inline int levelOf(int64_t avail, int64_t area) {
    const int64_t low = lowBytes(area);
    if (avail < low / 4) return 3;
    if (avail < low / 2) return 2;
    return avail < low ? 1 : 0;
}
inline bool enough(int64_t avail, int64_t area) { return avail >= lowBytes(area) + lowBytes(area) / 2; }

// Writing only helps when compressed memory holds something worth moving; level 3 tries all the same.
inline bool worthWriting(int level, int64_t zramMem, int64_t area) {
    return level >= 3 || (level > 0 && zramMem >= lowBytes(area) / 2);
}

// How long until the next look at the free memory. Nothing looks while the device sleeps.
inline int64_t lookMs(bool launchOpen, int64_t avail, int64_t area) {
    if (avail < lowBytes(area) / 2) return 1000;
    return launchOpen ? 5000 : 30000;
}

// vm.swappiness: little while there is memory (a game's own data stays where it is), much once there
// is not; between the two marks it stays as it is.
constexpr int kSwappinessCalm = 10;
constexpr int kSwappinessShort = 100;
inline int swappinessFor(int64_t avail, int64_t area, int now) {
    const int64_t low = lowBytes(area);
    if (avail < 2 * low) return kSwappinessShort;
    if (avail >= 2 * low + low / 2) return kSwappinessCalm;
    return now == kSwappinessShort ? kSwappinessShort : kSwappinessCalm;
}

// The rest after a step: as long as the step took, so the card is free at least half of the time.
inline int64_t pauseMs(int level, int64_t tookMs) { return level >= 3 ? 0 : clampOf(tookMs, level == 2 ? 0 : 1000, 10000); }

// ---- Ages ----
// Pages not touched for this long, the oldest first, in seconds the device was awake.
constexpr int64_t kAges[] = {4 * 3600, 3600, 1800, 600, 120, 10};
constexpr size_t kAgeCount = sizeof(kAges) / sizeof(kAges[0]);
// How many of them a level may use. Level 3 then takes any page.
inline size_t agesFor(int level) { return level <= 0 ? 0 : level == 1 ? 4 : level == 2 ? 5 : kAgeCount; }

// The kernel counts a page's age with the time asleep; the ages above are without it. Told the two
// clocks at every look (awake: CLOCK_MONOTONIC, boot: CLOCK_BOOTTIME, in seconds), this knows the
// sleeps. A sleep counts from the look that saw it, so an age is never too short.
class AgeClock {
 public:
    void look(int64_t awake, int64_t boot) {
        const int64_t asleep = boot - awake;
        if (asleep <= asleep_) return;
        if (count_ == kKept) {   // the two oldest become one, at the later time
            at_[1].slept += at_[0].slept;
            for (size_t i = 1; i < count_; ++i) at_[i - 1] = at_[i];
            --count_;
        }
        at_[count_].awake = awake;
        at_[count_].slept = asleep - asleep_;
        ++count_;
        asleep_ = asleep;
    }
    // The age to ask the kernel for; 0: nothing can be that old yet (it would take the question for a
    // wish to do nothing, so it is not asked).
    int64_t kernelAge(int64_t age, int64_t awake, int64_t boot) const {
        int64_t a = age;
        for (size_t i = 0; i < count_; ++i) {
            if (at_[i].awake > awake - age) a += at_[i].slept;
        }
        return age >= awake || a >= boot ? 0 : a;
    }

 private:
    struct Slept {
        int64_t awake;
        int64_t slept;
    };
    static constexpr size_t kKept = 32;
    Slept at_[kKept] = {};
    size_t count_ = 0;
    int64_t asleep_ = 0;
};

// ---- The card's wear ----
// At most one area's worth in an hour, and as much again only while a program is about to wait.
class HourBudget {
 public:
    void add(int64_t awakeSeconds, int64_t bytes) {
        const int64_t slot = awakeSeconds / kSlotSeconds;
        Slot& s = slots_[slot % kSlots];
        if (s.slot != slot) s = Slot{slot, 0};
        s.bytes += bytes;
    }
    int64_t left(int64_t awakeSeconds, int64_t area, bool urgent) const {
        const int64_t now = awakeSeconds / kSlotSeconds;
        int64_t sum = 0;
        for (const Slot& s : slots_) {
            if (s.slot > now - kSlots && s.slot <= now) sum += s.bytes;
        }
        return maxOf((urgent ? 2 * area : area) - sum, 0);
    }

 private:
    static constexpr int64_t kSlotSeconds = 300;
    static constexpr int64_t kSlots = 12;
    struct Slot {
        int64_t slot = -kSlots;
        int64_t bytes = 0;
    };
    Slot slots_[kSlots];
};

// ---- Bringing everything back ----
// Everything on the card and in compressed memory is read back and the file goes, with a new key
// after. Only at home with nothing kept running, when it fits with room to spare, and when it is
// worth it: the drive is short, or little of the file is in use.
constexpr int64_t kFoldHomeMs = 60 * 1000;
constexpr int64_t kFoldAgainMs = 10 * 60 * 1000;
inline bool foldWanted(int64_t stored, int64_t avail, int64_t used, int64_t file, int64_t area, bool shortDrive) {
    if (file <= 0 || used <= 0) return false;   // a file with nothing in it goes without this
    if (avail < stored + lowBytes(area)) return false;
    return shortDrive || used * kPage * 4 <= file;
}

// ---- The setting ----
// persist.gammaos.swap.size_mb: "auto", or "0" for off. A size in MB is an older version's, from when
// the file had a fixed size: it meant "on".
constexpr const char* kSettingKey = "persist.gammaos.swap.size_mb";
constexpr const char* kSettingAuto = "auto";
inline bool settingOn(const char* v) {
    if (!v || !*v) return true;
    for (const char* p = v; *p; ++p) {
        if (*p != '0') return true;
    }
    return false;
}

}  // namespace swapplan
}  // namespace android
