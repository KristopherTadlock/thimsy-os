// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The drivers that load after the menu (linux/docs/init.md "Modules"): S03modules leaves a mark when it
// leaves some to D12drivers, which leaves another when it is through with them, whatever failed. Until
// then a device they bring may still be missing.
#pragma once

#include <string>

#include "io/Sysfs.h"
#include "thimsy/boot_marks.h"

namespace thimsy {
namespace session {

constexpr const char* kLateDriversMark = "late-modules";
constexpr const char* kLateDriversDoneMark = "late-modules-done";

inline bool lateDriversPending(const Sysfs& fs) {
    const std::string dir = std::string(bootmarks::kDir) + "/";
    return fs.exists(dir + kLateDriversMark) && !fs.exists(dir + kLateDriversDoneMark);
}

}  // namespace session
}  // namespace thimsy
