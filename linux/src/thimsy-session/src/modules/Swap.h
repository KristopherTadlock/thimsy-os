// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Swap: Toolbox > Virtual Memory (FEATURE-GAPS S-14; DECISIONS.md CU-SESSION-SYS).
// persist.gammaos.swap.size_mb, Android's key, is the size in MB (0 off). The deferred script
// D15swap applies it at boot and swaps off before the data partition is unmounted (rcK); this
// module runs "D15swap start" again when the key changes, one run at a time (a change during a run
// runs it once more afterwards). Root runs swapon, which Nano (user nano) cannot.
//
// D15swap keeps the file at /storage/.config/thimsy/root/swapfile (the data partition, ext4), sized to
// the request or to what the partition can spare (it keeps a quarter of the partition, at least
// 64 MiB, free), and publishes sys.thimsy.swap.size_mb (the size in use) and sys.thimsy.swap.state
// (on, off, or error:<why>).
#pragma once

#include <memory>

#include "core/Module.h"

namespace thimsy {
namespace session {
namespace swapfile {

constexpr const char* kSizeKey = "persist.gammaos.swap.size_mb";
constexpr const char* kScript = "/etc/init.d/deferred/D15swap";
constexpr const char* kStateKey = "sys.thimsy.swap.state";
constexpr const char* kInUseKey = "sys.thimsy.swap.size_mb";

}  // namespace swapfile

std::unique_ptr<Module> makeSwapModule();

}  // namespace session
}  // namespace thimsy
