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

// The posters of the video rows: which are read, which stay in graphics memory. A row asks for its poster
// as it is drawn, so only the rows on the screen are read, a few at a time on a worker, and the ones not
// drawn for the longest go over a limit. The textures themselves are the caller's to make and delete.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <map>
#include <string>
#include <vector>

namespace android {

class PosterCache {
public:
    using Tex = unsigned int;               // GLuint
    static constexpr size_t kKept = 64;     // more only when one frame draws more
    static constexpr int kReads = 4;        // asked for and not landed

    // The poster to draw now, 0 while there is none. *ticket is not 0 when the caller is to read it and
    // answer with landed().
    Tex draw(const std::string& path, uint64_t* ticket) {
        *ticket = 0;
        auto it = mPosters.find(path);
        if (it == mPosters.end()) {
            if (mReading >= kReads) return 0;   // asked for again by a later frame
            it = mPosters.emplace(path, Poster{}).first;
            it->second.ticket = *ticket = ++mTickets;
            mReading++;
        }
        it->second.drawn = mFrame;
        return it->second.tex;
    }

    // A read came back. False when its poster is not wanted any more (let go of, or replaced since):
    // nothing is made of it.
    bool landed(const std::string& path, uint64_t ticket) {
        mReading--;
        auto it = mPosters.find(path);
        if (it == mPosters.end() || it->second.ticket != ticket) return false;
        it->second.ticket = 0;
        return true;
    }
    // After landed(): its texture. Without one the row has no poster, and it is not read every frame.
    void put(const std::string& path, Tex tex) {
        auto it = mPosters.find(path);
        if (it != mPosters.end()) it->second.tex = tex;
    }

    // A new frame begins. Returns the textures to delete: over the limit, those drawn longest ago, never
    // one of the last frame.
    std::vector<Tex> frame() {
        std::vector<Tex> out;
        while (mPosters.size() > kKept) {
            auto oldest = mPosters.end();
            for (auto it = mPosters.begin(); it != mPosters.end(); ++it)
                if (it->second.ticket == 0 && it->second.drawn < mFrame
                    && (oldest == mPosters.end() || it->second.drawn < oldest->second.drawn)) oldest = it;
            if (oldest == mPosters.end()) break;
            if (oldest->second.tex) out.push_back(oldest->second.tex);
            mPosters.erase(oldest);
        }
        mFrame++;
        return out;
    }

    // The poster has changed: read again when next drawn. Returns the texture to delete, or 0.
    Tex forget(const std::string& path) {
        auto it = mPosters.find(path);
        if (it == mPosters.end()) return 0;
        const Tex tex = it->second.tex;
        mPosters.erase(it);
        return tex;
    }
    // All of them, for the same.
    std::vector<Tex> clear() {
        std::vector<Tex> out;
        for (const auto& p : mPosters) if (p.second.tex) out.push_back(p.second.tex);
        mPosters.clear();
        return out;
    }

    size_t size() const { return mPosters.size(); }

private:
    struct Poster {
        Tex tex = 0;
        uint64_t ticket = 0;   // of the read that is out, 0 = none
        uint64_t drawn = 0;    // the last frame that drew it
    };
    std::map<std::string, Poster> mPosters;   // by the video's path
    uint64_t mFrame = 1, mTickets = 0;
    int mReading = 0;
};

}  // namespace android
