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

// Which scripts a text is written in, for asking the fonts' pack early (NanoFontSet.h, foresee): whoever makes a
// list of names looks at each once, on its own thread, and the letters are here before the list is drawn.
//
// Pure: no FreeType and no files (host-tested).
#pragma once

#include <stdint.h>

#include <string>
#include <vector>

namespace android {
namespace nanofont {

enum TextScript : uint32_t {
    kTextHan = 1,      // Chinese characters, kana, and the punctuation and wide forms that go with them
    kTextHangul = 2,
    kTextArabic = 4,
    kTextThai = 8,
    kTextHebrew = 16,
    kTextEmoji = 32,
};

// Added up. Latin, Greek and Cyrillic letters are always here and are none of them: 0.
inline uint32_t scriptsIn(const std::string& text) {
    uint32_t out = 0;
    for (size_t i = 0; i < text.size(); i++) {
        const uint8_t b = (uint8_t)text[i];
        if (b < 0xD6) continue;   // letters up to U+057F, and the later bytes of any
        const auto next = [&](size_t k) { return i + k < text.size() ? (uint32_t)(text[i + k] & 0x3F) : 0u; };
        uint32_t cp = 0;
        if (b < 0xE0) cp = (b & 0x1Fu) << 6 | next(1);
        else if (b < 0xF0) cp = (b & 0x0Fu) << 12 | next(1) << 6 | next(2);
        else cp = (b & 0x07u) << 18 | next(1) << 12 | next(2) << 6 | next(3);
        if (cp >= 0x590 && cp < 0x600) out |= kTextHebrew;
        else if ((cp >= 0x600 && cp < 0x780) || (cp >= 0xFB50 && cp < 0xFE00) || (cp >= 0xFE70 && cp < 0xFF00)) out |= kTextArabic;
        else if (cp >= 0xE00 && cp < 0xE80) out |= kTextThai;
        else if ((cp >= 0xAC00 && cp < 0xD7B0) || (cp >= 0x1100 && cp < 0x1200) || (cp >= 0x3130 && cp < 0x3190)) out |= kTextHangul;
        else if ((cp >= 0x2E80 && cp < 0xA000) || (cp >= 0xF900 && cp < 0xFB00) || (cp >= 0xFF00 && cp < 0xFFF0) ||
                 (cp >= 0x20000 && cp < 0x32000)) out |= kTextHan;
        else if (cp >= 0x1F000 && cp < 0x1FB00) out |= kTextEmoji;
    }
    return out;
}

// Those a list of texts has.
inline uint32_t scriptsIn(const std::vector<std::string>& texts) {
    uint32_t out = 0;
    for (const std::string& t : texts) out |= scriptsIn(t);
    return out;
}

}  // namespace nanofont
}  // namespace android
