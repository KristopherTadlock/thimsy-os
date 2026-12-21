// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// A respawned session's watch for an earlier session's rcD (Session.cpp init and tick,
// sys.thimsy.boot.deferred_done; linux/docs/session.md "Boot", DECISIONS.md CU-SESSION-ROWS-1):
// when it stops waiting for rcD's deferred-done breadcrumb. Pure, header-only: the session reads
// the deferred-start breadcrumb and CLOCK_BOOTTIME and passes them in.
//
// The rule, Nano's documented give-up (nano/platform/linux/Volumes.h kDeferredGiveUpSec; I5: no
// code from Nano): 300 s after deferred-start, whose text is the seconds since boot that
// init/lib.sh's thimsy_mark wrote (the first field of /proc/uptime, CLOCK_BOOTTIME). So the
// session's key never holds Nano's ROM seeding past the point where Nano itself stops waiting.
//   - The time left is the stamp + 300 s - now, clamped to [0, 300 s]: a stamp in the past gives
//     up at once, one in the future (a wrong value, or a clock read before the stamp was written)
//     waits no longer than a stamp written now would, and a huge or infinite one cannot overflow.
//   - A stamp that does not parse (empty, as thimsy_mark's non-atomic write leaves a torn file,
//     or garbage), is negative or not a number, or a "now" that is not a finite number, gives no
//     clock to count from: the full 300 s from the respawn, so the watch still ends.
#pragma once

#include <cmath>
#include <cstdlib>
#include <string>

#include "core/Types.h"

namespace thimsy {
namespace session {

// Nano's give-up after deferred-start, in seconds (Volumes.h kDeferredGiveUpSec).
constexpr double kDeferredGiveUpSec = 300.0;
constexpr Ms kDeferredGiveUpMs = 300000;

// Milliseconds from now (bootNowSec, CLOCK_BOOTTIME seconds) until the watch gives up, from
// deferred-start's text. Always in [0, kDeferredGiveUpMs].
inline Ms deferredGiveUpInMs(const std::string& stamp, double bootNowSec) {
    const char* text = stamp.c_str();
    char* end = nullptr;
    const double startedAt = std::strtod(text, &end);
    if (end == text || !(startedAt >= 0) || !std::isfinite(bootNowSec)) return kDeferredGiveUpMs;
    double left = startedAt + kDeferredGiveUpSec - bootNowSec;   // +inf for an infinite stamp
    if (!(left > 0)) left = 0;
    if (left > kDeferredGiveUpSec) left = kDeferredGiveUpSec;
    return static_cast<Ms>(left * 1000);
}

}  // namespace session
}  // namespace thimsy
