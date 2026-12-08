// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// thimsy-shaderc's Linux side (Platform.h). Also the host build's, for the tools and tests.
#include "Platform.h"

#include <sys/resource.h>

namespace thimsy {
namespace shaderc {
namespace platform {

bool presetFromProperty(std::string* out) {
    out->clear();
    return false;  // the session passes --preset (4.10)
}

std::string mapStoragePath(const std::string& path) { return path; }

void limitMemory(long megabytes) {
    if (megabytes <= 0) return;
    struct rlimit rl;
    rl.rlim_cur = rl.rlim_max = static_cast<rlim_t>(megabytes) << 20;
    setrlimit(RLIMIT_DATA, &rl);
}

}  // namespace platform
}  // namespace shaderc
}  // namespace thimsy
