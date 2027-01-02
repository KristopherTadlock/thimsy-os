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

// The ES-DE theme engine's pictures (NanoThemeEngine.cpp): which stay in graphics memory, and at which
// size one is made that is drawn at a changing size. The textures themselves are the engine's.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace android {
namespace esdeart {

// The pictures in graphics memory by their cache key: a theme's, the games' and the frames of an
// animation. Over the limit the ones not drawn for the longest go, never one drawn in this frame or the
// last, so a screen that needs more than the limit keeps all it draws. An animation goes after the pictures:
// they come back from the decode workers, but it is decoded whole on the render thread. A limit under
// kMaxBytes is for the pictures: animations come on top of it, or one of 31 MB would leave them no room under
// 40 MB, but all together stay under kMaxBytes.
class Use {
public:
    static constexpr size_t kMaxBytes = 128u << 20;
    // What a home that stays behind an app keeps of them (Android with 3 GB or more; CU-MENU-MEMORY-8).
    static constexpr size_t kBehindAppBytes = 32u << 20;

    // The limit for this device (CU-MENU-MEMORY-5): by its RAM, but never under 16 full screens.
    static size_t limitFor(long memTotalKb, int w, int h) {
        const size_t byRam = memTotalKb <= 0 || memTotalKb > 2560 * 1024 ? kMaxBytes
                             : memTotalKb > 1536 * 1024 ? (size_t)64 << 20 : (size_t)40 << 20;
        const size_t screens = (size_t)std::max(w, 0) * (size_t)std::max(h, 0) * 4 * 16;
        return std::min(kMaxBytes, std::max(byRam, screens));
    }
    void limit(size_t bytes) { mLimit = bytes; }

    // A texture was made for key, or made again at another size; or all of an animation's.
    void made(const std::string& key, size_t bytes, bool animation = false) {
        Entry& e = mEntries[key];
        mBytes = mBytes - e.bytes + bytes;
        mAnimBytes = mAnimBytes - (e.animation ? e.bytes : 0) + (animation ? bytes : 0);
        e.bytes = bytes;
        e.frame = mFrame;
        e.animation = animation;
        mGrown = true;
    }
    void drawn(const std::string& key) {
        auto it = mEntries.find(key);
        if (it != mEntries.end()) it->second.frame = mFrame;
    }
    void forget(const std::string& key) {
        auto it = mEntries.find(key);
        if (it == mEntries.end()) return;
        mBytes -= it->second.bytes;
        if (it->second.animation) mAnimBytes -= it->second.bytes;
        mEntries.erase(it);
    }
    void clear() {
        mEntries.clear();
        mBytes = mAnimBytes = 0;
        mThemeFrame = 0;
        mGrown = false;
    }
    // A new frame begins.
    void frame() { mFrame++; }
    // This frame draws the theme's own screen. What it drew last stays while a menu covers it, however long.
    void theme() { mThemeFrame = mFrame; }

    // The keys whose textures are to go, already forgotten here. Only after a texture was made: what one
    // screen drew over the limit is still there after a menu was open over it. Down to three quarters of
    // the limit, so that not every new picture sends one away; animations only down to the limit, and the
    // one drawn last before those on screen stays, or a step back and forth would decode it each time.
    std::vector<std::string> over() {
        if (!mGrown) return {};
        mGrown = false;
        const size_t all = std::max(mLimit, std::min(kMaxBytes, mLimit + mAnimBytes));
        return mBytes <= all ? std::vector<std::string>() : least(all - mLimit / 4, all);
    }

    // The same at a park, down to `most`, whether or not one was made since.
    std::vector<std::string> downTo(size_t most) {
        return mBytes <= most ? std::vector<std::string>() : least(most, most);
    }

    size_t bytes() const { return mBytes; }
    size_t size() const { return mEntries.size(); }

private:
    // The least recently drawn, forgotten here: pictures down to one size, then animations down to the other.
    std::vector<std::string> least(size_t pictures, size_t animations) {
        std::vector<std::string> out;
        std::vector<std::pair<uint64_t, std::string>> old, oldAnimations;
        const uint64_t shown = mThemeFrame > 0 ? mThemeFrame : mFrame;
        for (const auto& e : mEntries)
            if (e.second.frame + 1 < shown)
                (e.second.animation ? oldAnimations : old).push_back({e.second.frame, e.first});
        std::sort(old.begin(), old.end());
        std::sort(oldAnimations.begin(), oldAnimations.end());
        if (!oldAnimations.empty()) oldAnimations.pop_back();
        auto drop = [&](std::vector<std::pair<uint64_t, std::string>>& from, size_t downTo) {
            for (auto& o : from) {
                if (mBytes <= downTo) break;
                forget(o.second);
                out.push_back(std::move(o.second));
            }
        };
        drop(old, pictures);
        drop(oldAnimations, animations);
        return out;
    }

    struct Entry {
        size_t bytes = 0;
        uint64_t frame = 0;   // the last frame that drew it
        bool animation = false;
    };
    std::unordered_map<std::string, Entry> mEntries;
    size_t mBytes = 0;
    size_t mAnimBytes = 0;       // the animations' share of it
    size_t mLimit = kMaxBytes;
    uint64_t mFrame = 1;
    uint64_t mThemeFrame = 0;    // the last frame that drew the theme's screen, 0 none
    bool mGrown = false;
};

// The scale to make a picture at that is drawn at `now`, on its way between two scales it rests at: one
// of the two, so it is made twice and no more, and at rest it is made at the very size it is drawn. On
// the way it is the larger one drawn smaller, but never at less than half its size, where a texture
// without mipmaps shimmers.
inline float restingScale(float now, float a, float b) {
    const float lo = std::min(a, b), hi = std::max(a, b);
    return now <= lo + 0.001f || now * 2.0f < hi ? lo : hi;
}

// The size of a w x h picture fitted into a box, its shape kept.
inline std::pair<int, int> fit(int w, int h, int boxW, int boxH) {
    if (w < 1 || h < 1) return {0, 0};
    const float s = std::min((float)boxW / (float)w, (float)boxH / (float)h);
    return {std::max(1, (int)((float)w * s + 0.5f)), std::max(1, (int)((float)h * s + 0.5f))};
}

// Trim a tight RGBA picture to the box its non-transparent texels fill, in place: the platforms'
// pictures are square with the console in the middle, so fitted whole into a tile the content is
// small in a largely empty tile (owner, 2027-01-01). The box is the texels at least half opaque:
// the pictures carry a faint glow/shadow well past the console (Mega Drive 32X: 887x657 at any
// alpha, 627x622 at half), and counting it leaves the tile largely empty; across the 226 system
// pictures the box stops shrinking between alpha 96 and 128, so half clips no real content.
// W and H become the trimmed size. A picture with no texel outside the box, or none half opaque,
// is left as it is. True when it was trimmed.
inline bool trimTransparent(std::vector<unsigned char>* rgba, int* w, int* h) {
    if (!rgba || !w || !h || *w < 1 || *h < 1 || rgba->size() < (size_t)*w * (size_t)*h * 4) return false;
    int x0 = *w, y0 = *h, x1 = -1, y1 = -1;
    for (int y = 0; y < *h; y++) {
        const unsigned char* row = rgba->data() + (size_t)y * (size_t)*w * 4;
        for (int x = 0; x < *w; x++) {
            if (row[(size_t)x * 4 + 3] < 128) continue;
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
        }
    }
    if (x1 < 0 || (x0 == 0 && y0 == 0 && x1 == *w - 1 && y1 == *h - 1)) return false;
    const int nw = x1 - x0 + 1, nh = y1 - y0 + 1;
    std::vector<unsigned char> out((size_t)nw * (size_t)nh * 4);
    for (int y = 0; y < nh; y++)
        std::copy_n(rgba->data() + ((size_t)(y0 + y) * (size_t)*w + (size_t)x0) * 4, (size_t)nw * 4,
                    out.data() + (size_t)y * (size_t)nw * 4);
    *rgba = std::move(out);
    *w = nw;
    *h = nh;
    return true;
}

// Whether a picture w wide stands in better than one bestW wide (0: none yet) for one that is still being
// made at wantW: the smallest that is large enough, else the largest.
inline bool standsInBetter(int w, int bestW, int wantW) {
    if (bestW <= 0) return true;
    if (w >= wantW) return bestW < wantW || w < bestW;
    return bestW < wantW && w > bestW;
}

}  // namespace esdeart
}  // namespace android
