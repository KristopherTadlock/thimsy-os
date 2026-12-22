// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// The low-memory rule (parity item 18, BROWSER; docs/linux/DECISIONS.md CU-BROWSER): a device whose
// MemTotal is at or below Android's cutoff is a low-memory device. Android's setup installs Fulguris
// there instead of Brave (mods/15-update-apps.sh LOW_MEM_KB); Linux's browser shows one page there
// (no tabs) and Keep Running does not keep apps there (parity item 19). MemTotal is read at run
// time from /proc/meminfo, never taken from device.json's ram_mb, which is a catalogue figure (the
// ARC-S's is marked a guess). Header only and plain C++, so Nano, thimsy-padd and the host tests
// share one copy; Cog's patch 0001 (cog-browser.h) carries the same number in C, held to this one and
// to mods/15-update-apps.sh by linux/tests/test_cog_patches.py (test_lowmem_constant_agrees).
// thimsy-session (Keep Running, parity item 19) reads it too, so it is Apache-2.0 OR MIT (decision I5).
#pragma once

#include <stdlib.h>
#include <string.h>

#include <string>

namespace android {
namespace lowmem {

// Android's LOW_MEM_KB (mods/15-update-apps.sh): at or below it, low memory.
constexpr long kLowMemKb = 1300000;

namespace detail {
// The kB value of meminfo's "<name>: 123 kB" line, or -1 when the line is missing or its number
// does not parse whole. The name must start a line, as the kernel writes it.
inline long meminfoKb(const std::string& text, const char* name) {
    const size_t nameLen = strlen(name);
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        if (eol - pos > nameLen && text.compare(pos, nameLen, name) == 0 && text[pos + nameLen] == ':') {
            const char* p = text.c_str() + pos + nameLen + 1;
            const char* end = text.c_str() + eol;
            while (p < end && (*p == ' ' || *p == '\t')) p++;
            if (p >= end || *p < '0' || *p > '9') return -1;
            long value = 0;
            while (p < end && *p >= '0' && *p <= '9') {
                if (value > (1L << 40)) return -1;   // no device has this; a corrupt file
                value = value * 10 + (*p - '0');
                p++;
            }
            while (p < end && (*p == ' ' || *p == '\t')) p++;
            if (end - p != 2 || p[0] != 'k' || p[1] != 'B') return -1;
            return value;
        }
        pos = eol + 1;
    }
    return -1;
}
}  // namespace detail

// /proc/meminfo's MemTotal in kB, or -1 when it cannot be read from `text`.
inline long memTotalKb(const std::string& text) { return detail::meminfoKb(text, "MemTotal"); }
// /proc/meminfo's MemAvailable in kB, or -1 likewise (the browser's tab discarding reads it).
inline long memAvailableKb(const std::string& text) { return detail::meminfoKb(text, "MemAvailable"); }

// At or below the cutoff. An unreadable MemTotal (-1) counts as low: the safe side is one page.
inline bool lowMemory(long memTotalKbValue) { return memTotalKbValue <= kLowMemKb; }

}  // namespace lowmem
}  // namespace android
