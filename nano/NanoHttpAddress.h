// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// A stream's address as people and programs write it into a list, made one that can be asked. The lists of
// Internet Radio and IPTV (NanoStreamList.h), what those lists' entries lead to (NanoMediaFetch.h) and the
// channels saved in a video playlist all take this one rule.
// The code is Rust: rust/crates/nano-core/src/http_address.rs.
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>

#include "NanoFfiCall.h"

namespace android {
namespace httpaddress {

// The length of the "http" or "https", in any capitals, that S begins with before "://"; 0 for anything else.
inline size_t schemeLength(const std::string& s) {
    return nanoffi::call<size_t>(nano_ffi_http_scheme_length, s);
}

// Escapes a blank as %20 and a single quote as %27, which some lists leave in their file names (curl refuses the
// one, the Http seam the other), and writes "HTTP://" in small letters, as the seam wants it. False when it is no
// http(s) address. One that could be asked before stays the same, byte for byte.
inline bool repair(std::string* s) {
    auto [isAddress, repaired] = nanoffi::call<std::pair<bool, std::string>>(nano_ffi_http_repair, *s);
    *s = std::move(repaired);
    return isAddress;
}

}  // namespace httpaddress
}  // namespace android
