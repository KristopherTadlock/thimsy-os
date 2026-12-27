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

// Quick Resume's preview (LibretroRunner): which cached file is the game, what may be handed to the core,
// and when the preview's save may take the place of the player's. No GL and no Android calls: host-tested
// (test/unit/NanoPreviewRules_test.cpp).
#pragma once

#include <strings.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace nanopreview {

// A file in the cache's rom folder that is not the game: its saves, states, clock and pictures, which lie
// beside it, and a copy that is still being written.
inline bool isCacheExtra(const std::string& name) {
    for (const char* part : {".srm", ".state", ".sav", ".brm", ".rtc", ".png", ".tmp."})
        if (name.find(part) != std::string::npos) return true;
    return false;
}

// Whether the core can be given this file as it is. RetroArch unpacks a .zip or .7z for a core that does
// not name that ending itself (the arcade cores do) or forbid it; the preview unpacks nothing, so such a
// core would take the archive's bytes for the game. validExtensions is the core's "a|b|c", or null.
inline bool coreTakesFile(const std::string& path, const char* validExtensions, bool blockExtract) {
    const size_t dot = path.find_last_of("./");
    const std::string ext = dot == std::string::npos || path[dot] == '/' ? std::string() : path.substr(dot + 1);
    if (strcasecmp(ext.c_str(), "zip") != 0 && strcasecmp(ext.c_str(), "7z") != 0) return true;
    if (blockExtract) return true;
    std::string_view left = validExtensions ? validExtensions : "";
    while (!left.empty()) {
        const size_t bar = std::min(left.find('|'), left.size());
        if (strcasecmp(std::string(left.substr(0, bar)).c_str(), ext.c_str()) == 0) return true;
        left.remove_prefix(std::min(bar + 1, left.size()));
    }
    return false;
}

// Still in RetroArch's compressed form (SaveRAM Compression, Save State Compression).
inline bool isRzip(const std::vector<uint8_t>& file) {
    return file.size() >= 6 && memcmp(file.data(), "#RZIPv", 6) == 0;
}

// Puts a battery save, unpacked, into the core's memory. A save of another size goes in as far as it fits,
// as RetroArch does. True when all of it went in; one that is still compressed is never put in.
inline bool loadSram(void* to, size_t size, const std::vector<uint8_t>& file) {
    if (!to || size == 0 || file.empty() || isRzip(file)) return false;
    memcpy(to, file.data(), std::min(size, file.size()));
    return file.size() <= size;
}

// One of the player's files at the preview's start.
struct Restored {
    bool found = false;    // there was one
    bool loaded = false;   // and the core has all of it
};

struct MayWrite {
    bool state = false;
    bool sram = false;
};

// What the preview may write over at the handoff. Only a game that went on from the player's own point may:
// after a state the core refused, or a battery save it did not take, it is a game from the start (or one
// half changed), and its save would replace the player's. A state holds the battery save too, so a restored
// one is enough for itself.
inline MayWrite mayWrite(const Restored& state, const Restored& sram) {
    const bool sramKept = sram.found && !sram.loaded;
    MayWrite may;
    may.state = state.found ? state.loaded : !sramKept;
    may.sram = may.state && !sramKept;
    return may;
}

// libretro's 0RGB1555 (red from bit 14, blue in the low bits) as GL's 5_5_5_1 (red from bit 15, alpha in
// bit 0), without gaps between the rows. pitch is the source's row in bytes.
inline void from0rgb1555(const void* data, unsigned width, unsigned height, size_t pitch,
                         std::vector<uint16_t>* out) {
    out->resize((size_t)width * height);
    uint16_t* to = out->data();
    for (unsigned y = 0; y < height; y++, to += width) {
        memcpy(to, (const uint8_t*)data + y * pitch, (size_t)width * 2);
        for (unsigned x = 0; x < width; x++) to[x] = (uint16_t)((to[x] << 1) | 1);
    }
}

}  // namespace nanopreview
