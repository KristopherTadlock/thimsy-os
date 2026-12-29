/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Nano's Rust, as its C++ sees it: one function here for each that rust/crates/nano-ffi exports, all in one
// static library (libnano_ffi). Android: built before Android's own build and put beside Android.bp
// (scripts/aosp/system.sh). Linux: linux/package/thimsy-nano-ffi. The two sides are held together by
// rust/crates/nano-ffi/tests/abi.cpp (tests/run.sh rust), which calls everything declared here.
#pragma once

#include <stddef.h>

#include <string>

// The library's version and the compiler's, "nano-ffi 0.1.0, rustc 1.97.1", as snprintf writes: at most
// `size` bytes at `out` with the closing NUL, and the length of the whole text is returned.
extern "C" size_t nano_ffi_version(char* out, size_t size);

namespace android {
namespace nanoffi {

// What each main logs once at its start, so that a device's log says which Rust it runs.
inline std::string version() {
    char text[96] = {};
    nano_ffi_version(text, sizeof(text));
    return text;
}

}  // namespace nanoffi
}  // namespace android
