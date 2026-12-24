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

// How large a 7z solid block may be, which the decoder unpacks whole into memory (NanoArchive.cpp): by
// the memory free when the archive is opened (the owner, 2026-12-23), so that a device with little left
// refuses it in words instead of being killed, and one with much takes more than the 512 MiB of before.
#pragma once

#include <stdint.h>

#include <atomic>

namespace nanoarc {

constexpr uint64_t k7zMiB = 1ull << 20;
// What the decoder may hold beside the block: the archive's file list and its own state.
constexpr uint64_t k7zBesideBlock = 64 * k7zMiB;
// Left for the others: a shader compile takes up to 256 MiB (shade::memoryLimitMb), and a quarter of
// what is free is for a game in the background and the files being written.
constexpr uint64_t k7zLeaveFree = 256 * k7zMiB;
// Taken however little is free, so that small archives always open. With what is beside the block, no
// more than the file list alone may use.
constexpr uint64_t k7zMinBlockCap = 64 * k7zMiB;
constexpr uint64_t k7zMaxBlockCap = 4096 * k7zMiB;

// The largest block taken with this much free (/proc/meminfo's MemAvailable in kB; -1 = not known, which
// counts as little): 700 MiB give 205, 1 GiB gives 448, 2 GiB give 1216.
constexpr uint64_t solidBlockCap(long memAvailableKb) {
    const uint64_t avail = memAvailableKb > 0 ? (uint64_t)memAvailableKb << 10 : 0;
    const uint64_t others = k7zLeaveFree + avail / 4 + k7zBesideBlock;
    const uint64_t cap = avail > others ? avail - others : 0;
    return cap < k7zMinBlockCap ? k7zMinBlockCap : cap > k7zMaxBlockCap ? k7zMaxBlockCap : cap;
}

// The same for one entry that is shown and not extracted (readEntry: a comic book manual's page). Its
// caller has a limit of its own, made for small devices (nanomanual::kMaxBlockBytes, 128 MiB), so half of
// what is free will do: such a manual opens from 256 MiB free.
constexpr uint64_t readBlockCap(long memAvailableKb) {
    const uint64_t half = memAvailableKb > 0 ? ((uint64_t)memAvailableKb << 10) / 2 : 0;
    const uint64_t cap = solidBlockCap(memAvailableKb);
    return half <= cap ? cap : half > k7zMaxBlockCap ? k7zMaxBlockCap : half;
}

// For the tests: MemAvailable and MemTotal in kB in place of the device's; -1 reads the device's.
inline std::atomic<long>& testMemAvailableKb() {
    static std::atomic<long> kb{-1};
    return kb;
}
inline std::atomic<long>& testMemTotalKb() {
    static std::atomic<long> kb{-1};
    return kb;
}

}  // namespace nanoarc
