// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Swap: decides when compressed memory gets help from the games drive (DECISIONS.md CU-MEMORY;
// linux/docs/session.md "Compressed memory and the swap file"). D15swap starts compressed memory after
// the menu, on every image and whatever the setting; this module then looks at the free memory now and
// again (nano/NanoSwapPlan.h has the marks and the times) and runs thimsy-swap (rust/crates/thimsy-swap) for
// what is to be done, one job at a time. It never opens zram's own files, which can hold a reader for
// as long as the card takes, and never waits for a job but before a sleep and for an eject.
//
// The card is used when all of these hold:
//   - Toolbox > Virtual Memory is Automatic (persist.gammaos.swap.size_mb, unset included);
//   - the image says it may: the marker "swap", which shows that setting, or persist.thimsy.swap.card=1
//     for a test before the marker ships;
//   - the boot card's games drive is mounted, exFAT and writable;
//   - no update is being written there (sys.thimsy.update.state): it needs the room, so a file goes as
//     soon as no game is open, and none is made or grows.
//
// Published: sys.thimsy.swap.state (off, memory, card, error:<why>) and sys.thimsy.swap.size_mb (the
// file's size now).
#pragma once

#include <sys/types.h>

#include <functional>
#include <memory>
#include <string>

#include "core/Module.h"
#include "io/Proc.h"

namespace thimsy {
namespace session {
namespace swapfile {

constexpr const char* kTool = "/usr/libexec/thimsy/swap";
constexpr const char* kSettingKey = "persist.gammaos.swap.size_mb";   // the plan's name for it, too
constexpr const char* kReadyKey = "sys.thimsy.swap.ready";     // D15swap: compressed memory is there
constexpr const char* kStateKey = "sys.thimsy.swap.state";
constexpr const char* kInUseKey = "sys.thimsy.swap.size_mb";
constexpr const char* kTestKey = "persist.thimsy.swap.card";
constexpr const char* kMarker = "/usr/share/thimsy/features/swap";
constexpr const char* kResult = "/run/thimsy-swap/result";
constexpr const char* kEjectRefused =
    "The system is using this card for memory. Close your games and try again.";
// Before the sleep's sync, so what it wrote is on the card.
constexpr int kSleepRank = 460;
constexpr int kSleepWaitMs = 3000;
constexpr int kReleaseWaitMs = 20000;

// thimsy-swap's line.
struct Result {
    bool ok = false;
    std::string state;
    bool backing = false;
    int64_t size = 0, file = 0, used = 0, stored = 0, mem = 0, wrote = 0;
    std::string why;
};
// False when it is no such line.
bool parseResult(const std::string& line, Result* out);

}  // namespace swapfile

// What the module does outside the session's own services; the tests put theirs here.
struct SwapHooks {
    std::function<void(pid_t, int)> signal;                         // kill(2)
    std::function<bool(pid_t, int ms, int* status)> wait;           // waitChild
    std::function<int(const SpawnSpec&, int ms)> run;               // runWait
    std::function<bool(const std::string& path, int64_t* total, int64_t* free)> space;   // statvfs(3)
};

std::unique_ptr<Module> makeSwapModule(SwapHooks hooks);
std::unique_ptr<Module> makeSwapModule();

}  // namespace session
}  // namespace thimsy
