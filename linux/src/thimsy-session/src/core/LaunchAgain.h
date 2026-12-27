// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// A launch survives a crash of Nano on its way out (docs/linux/DECISIONS.md CU-NANO-HEAP-2). Nano notes
// each launch it has queued in /run/thimsy/launch-pending.json (nano/platform/linux/Launcher.cpp) and
// removes the note once the request is out, or when the launch did not start; the session removes it too as
// it reads the request, taken or refused. A Nano that ends by a signal with its note still there had not
// handed the launch over: the next Nano is started with
// THIMSY_LAUNCH_AGAIN=<the dead one's pid>, hands that launch over and exits, with no menu. The game's
// files need Nano's own code, so the session cannot start it from the note itself. Pure.
#pragma once

#include <sys/types.h>

#include <string>

#include "core/Types.h"
#include "thimsy/json.h"

namespace thimsy {
namespace session {

constexpr const char* kPendingLaunchJson = "/run/thimsy/launch-pending.json";
constexpr const char* kLaunchAgainVar = "THIMSY_LAUNCH_AGAIN";
// From the queueing to the next Nano's start. Nano's way out may wait 10 s for a gamelist on a busy card and
// 15 s for a parked copy of the app to close; past this the user has long given up on the press.
constexpr Ms kLaunchAgainMs = 30000;
// The same where the kernel wrote the crashed Nano's core first (development images): up to 512 MiB
// (core/Accounts.h kNanoCoreBytes) to a card that may write 10 MB/s, and Nano is reaped only after it.
constexpr Ms kLaunchAgainCoreMs = 90000;

struct PendingLaunch {
    pid_t pid = 0;       // the Nano that noted it; 0: none
    Ms queuedAt = 0;     // CLOCK_BOOTTIME
    Ms limit = kLaunchAgainMs;
    // Whether the Nano started at `now` may hand it over.
    bool stands(Ms now) const { return pid > 0 && now >= queuedAt && now - queuedAt <= limit; }
};

// The note in `text` when `nano`, the Nano that has just ended, made it; else none. wroteCore: its core was
// written (WCOREDUMP). The names in it are the file system's own bytes, as in launch.json.
inline PendingLaunch pendingLaunchOf(const std::string& text, pid_t nano, bool wroteCore) {
    json::Value v;
    std::string err;
    PendingLaunch p;
    if (nano <= 0 || !json::parse(text, &v, &err, json::ParseOptions{true}) || !v["version"].isInt() || v["version"].asInt() != 1 ||
        !v["pid"].isInt() || v["pid"].asInt() != nano || !v["queued_ms"].isInt() || v["queued_ms"].asInt() < 0)
        return p;
    p.pid = nano;
    p.queuedAt = static_cast<Ms>(v["queued_ms"].asInt());
    if (wroteCore) p.limit = kLaunchAgainCoreMs;
    return p;
}

// Whether the kernel writes this process's core now (/proc/<pid>/status, Linux 4.15). It ends by itself
// after that; a SIGKILL would cut the core short.
inline bool writingCore(const std::string& procStatus) {
    return procStatus.find("\nCoreDumping:\t1") != std::string::npos;
}

}  // namespace session
}  // namespace thimsy
