// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// thimsy-shaderc's Android side (Platform.h), compiled only by Android's cc_binary (phase SA1,
// slang-global-shaders.md 4.1 and 4.10); the Linux and host builds compile PlatformLinux.cpp.
// Written now so the seam is complete; nothing builds it before SA1.
#include "Platform.h"

#include <cstring>

#include <cutils/properties.h>

#include "shade/ShadeFileIo.h"

namespace thimsy {
namespace shaderc {
namespace platform {

bool presetFromProperty(std::string* out) {
    char buf[PROPERTY_VALUE_MAX] = {0};
    property_get("persist.gammaos.shader.custom.preset", buf, "");
    shade::FileShadeIo files;
    *out = shade::presetPathOf(files, buf);  // a long path is in a file the setting names
    return true;
}

std::string mapStoragePath(const std::string& path) {
    static const char* const kAliases[] = {"/sdcard/", "/storage/emulated/0/"};
    for (const char* a : kAliases) {
        const size_t n = strlen(a);
        if (path.compare(0, n, a) == 0) return "/data/media/0/" + path.substr(n);
    }
    return path;
}

void limitMemory(long megabytes) {
    // Not RLIMIT_AS or RLIMIT_DATA: Scudo reserves address space at its first allocation (4.10).
    // The init service's memcg.limit_in_bytes is the limit.
    (void)megabytes;
}

}  // namespace platform
}  // namespace shaderc
}  // namespace thimsy
