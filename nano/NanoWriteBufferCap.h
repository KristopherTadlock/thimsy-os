// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// NanoWriteBufferCap: the kernel write buffer's size, as both builds set it (nano-144 wbuf-1 to wbuf-6;
// docs/linux/DECISIONS.md CU-W40-D8-6).
//
// NanoWriteBuffer.h's controller decides the size (vm.dirty_bytes, with half of it as
// vm.dirty_background_bytes) while storage is written; NanoMenu's writeBufferLoop asks the WriteBuffer
// seam (platform/seams/WriteBuffer.h) to set it. Android's Nano writes the two files itself. On Linux
// Nano runs as user nano (OA-27), which cannot write /proc/sys, so it asks the session, which runs as
// root, through kCapRequestKey; the session's WriteBuffer module applies the same rules from this
// header and answers in kCapAppliedKey. Header-only and dual-licensed, as shade/ShadeCompile.h is, so
// the MIT thimsy-session compiles the same rules (linux/package/thimsy-session's nano headers; I5).
#pragma once

#include <stdint.h>

namespace android {
namespace writebuf {

constexpr int64_t kMiB = 1024 * 1024;
constexpr int64_t kIdleCap = 32 * kMiB;   // nothing being written (gammaos-nano.rc and S00base set it at boot)
constexpr int64_t kMinCap = 4 * kMiB;
constexpr int64_t kMaxCap = 64 * kMiB;

// The sysctls. Writing a *_bytes one sets its *_ratio to 0.
constexpr const char* kDirtyBytes = "/proc/sys/vm/dirty_bytes";
constexpr const char* kDirtyBackgroundBytes = "/proc/sys/vm/dirty_background_bytes";

// Linux: Nano's request (the cap in bytes, a whole number) and the session's answer: the cap it last
// wrote to both files, or kCapError and the cap ("error:<cap>") when a write failed.
constexpr const char* kCapRequestKey = "sys.thimsy.wbuf.cap";
constexpr const char* kCapAppliedKey = "sys.thimsy.wbuf.applied";
constexpr const char* kCapError = "error:";

// A cap either side may set: kMinCap..kMaxCap (the controller clamps to it; the idle size is inside).
inline bool capOk(int64_t cap) { return cap >= kMinCap && cap <= kMaxCap; }

// The background part: half the cap, before the kernel starts writing back.
inline int64_t backgroundFor(int64_t cap) { return cap / 2; }

// Which file goes first: the one that must stay the smaller, so the background part is never over the
// limit between the two writes. Going down (from `was`, -1 unknown): the background part first.
inline bool backgroundFirst(int64_t cap, int64_t was) { return was >= 0 && cap < was; }

// A whole number of bytes, as the keys and the files hold it; false for anything else.
inline bool parseCap(const char* s, int64_t* out) {
    if (!s || !*s) return false;
    int64_t v = 0;
    for (const char* p = s; *p; ++p) {
        if (*p == '\n' && p[1] == 0) break;   // a /proc file's newline
        if (*p < '0' || *p > '9') return false;
        if (v > (INT64_MAX - (*p - '0')) / 10) return false;
        v = v * 10 + (*p - '0');
    }
    *out = v;
    return true;
}

}  // namespace writebuf
}  // namespace android
