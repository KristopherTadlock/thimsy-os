// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// A stream's address as people and programs write it into a list, made one that can be asked. The lists of
// Internet Radio and IPTV (NanoStreamList.h), what those lists' entries lead to (NanoMediaFetch.h) and the
// channels saved in a video playlist all take this one rule.
// Header only and plain C++, for the unit tests.
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>

namespace android {
namespace httpaddress {

// The length of the "http" or "https", in any capitals, that S begins with before "://"; 0 for anything else.
inline size_t schemeLength(const std::string& s) {
    const size_t n = s.size() > 4 && s[4] == ':' ? 4 : 5;
    if (s.size() < n + 3 || s.compare(n, 3, "://") != 0) return 0;
    for (size_t i = 0; i < n; i++) {
        if ((s[i] | 0x20) != "https"[i]) return 0;   // 0x20: a capital's small letter
    }
    return n;
}

// A blank as %20 and a single quote as %27, which some lists leave in their file names: curl refuses the
// one, the Http seam the other. Nothing else changes, so an address that is escaped already stays as it is.
inline void escape(std::string* s) {
    size_t at = std::min(s->find(' '), s->find('\''));
    if (at == std::string::npos) return;
    std::string out(*s, 0, at);
    for (; at < s->size(); at++) {
        const char c = (*s)[at];
        if (c == ' ') out += "%20";
        else if (c == '\'') out += "%27";
        else out += c;
    }
    *s = std::move(out);
}

// Escapes S, and writes its "HTTP://" in small letters, as the seam wants it. False when it is no http(s)
// address. One that could be asked before stays the same, byte for byte.
inline bool repair(std::string* s) {
    escape(s);
    const size_t scheme = schemeLength(*s);
    for (size_t i = 0; i < scheme; i++) (*s)[i] = "https"[i];
    return scheme > 0;
}

}  // namespace httpaddress
}  // namespace android
