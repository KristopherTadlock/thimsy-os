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

// The parts of the photo screens (NanoMenuPhotos.cpp) that need neither a screen nor a file: ages on
// the menu's clock, picture sizes, folder names, list windows and text cut by whole characters.
#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "NanoJson.h"

namespace android {
namespace nanophoto {

// NanoMenu's mEffectTime goes back to 0 every 500 s. Seconds since a stamp taken on it, and seconds
// until a time set ahead on it (negative once that is past), each right across that point.
constexpr float kClockWrapS = 500.0f;

inline float sinceS(float now, float start) {
    const float d = now - start;
    return d < 0.0f ? d + kClockWrapS : d;
}

inline float untilS(float now, float at) {
    const float d = at - now;
    if (d > kClockWrapS * 0.5f) return d - kClockWrapS;
    return d < -kClockWrapS * 0.5f ? d + kClockWrapS : d;
}

// The size at which a picture covers a side x side square: its short side becomes the square's.
inline void coverSize(int w, int h, int side, int64_t* tw, int64_t* th) {
    *tw = w >= h ? ((int64_t)side * w + h / 2) / h : side;
    *th = w >= h ? side : ((int64_t)side * h + w / 2) / w;
}

// RGBA at another size: the average of the pixels each new one covers, or the nearest when it grows.
inline void resizeRgba(const uint8_t* src, int sw, int sh, int tw, int th, std::vector<uint8_t>* out) {
    out->resize((size_t)tw * th * 4);
    for (int y = 0; y < th; y++) {
        const int y0 = (int)((int64_t)y * sh / th);
        const int y1 = std::max(y0 + 1, (int)((int64_t)(y + 1) * sh / th));
        for (int x = 0; x < tw; x++) {
            const int x0 = (int)((int64_t)x * sw / tw);
            const int x1 = std::max(x0 + 1, (int)((int64_t)(x + 1) * sw / tw));
            uint64_t sum[4] = {0, 0, 0, 0};
            for (int sy = y0; sy < y1; sy++)
                for (int sx = x0; sx < x1; sx++)
                    for (int c = 0; c < 4; c++) sum[c] += src[((size_t)sy * sw + sx) * 4 + c];
            const uint64_t n = (uint64_t)(y1 - y0) * (x1 - x0);
            for (int c = 0; c < 4; c++) (*out)[((size_t)y * tw + x) * 4 + c] = (uint8_t)((sum[c] + n / 2) / n);
        }
    }
}

// A file's time in nanoseconds as JSON: text, since a JSON number holds only about 16 digits. A
// number, as older versions wrote it, is read too.
inline njson::Value stampValue(int64_t ns) { return njson::Value::makeString(std::to_string(ns)); }
inline int64_t stampOf(const njson::Value* v) {
    if (!v) return 0;
    if (v->isString()) return strtoll(v->str.c_str(), nullptr, 10);
    const double n = v->asNumber(0);
    return n > 0 && n < 9e18 ? (int64_t)n : 0;
}

// Whether the file is in this folder or below it ("/a/photos" does not hold "/a/photos2/x.jpg").
inline bool inFolder(const std::string& file, std::string folder) {
    while (!folder.empty() && folder.back() == '/') folder.pop_back();
    return file.size() > folder.size() && file.compare(0, folder.size(), folder) == 0 &&
           file[folder.size()] == '/';
}

// The names shown for folders: the last part of each path, with the one above it where two are alike.
inline std::vector<std::string> folderLabels(const std::vector<std::string>& dirs) {
    auto lastParts = [](const std::string& p, int parts) {
        size_t s = p.size();
        for (int i = 0; i < parts; i++) {
            if (s == 0) return p;
            s = p.rfind('/', s - 1);
            if (s == std::string::npos) return p;
        }
        return p.substr(s + 1);
    };
    std::map<std::string, int> seen;
    for (const auto& d : dirs) seen[lastParts(d, 1)]++;
    std::vector<std::string> out;
    for (const auto& d : dirs) {
        std::string name = lastParts(d, 1);
        if (seen[name] > 1) name = lastParts(d, 2);
        out.push_back(name.empty() ? "/" : name);
    }
    return out;
}

// The first row shown of a list of n when only `rows` fit: the chosen one stays in view, in the middle
// where it can be.
inline int firstRow(int n, int rows, int sel) {
    return std::max(0, std::min(sel - rows / 2, n - rows));
}

// UTF-8 text in whole characters: the bytes of the one at i, the text from its nth on with the start
// put after its end, and the text without its last one.
inline size_t charBytes(const std::string& s, size_t i) {
    size_t n = 1;
    while (i + n < s.size() && ((unsigned char)s[i + n] & 0xC0) == 0x80) n++;
    return n;
}
inline std::string rotateChars(const std::string& s, size_t n) {
    size_t count = 0;
    for (size_t i = 0; i < s.size(); i += charBytes(s, i)) count++;
    if (count == 0) return s;
    size_t at = 0;
    for (size_t k = n % count; k > 0; k--) at += charBytes(s, at);
    return s.substr(at) + s.substr(0, at);
}
inline void dropLastChar(std::string* s) {
    while (!s->empty()) {
        const unsigned char c = (unsigned char)s->back();
        s->pop_back();
        if ((c & 0xC0) != 0x80) return;
    }
}

}  // namespace nanophoto
}  // namespace android
