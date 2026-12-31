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

// NanoMenuMemory.h: which of the overlay's memory is kept in RAM for the Quick Menu, how much, and what a press
// of the function button reads in. The maps are written after what the two systems print; the last tests ask
// this process's own.
#include <gtest/gtest.h>

#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "NanoMenuMemory.h"

using namespace android::menumemory;

namespace {

const char kLinuxMaps[] =
    "5581e000-55c1e000 r-xp 00000000 b3:02 1201                               /usr/bin/nano\n"
    "55c2d000-55c4d000 r--p 003ff000 b3:02 1201                               /usr/bin/nano\n"
    "55c4d000-55c5d000 rw-p 0041f000 b3:02 1201                               /usr/bin/nano\n"
    "55c5d000-55c9d000 rw-p 00000000 00:00 0 \n"
    "5a000000-5b000000 rw-p 00000000 00:00 0                                  [heap]\n"
    "7f00000000-7f00100000 rw-p 00000000 00:00 0 \n"
    "7f00100000-7f04000000 ---p 00000000 00:00 0 \n"
    "7f10000000-7f10010000 ---p 00000000 00:00 0 \n"
    "7f10010000-7f10810000 rw-p 00000000 00:00 0 \n"
    "7f20000000-7f20400000 rw-s 100000000 00:05 212                           /dev/dri/renderD128\n"
    "7f21000000-7f21400000 rw-s 00000000 00:0b 991                            /dmabuf:\n"
    "7f30000000-7f32000000 r-xp 00000000 b3:02 2201                           /usr/lib/libgallium-25.2.so\n"
    "7f32000000-7f32100000 r--p 02000000 b3:02 2201                           /usr/lib/libgallium-25.2.so\n"
    "7f33000000-7f34800000 r--p 00000000 b3:02 2301                           /system/fonts/NotoSansCJK-Regular.ttc\n"
    "7f35000000-7f35a00000 r--p 00000000 b3:02 2302                           /system/fonts/NotoColorEmoji.ttf\n"
    "7f36000000-7f36040000 r--p 00000000 b3:02 2303                           /system/fonts/Roboto-Regular.ttf\n"
    "7f36040000-7f36060000 r--p 00000000 b3:02 2304                           /system/etc/nano_xmb/fonts/akrobat-semibold.ttf\n"
    "7f37000000-7f37900000 r-xp 00000000 b3:02 2401                           /usr/lib/libavcodec.so.61\n"
    "7f38000000-7f38200000 r-xp 00000000 b3:02 2402                           /usr/lib/libicuuc.so.75\n"
    "7f39000000-7f39080000 r-xp 00000000 b3:02 2403                           /usr/lib/libcurl.so.4\n"
    "7ffc000000-7ffc021000 rw-p 00000000 00:00 0                              [stack]\n"
    "7ffc100000-7ffc102000 r-xp 00000000 00:00 0                              [vdso]\n";

const char kAndroidMaps[] =
    "5c00000000-5c00500000 r-xp 00000000 fd:05 88                             /system/bin/gammaos-nano\n"
    "5c00510000-5c00530000 r--p 00500000 fd:05 88                             /system/bin/gammaos-nano\n"
    "7100000000-7100400000 rw-p 00000000 00:00 0                              [anon:scudo:primary]\n"
    "7101000000-7101100000 rw-p 00000000 00:00 0                              [anon:scudo:secondary]\n"
    "7102000000-7102100000 rw-p 00000000 00:00 0                              [anon:.bss]\n"
    "7103000000-7103100000 rw-p 00000000 00:00 0                              [anon:stack_and_tls:1234]\n"
    "7104000000-7105000000 rw-s 00000000 00:13 7                              /dev/mali0\n"
    "7106000000-7107800000 r-xp 00000000 fd:03 12                             /vendor/lib64/egl/libGLES_mali.so\n"
    "7108000000-7108200000 rw-p 01800000 fd:03 12                             /vendor/lib64/egl/libGLES_mali.so\n"
    "7109000000-7109040000 r--p 00000000 fd:05 90                             /system/fonts/Roboto-Regular.ttf\n"
    "710a000000-710b200000 r--p 00000000 fd:05 91                             /system/fonts/NotoSansCJK-Regular.ttc\n";

std::vector<uintptr_t> starts(const std::vector<Range>& ranges, Kind kind) {
    std::vector<uintptr_t> out;
    for (const Range& r : ranges)
        if (r.kind == kind) out.push_back(r.from);
    return out;
}
using Starts = std::vector<uintptr_t>;

// The kernel's part, as a book of what is locked.
struct Kernel {
    std::string maps = kAndroidMaps;
    long swapKb = 1 << 20;
    int lockErr = 0;
    long lockedMb[5] = {0, 5, 20, 2, 9};   // by Kind, once locked
    std::vector<Range> locked;
    int unlockAlls = 0, pagedOut = 0;
    size_t largest = 0;
    std::vector<std::string> order;

    Calls calls() {
        Calls c;
        c.maps = [this] { return maps; };
        c.swapTotalKb = [this] { return swapKb; };
        c.rest = [](int) {};
        c.pageOut = [this](uintptr_t, size_t n) {
            pagedOut++;
            largest = std::max(largest, n);
            order.push_back("out");
            return 0;
        };
        c.lock = [this](uintptr_t at, size_t) {
            order.push_back("lock");
            if (lockErr) return lockErr;
            for (const Range& r : choose(maps))
                if (r.from == at) locked.push_back(r);
            return 0;
        };
        c.unlock = [this](uintptr_t at, size_t) {
            locked.erase(std::remove_if(locked.begin(), locked.end(), [&](const Range& r) { return r.from == at; }),
                         locked.end());
            return 0;
        };
        c.unlockAll = [this] { unlockAlls++; locked.clear(); };
        c.lockedKb = [this] {
            long mb = 0;
            for (const Kind k : {Kind::Code, Kind::Driver, Kind::Font, Kind::Heap})
                if (!starts(locked, k).empty()) mb += lockedMb[(int)k];
            return mb * 1024;
        };
        return c;
    }
};

}  // namespace

TEST(MenuMemory, LinuxsRanges) {
    const auto got = choose(kLinuxMaps);
    EXPECT_EQ(starts(got, Kind::Code), Starts({0x5581e000}));                  // text alone, not its data
    EXPECT_EQ(starts(got, Kind::Driver), Starts({0x7f30000000}));
    EXPECT_EQ(starts(got, Kind::Font), Starts({0x7f36000000}));                // two neighbours are one range
    EXPECT_EQ(starts(got, Kind::Heap), Starts({0x55c5d000, 0x5a000000, 0x7f00000000}));   // no thread's stack
    for (const Range& r : got) EXPECT_LT(r.from, 0x7f37000000u);               // FFmpeg, ICU, curl, [stack], [vdso]
}

// Android's home (CU-MENU-MEMORY-1): bionic names the heap and the stacks, and neither is locked.
TEST(MenuMemory, AndroidsHomeLocksItsProgramAndDriverAlone) {
    Kernel k;
    std::vector<uintptr_t> lockedAt;
    Calls c = k.calls();
    c.lock = [&](uintptr_t at, size_t) { lockedAt.push_back(at); return 0; };
    c.ahead = [](uintptr_t, size_t) { return 0; };
    EXPECT_EQ(lockProgram(c), 0);
    EXPECT_EQ(lockedAt, Starts({0x5c00000000, 0x5c00510000, 0x7106000000, 0x7109000000}));
}

TEST(MenuMemory, PowerVrsDriverIsMoreThanItsThinGlesLibrary) {
    for (const char* lib : {"/vendor/lib64/egl/libGLESv2_POWERVR_ROGUE.so", "/vendor/lib64/libIMGegl.so",
                            "/vendor/lib64/libsrv_um.so"})
        EXPECT_EQ(kindOf("r-xp", 7, lib, false), Kind::Driver) << lib;
}

// The home's lock (CU-MENU-MEMORY-1): the image's program has this name, and its tables count too.
TEST(MenuMemory, TheHomesLockTakesTheProgramAndTheDriverAlone) {
    Kernel k;
    k.maps = kLinuxMaps;
    k.maps.replace(k.maps.find("/usr/bin/nano"), 13, "/usr/bin/thimsy-nano");
    std::vector<uintptr_t> lockedAt;
    size_t aheadMost = 0, ahead = 0;
    Calls c = k.calls();
    c.lock = [&](uintptr_t at, size_t) { lockedAt.push_back(at); return 0; };
    c.ahead = [&](uintptr_t, size_t n) { aheadMost = std::max(aheadMost, n); ahead += n; return 0; };
    EXPECT_EQ(lockProgram(c), 0);
    // Text and constants of both, the fonts; no heap, no stack, no FFmpeg.
    EXPECT_EQ(lockedAt, Starts({0x5581e000, 0x55c2d000, 0x7f30000000, 0x7f36000000}));
    EXPECT_EQ(aheadMost, (size_t)128 * 1024);   // the kernel cuts a longer one
    EXPECT_EQ(ahead, (size_t)(0x400000 + 0x20000 + 0x2100000 + 0x60000));
    EXPECT_EQ(k.unlockAlls, 0);
}

TEST(MenuMemory, ARefusedLockOfTheHomeIsSaidAndItsFilesAreStillReadAhead) {
    Kernel k;
    int ahead = 0;
    Calls c = k.calls();
    c.lock = [](uintptr_t, size_t) { return EPERM; };
    c.ahead = [&](uintptr_t, size_t) { ahead++; return 0; };
    EXPECT_EQ(lockProgram(c), EPERM);
    EXPECT_GT(ahead, 0);
    int n = 0;
    c.lock = [&](uintptr_t, size_t) { return n++ == 0 ? 0 : ENOMEM; };   // the limit: what fits stays
    EXPECT_EQ(lockProgram(c), 0);
}

TEST(MenuMemory, TheGpusShareIsReadFromItsFile) {
    unsigned long client = 0;
    EXPECT_EQ(gpuResidentKb("pos:\t0\nflags:\t02\ndrm-driver:\tpanfrost\ndrm-client-id:\t7\n"
                            "drm-total-memory:\t239 MiB\ndrm-resident-memory:\t57344 KiB\n", &client), 57344);
    EXPECT_EQ(client, 7u);
    EXPECT_EQ(gpuResidentKb("drm-client-id: 8\ndrm-resident-memory: 57 MiB\n", &client), 57 * 1024);
    EXPECT_EQ(gpuResidentKb("drm-client-id: 8\ndrm-resident-memory: 0\n", &client), 0);
    EXPECT_EQ(gpuResidentKb("pos:\t0\nflags:\t02\n", &client), -1);   // another file
    EXPECT_EQ(gpuResidentKb("drm-driver: x\ndrm-client-id: 9\n", &client), -1);   // a driver that does not tell
}

// The C library's own heap, under the names a sanitizer leaves alone (its stand-in for malloc keeps what is
// freed). Weak: a library without them has its malloc asked.
extern "C" void* __libc_malloc(size_t size) __attribute__((weak));
extern "C" void __libc_free(void* p) __attribute__((weak));

// This process: the call returns what was freed, and the heap works on.
TEST(MenuMemory, FreedHeapGoesBack) {
    const auto get = __libc_malloc ? __libc_malloc : malloc;
    const auto put = __libc_malloc ? __libc_free : free;
    std::vector<char*> some;
    for (int i = 0; i < 20000; i++) some.push_back(static_cast<char*>(memset(get(1000), 1, 1000)));
    char* const last = static_cast<char*>(get(1000));   // the heap's end stays in use
    const long before = kbOf(readAll("/proc/self/smaps_rollup"), "Anonymous");
    for (char* p : some) put(p);
    giveBackFreed();
    EXPECT_LT(kbOf(readAll("/proc/self/smaps_rollup"), "Anonymous"), before - 10000);
    put(last);
}

TEST(MenuMemory, AndroidsRanges) {
    const auto got = choose(kAndroidMaps);
    EXPECT_EQ(starts(got, Kind::Code), Starts({0x5c00000000}));
    EXPECT_EQ(starts(got, Kind::Driver), Starts({0x7106000000}));
    EXPECT_EQ(starts(got, Kind::Font), Starts({0x7109000000}));                // not CJK
    EXPECT_EQ(starts(got, Kind::Heap), Starts({0x7100000000, 0x7101000000}));  // no stack, no .bss, no Mali buffer
}

TEST(MenuMemory, OddMaps) {
    EXPECT_TRUE(choose("").empty());
    EXPECT_TRUE(choose("not a line\n\n12-").empty());
    EXPECT_EQ(choose("1000-2000 rw-p 00000000 00:00 0").size(), 1u);           // no end of line
}

TEST(MenuMemory, TheCap) {
    EXPECT_EQ(lockCapMb(0, 2048 * 1024, 1024), 0);          // off
    EXPECT_EQ(lockCapMb(kLockSetMb, 2048 * 1024, 0), 0);
    EXPECT_EQ(lockCapMb(30, 1024 * 1024, 0), 30);           // said
    EXPECT_EQ(lockCapMb(999, 1024 * 1024, 0), kLockMostMb);
    EXPECT_EQ(lockCapMb(-1, 2048 * 1024, 0), 0);            // by itself: nothing can leave the RAM
    EXPECT_EQ(lockCapMb(-1, 2048 * 1024, 1024), kLockMb);
    EXPECT_EQ(lockCapMb(-1, 980 * 1024, 1024), kLockSmallMb);
}

TEST(MenuMemory, KbOfReadsWholeNames) {
    const std::string text = "VmSwapX:  1 kB\nOldVmSwap: 2 kB\nVmSwap:     345 kB\n";
    EXPECT_EQ(kbOf(text, "VmSwap"), 345);
    EXPECT_EQ(kbOf(text, "VmLck"), -1);
}

TEST(MenuKeeper, PagesOutFirstThenLocks) {
    Kernel k;
    Keeper keeper(k.calls());
    std::atomic<bool> stop{false};
    ASSERT_TRUE(keeper.prepare(stop));
    EXPECT_EQ(k.locked.size(), choose(kAndroidMaps).size());
    EXPECT_LE(k.largest, Keeper::kPieceBytes);
    const auto lastOut = std::find(k.order.rbegin(), k.order.rend(), "out");
    const auto firstLock = std::find(k.order.begin(), k.order.end(), "lock");
    EXPECT_LE(lastOut.base(), firstLock);
    EXPECT_EQ(keeper.check(40), 36);
}

TEST(MenuKeeper, WithoutSwapTheHeapIsLeftAlone) {
    Kernel k;
    k.swapKb = 0;
    Keeper keeper(k.calls());
    std::atomic<bool> stop{false};
    ASSERT_TRUE(keeper.prepare(stop));
    EXPECT_TRUE(starts(k.locked, Kind::Heap).empty());
    EXPECT_FALSE(starts(k.locked, Kind::Code).empty());
}

TEST(MenuKeeper, OverTheCapTheDriverGoesThenTheFontsThenAll) {
    std::atomic<bool> stop{false};
    {
        Kernel k;
        Keeper keeper(k.calls());
        ASSERT_TRUE(keeper.prepare(stop));
        EXPECT_EQ(keeper.check(24), 16);
        EXPECT_TRUE(starts(k.locked, Kind::Driver).empty());
        EXPECT_FALSE(starts(k.locked, Kind::Font).empty());
    }
    {
        Kernel k;
        Keeper keeper(k.calls());
        ASSERT_TRUE(keeper.prepare(stop));
        EXPECT_EQ(keeper.check(15), 14);
        EXPECT_TRUE(starts(k.locked, Kind::Font).empty());
        EXPECT_FALSE(starts(k.locked, Kind::Heap).empty());
    }
    {
        Kernel k;
        Keeper keeper(k.calls());
        ASSERT_TRUE(keeper.prepare(stop));
        EXPECT_EQ(keeper.check(10), -1);
        EXPECT_TRUE(k.locked.empty());
    }
}

TEST(MenuKeeper, ARefusalLocksNothing) {
    std::atomic<bool> stop{false};
    for (const int err : {ENOSYS, EPERM, ENOMEM}) {
        Kernel k;
        k.lockErr = err;
        Keeper keeper(k.calls());
        EXPECT_FALSE(keeper.prepare(stop)) << err;
        EXPECT_EQ(keeper.why(), err);
        EXPECT_TRUE(k.locked.empty());
    }
}

TEST(MenuKeeper, RefusedInPartNothingStaysLocked) {
    // ENOMEM on every range, each with pages locked before the refusal: the kernel keeps those until told.
    Kernel k;
    k.lockErr = ENOMEM;
    Keeper keeper(k.calls());
    std::atomic<bool> stop{false};
    const int before = k.unlockAlls;
    EXPECT_FALSE(keeper.prepare(stop));
    EXPECT_EQ(k.order.back(), "lock");
    EXPECT_EQ(k.unlockAlls, before + 2);   // before the paging out, and after the refusal
}

TEST(MenuKeeper, NothingToLockSaysWhy) {
    Kernel k;
    k.maps = "";
    Keeper keeper(k.calls());
    std::atomic<bool> stop{false};
    EXPECT_FALSE(keeper.prepare(stop));
    EXPECT_NE(keeper.why(), 0);
}

TEST(MenuKeeper, AMenuAskedForMeanwhileStopsIt) {
    Kernel k;
    std::atomic<bool> stop{false};
    Calls calls = k.calls();
    calls.rest = [&](int) { stop = true; };   // after the first piece
    Keeper keeper(calls);
    EXPECT_TRUE(keeper.prepare(stop));
    EXPECT_EQ(k.pagedOut, 1);
    EXPECT_TRUE(k.locked.empty());
}

TEST(MenuKeepSteps, OnceThroughAndAgainAfterARaise) {
    using Do = KeepSteps::Do;
    KeepSteps s;
    EXPECT_EQ(s.next(false), Do::Nothing);   // the menu is not built yet
    EXPECT_EQ(s.next(true), Do::Prepare);
    EXPECT_EQ(s.next(true), Do::Nothing);
    s.prepared(true, false);
    EXPECT_EQ(s.next(true), Do::Draw);
    EXPECT_EQ(s.next(false), Do::Nothing);   // the picture is being drawn
    EXPECT_EQ(s.next(true), Do::Check);
    s.checked(true);
    EXPECT_EQ(s.at(), KeepSteps::At::Kept);
    EXPECT_EQ(s.next(true), Do::Nothing);
    s.parked();                              // a raise was here: what it touched is locked too
    EXPECT_EQ(s.next(true), Do::Check);
    s.checked(true);
    EXPECT_EQ(s.at(), KeepSteps::At::Kept);
}

TEST(MenuKeepSteps, TooMuchAfterALongLookAroundBeginsAgain) {
    // A long browse in Settings or the home touches more than the cap: the next prepare locks the picture alone.
    using Do = KeepSteps::Do;
    KeepSteps s;
    EXPECT_EQ(s.next(true), Do::Prepare);
    s.prepared(true, false);
    EXPECT_EQ(s.next(true), Do::Draw);
    EXPECT_EQ(s.next(true), Do::Check);
    s.checked(true);
    s.parked();
    EXPECT_EQ(s.next(true), Do::Check);
    s.checked(false);
    EXPECT_EQ(s.next(true), Do::Prepare);
    s.prepared(true, false);
    EXPECT_EQ(s.next(true), Do::Draw);
    EXPECT_EQ(s.next(true), Do::Check);
    s.checked(true);
    EXPECT_EQ(s.at(), KeepSteps::At::Kept);
}

TEST(MenuKeepSteps, ThePictureAloneTooBigIsOffForGood) {
    using Do = KeepSteps::Do;
    KeepSteps s;
    s.parked();                              // a menu before the preparing does not count
    EXPECT_EQ(s.next(true), Do::Prepare);
    s.prepared(true, false);
    EXPECT_EQ(s.next(true), Do::Draw);
    EXPECT_EQ(s.next(true), Do::Check);
    s.checked(false);
    EXPECT_EQ(s.at(), KeepSteps::At::Off);
    s.parked();
    EXPECT_EQ(s.next(true), Do::Nothing);
}

TEST(MenuKeepSteps, StoppedByARaiseItBeginsAgain) {
    using Do = KeepSteps::Do;
    KeepSteps s;
    EXPECT_EQ(s.next(true), Do::Prepare);
    s.parked();                              // raised and closed before the thread has answered
    EXPECT_EQ(s.next(true), Do::Nothing);
    s.prepared(true, true);
    EXPECT_EQ(s.next(true), Do::Prepare);
    s.prepared(false, false);                // refused
    EXPECT_EQ(s.next(true), Do::Nothing);
    EXPECT_EQ(s.at(), KeepSteps::At::Off);
}

TEST(MenuPress, ATapReadsToItsEnd) {
    Press p;
    ASSERT_TRUE(p.begin(1000, true, Press::kSwapKb));
    EXPECT_TRUE(p.goOn(true, false));        // the button is told before its clean hold
    EXPECT_TRUE(p.goOn(true, true));
    EXPECT_TRUE(p.goOn(false, true));        // let go: the menu opens
    EXPECT_TRUE(p.goOn(false, false));
}

TEST(MenuPress, AnotherHotkeyStopsIt) {
    Press p;
    ASSERT_TRUE(p.begin(1000, true, 1 << 20));
    EXPECT_TRUE(p.goOn(true, true));
    EXPECT_FALSE(p.goOn(true, false));
}

TEST(MenuPress, AHoldIsReadOnce) {
    Press p;
    ASSERT_TRUE(p.begin(1000, true, 1 << 20));
    for (int i = 0; i < 500; i++) EXPECT_TRUE(p.goOn(true, true));
}

TEST(MenuPress, OnceInFiveSecondsAndOnlyWhenItHelps) {
    Press p;
    EXPECT_FALSE(p.begin(1000, false, 1 << 20));                  // the menu is up: the press closes it
    EXPECT_FALSE(p.begin(1000, true, Press::kSwapKb - 1));        // all of it is in RAM
    EXPECT_FALSE(p.begin(1000, true, -1));                        // not known
    EXPECT_TRUE(p.begin(1000, true, 1 << 20));
    EXPECT_FALSE(p.begin(1000 + Press::kEveryMs - 1, true, 1 << 20));
    EXPECT_TRUE(p.begin(1000 + Press::kEveryMs, true, 1 << 20));
}

// This process's own memory.
TEST(MenuMemory, AThreadsStackIsNoHeapHere) {
    // A stack as pthread_create makes one: a page nobody may touch below it.
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    char* m = (char*)mmap(nullptr, 4 * page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    ASSERT_NE(m, MAP_FAILED);
    ASSERT_EQ(mprotect(m + page, 2 * page, PROT_READ | PROT_WRITE), 0);
    const auto now = choose(readAll("/proc/self/maps"));
    EXPECT_FALSE(now.empty());
    for (const Range& r : now) EXPECT_FALSE(r.from <= (uintptr_t)m + page && r.to > (uintptr_t)m + page);
    munmap(m, 4 * page);
#if defined(__SANITIZE_ADDRESS__)
    GTEST_SKIP() << "the sanitizer has a heap and stacks of its own";
#endif
    const std::vector<char> small(64, 1);   // glibc's [heap]; a large block may have become one with a stack
    std::vector<Range> got;
    uintptr_t onStack = 0;
    std::thread([&] {
        volatile char here = 1;
        onStack = (uintptr_t)&here;
        got = choose(readAll("/proc/self/maps"));
    }).join();
    const auto inHeap = [&](uintptr_t at) {
        return std::any_of(got.begin(), got.end(),
                           [&](const Range& r) { return r.kind == Kind::Heap && at >= r.from && at < r.to; });
    };
    EXPECT_TRUE(inHeap((uintptr_t)small.data()));
    EXPECT_FALSE(inHeap(onStack));
}

TEST(MenuPress, ReadingFreedMemoryIsNoCrash) {
    const size_t page = (size_t)sysconf(_SC_PAGESIZE), n = 256 * page;
    char* m = (char*)mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    ASSERT_NE(m, MAP_FAILED);
    memset(m, 7, n);
    munmap(m + n / 2, n / 4);
    const std::vector<Range> ranges = {{(uintptr_t)m, (uintptr_t)m + n, Kind::Heap}};
    int asked = 0;
    touch(ranges, 0, 1, [&] { asked++; return true; });
    EXPECT_GE(asked, 1);
    int half[2] = {0, 0};
    for (int i = 0; i < 2; i++) touch(ranges, i, 2, [&] { half[i]++; return true; });
    EXPECT_EQ(half[0] + half[1], 4);
    EXPECT_EQ(half[0], half[1]);
    munmap(m, n / 2);
    munmap(m + n / 2 + n / 4, n / 4);
}

// calloc's zeros with the heap locked as the Keeper locks it (what broke Mali's driver, NanoMenu.cpp). A system
// that lets a test lock nothing (a container) leaves nothing to look at.
TEST(MenuKeeper, CallocStaysZeroedOverALockedHeap) {
    Calls c;
    c.pageOut = [](uintptr_t, size_t) { return EINVAL; };
    c.swapTotalKb = [] { return 1L; };
    Keeper keeper(c);
    std::atomic<bool> stop{false};
    if (!keeper.prepare(stop)) GTEST_SKIP() << "mlock2: " << strerror(keeper.why());
    std::vector<char*> held;
    unsigned seed = 1;
    for (int i = 0; i < 20000; i++) {
        seed = seed * 1103515245u + 12345u;
        const size_t n = 16 + (seed >> 8) % ((i % 50) == 0 ? (size_t)300000 : (size_t)4000);
        char* p = (char*)calloc(1, n);
        ASSERT_NE(p, nullptr);
        ASSERT_TRUE(std::all_of(p, p + n, [](char b) { return b == 0; })) << i << " of " << n;
        memset(p, 0xa5, n);
        held.push_back(p);
        if (held.size() > 200) {
            const size_t at = (seed >> 4) % held.size();
            free(held[at]);
            held[at] = held.back();
            held.pop_back();
        }
    }
    for (char* p : held) free(p);
    keeper.letGo();
}
