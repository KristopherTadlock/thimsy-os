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
#include <set>
#include <string>
#include <utility>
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

// The message card (sort order, "Setting changed") where it stands by itself, in device pixels. `scale` is
// drawText's and measureText's: they draw 16 * scale pixels, times the user's Font Size (fontSize).
struct BannerCard {
    float scale;
    float textPx;   // the letters' height on the screen: the card is measured in it
    float padX, padY;
    float margin;   // to the screen's edge
};

inline BannerCard bannerCard(float panelW, float panelH, float fontSize) {
    const float shortSide = std::min(panelW, panelH);
    const float px = std::max(shortSide * 0.030f, 20.0f);
    const float textPx = px * fontSize;
    return {px / 16.0f, textPx, textPx * 0.80f, textPx * 0.52f, std::max(shortSide * 0.03f, 16.0f)};
}

// The room for a text of this measured width: the card takes up to about 44 % of the screen's width, or,
// for a longer text, up to the margins. What is longer still scrolls in it.
inline float bannerColumn(const BannerCard& c, float panelW, float textW) {
    const float usual = std::max(c.textPx * 3.0f, panelW * 0.44f - c.padX * 2.0f);
    if (textW <= usual) return textW;
    return std::min(textW, std::max(usual, panelW - (c.margin + c.padX) * 2.0f));
}

// drawText's y for the message in its card. The letters' baseline lies 0.8 of their height below it, at the
// user's Font Size, which ps3::baselineToTopY() leaves out: larger letters sat too low.
inline float bannerTextY(const BannerCard& c, float cardY, float cardH) {
    return cardY + cardH * 0.5f + c.textPx * (0.34f - 0.8f);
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

// The size at which a picture's longest side is at most `side`; one that fits keeps its own.
inline void fitWithin(int w, int h, int side, int* tw, int* th) {
    const int longest = std::max(w, h);
    if (longest <= side) { *tw = w; *th = h; return; }
    *tw = std::max(1, (int)((int64_t)w * side / longest));
    *th = std::max(1, (int)((int64_t)h * side / longest));
}

// Whether no pixel of an RGBA picture is see-through: it has no outline, only its own rectangle.
inline bool solidRgba(const std::vector<uint8_t>& px) {
    for (size_t i = 3; i < px.size(); i += 4) if (px[i] != 255) return false;
    return true;
}

// An RGBA picture in the middle of a see-through square of its longer side.
inline void squareRgba(std::vector<uint8_t>* px, int* w, int* h) {
    const int side = std::max(*w, *h);
    if (*w == *h) return;
    std::vector<uint8_t> out((size_t)side * side * 4, 0);
    const int x0 = (side - *w) / 2, y0 = (side - *h) / 2;
    for (int y = 0; y < *h; y++)
        std::copy_n(px->data() + (size_t)y * *w * 4, (size_t)*w * 4,
                    out.data() + ((size_t)(y + y0) * side + x0) * 4);
    px->swap(out);
    *w = *h = side;
}

// The pictures of a track's folder (the names in it) that can be its cover, best first: named after the
// track (trackFirst: Now Playing), after the folder, then the usual names. Letters' case does not count.
inline std::vector<std::string> coverFiles(const std::string& track, bool trackFirst,
                                           const std::vector<std::string>& names) {
    auto lower = [](std::string s) {
        for (auto& c : s) if (c >= 'A' && c <= 'Z') c += 32;
        return s;
    };
    auto stemOf = [](const std::string& s) { return s.substr(0, s.rfind('.')); };   // all of it without one
    const size_t slash = track.rfind('/');
    if (slash == std::string::npos) return {};
    const std::string dir = track.substr(0, slash);
    std::vector<std::string> stems;
    if (trackFirst) stems.push_back(lower(stemOf(track.substr(slash + 1))));
    stems.push_back(lower(dir.substr(dir.rfind('/') + 1)));
    for (const char* s : {"cover", "folder", "front", "album", "albumart", "thumb"}) stems.push_back(s);
    std::vector<std::pair<size_t, std::string>> found;
    for (const auto& name : names) {
        const std::string l = lower(name), stem = stemOf(l), ext = l.substr(stem.size());
        if (ext != ".jpg" && ext != ".jpeg" && ext != ".png" && ext != ".bmp" && ext != ".webp") continue;
        const auto at = std::find(stems.begin(), stems.end(), stem);
        if (at != stems.end()) found.emplace_back((size_t)(at - stems.begin()), name);
    }
    std::sort(found.begin(), found.end());
    std::vector<std::string> out;
    for (auto& f : found) out.push_back(std::move(f.second));
    return out;
}

// How large the thumbnail cache may be on a partition of that size (0: not known): 96 MB, and at most a
// tenth, as the Linux system's data partition has 128 MB in all, for the settings and every other cache too.
constexpr int64_t thumbCacheLimit(uint64_t partitionBytes) {
    constexpr uint64_t kMost = 96ull * 1024 * 1024;
    return (int64_t)(partitionBytes != 0 && partitionBytes / 10 < kMost ? partitionBytes / 10 : kMost);
}

// The thumbnail cache's files to delete, those not used for the longest first, until the rest is at most
// `cap` bytes. The files in `keep` stay and do not count.
struct CachedPic {
    std::string file;
    int64_t bytes = 0;
    int64_t mtime = 0;   // set when it is read, too
};
inline std::vector<std::string> picsToDrop(std::vector<CachedPic> pics, const std::set<std::string>& keep, int64_t cap) {
    pics.erase(std::remove_if(pics.begin(), pics.end(), [&keep](const CachedPic& p) { return keep.count(p.file) > 0; }),
               pics.end());
    std::sort(pics.begin(), pics.end(), [](const CachedPic& a, const CachedPic& b) { return a.mtime < b.mtime; });
    int64_t total = 0;
    for (const auto& p : pics) total += p.bytes;
    std::vector<std::string> out;
    for (size_t i = 0; i < pics.size() && total > cap; i++) {
        out.push_back(pics[i].file);
        total -= pics[i].bytes;
    }
    return out;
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
