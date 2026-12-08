// SPDX-License-Identifier: MIT
//
// Thimsy's stand-in for libbase's android-base/memory.h, for building AOSP libziparchive outside
// Android (thimsy-ziparchive; docs/linux/DECISIONS.md CU-ARCHIVE-2): reads and writes of a value at an
// address that may not be aligned for it, through memcpy.

#pragma once

#include <string.h>

namespace android {
namespace base {
inline namespace thimsy_zipshim_v1 {

template <typename T>
static inline T get_unaligned(const void* address) {
    T result;
    memcpy(&result, address, sizeof(T));
    return result;
}

template <typename T>
static inline void put_unaligned(void* address, T value) {
    memcpy(address, &value, sizeof(T));
}

}  // namespace thimsy_zipshim_v1
}  // namespace base
}  // namespace android
