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

// NanoArchiveMem: the largest 7z solid block by the memory free when the archive is opened.
#include <gtest/gtest.h>

#include "NanoArchiveMem.h"

using namespace nanoarc;

namespace {
constexpr long mib(long n) { return n << 10; }   // MiB as MemAvailable's kB
}  // namespace

TEST(NanoArchiveMem, FollowsTheFreeMemory) {
    // 3/4 of what is free, less the shader compile's 256 MiB and the decoder's own 64.
    EXPECT_EQ(solidBlockCap(mib(700)), 205 * k7zMiB);
    EXPECT_EQ(solidBlockCap(mib(1024)), 448 * k7zMiB);
    EXPECT_EQ(solidBlockCap(mib(2048)), 1216 * k7zMiB);
    EXPECT_EQ(solidBlockCap(mib(4096)), 2752 * k7zMiB);
}

TEST(NanoArchiveMem, LittleFreeStillTakesASmallBlock) {
    EXPECT_EQ(solidBlockCap(mib(516)), 67 * k7zMiB);
    EXPECT_EQ(solidBlockCap(mib(512)), 64 * k7zMiB);
    EXPECT_EQ(solidBlockCap(mib(300)), 64 * k7zMiB);
    EXPECT_EQ(solidBlockCap(1), 64 * k7zMiB);
}

TEST(NanoArchiveMem, UnknownCountsAsLittle) {
    EXPECT_EQ(solidBlockCap(-1), k7zMinBlockCap);
    EXPECT_EQ(solidBlockCap(0), k7zMinBlockCap);
}

TEST(NanoArchiveMem, MuchFreeEndsAtFourGiB) {
    EXPECT_EQ(solidBlockCap(mib(5884)), 4093 * k7zMiB);
    EXPECT_EQ(solidBlockCap(mib(5888)), 4096 * k7zMiB);
    EXPECT_EQ(solidBlockCap(mib(16384)), 4096 * k7zMiB);
}

TEST(NanoArchiveMem, AManualsPageMayTakeHalf) {
    EXPECT_EQ(readBlockCap(mib(450)), 225 * k7zMiB);   // its 128 MiB, where an extraction gets 64
    EXPECT_EQ(readBlockCap(mib(256)), 128 * k7zMiB);
    EXPECT_EQ(readBlockCap(mib(190)), 95 * k7zMiB);
    EXPECT_EQ(readBlockCap(mib(100)), k7zMinBlockCap);
    EXPECT_EQ(readBlockCap(-1), k7zMinBlockCap);
    EXPECT_EQ(readBlockCap(mib(2048)), solidBlockCap(mib(2048)));   // never under the other rule
    EXPECT_EQ(readBlockCap(mib(16384)), k7zMaxBlockCap);
}

TEST(NanoArchiveMem, TheOthersKeepTheirPart) {
    // Block and decoder together leave the shader compile's 256 MiB and a quarter of the rest.
    for (long m = 600; m <= 16384; m += 100) {
        const uint64_t avail = (uint64_t)m * k7zMiB;
        EXPECT_GE(avail - solidBlockCap(mib(m)) - k7zBesideBlock, 256 * k7zMiB + avail / 4) << m;
    }
}
