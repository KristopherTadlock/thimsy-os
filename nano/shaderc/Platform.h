// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// What differs between the builds of thimsy-shaderc, cut at link time rather than with #ifdefs
// (the shared-file rule, tools/nano-tree/tests/test_nano_ratchets.py): each build compiles one of
// PlatformLinux.cpp (CMake, the host Makefile) and PlatformAndroid.cpp (Android's cc_binary, phase
// SA1). Nothing here is on a frame path; it runs once per compile.
#ifndef THIMSY_SHADERC_PLATFORM_H
#define THIMSY_SHADERC_PLATFORM_H

#include <string>

namespace thimsy {
namespace shaderc {
namespace platform {

// The preset path persist.gammaos.shader.custom.preset holds, for --preset-from-property: the
// Android init service gets no per-start arguments (4.2, 4.10). False where there is no such store
// to read (Linux: the session passes --preset).
bool presetFromProperty(std::string* out);

// The preset path as this process sees it: Android maps /sdcard and /storage/emulated/0 to
// /data/media/0 (4.2); Linux returns it unchanged (the path links resolve through realpath).
std::string mapStoragePath(const std::string& path);

// --max-mem: Linux sets RLIMIT_DATA so the allocator refuses first and the status says "out of
// memory"; Android does nothing (Scudo's reservations; the service's memory cgroup is the limit).
void limitMemory(long megabytes);

}  // namespace platform
}  // namespace shaderc
}  // namespace thimsy

#endif  // THIMSY_SHADERC_PLATFORM_H
