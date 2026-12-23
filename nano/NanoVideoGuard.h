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

// NanoVideoGuard: what NanoVideo decides about a decoder without touching it: how often a clip's
// decoder may be built again, when a silent decoder counts as stalled, and how much of a decoded
// picture its memory really holds. Header only, host-tested (test/unit/NanoVideoGuard_test.cpp).
#pragma once

#include <stdint.h>

#include <algorithm>

namespace nanovideo {

constexpr int64_t kSecNs = 1000000000LL;

// How often one clip's decoder may be built again. Each rebuild can cost a whole output pool until the
// clip is closed (Rockchip's codec2 service keeps the old one), so there are two limits:
//  - in a row, given back once pictures have come for kHealthyNs without a gap: one for a picture above
//    720p from the extractor, else four (the third and later try the software decoder);
//  - for the whole clip, never given back: the pools of three 1080p rebuilds, counted in pixels.
class RebuildBudget {
public:
    static constexpr int kInARow = 4;
    static constexpr int kHiResInARow = 1;
    static constexpr int64_t kMaxLostPixels = 3LL * 1920 * 1088;
    static constexpr int64_t kHealthyNs = 3 * kSecNs;
    static constexpr int64_t kGapNs = kSecNs;

    // Takes one rebuild: its number in the row (from 1), or 0 when none is left.
    int take(bool fed, int width, int height) {
        const int64_t px = (int64_t)std::max(width, 1) * std::max(height, 1);
        const int inARow = (!fed && px > 1280 * 720) ? kHiResInARow : kInARow;
        if (inARow_ >= inARow) return 0;
        if (lostPixels_ > 0 && lostPixels_ + px > kMaxLostPixels) return 0;
        lostPixels_ += px;
        lastNs_ = -1;
        return ++inARow_;
    }

    // A picture came out of the decoder.
    void picture(int64_t nowNs) {
        if (inARow_ == 0) return;
        if (lastNs_ < 0 || nowNs - lastNs_ >= kGapNs) runNs_ = nowNs;
        lastNs_ = nowNs;
        if (nowNs - runNs_ >= kHealthyNs) inARow_ = 0;
    }

private:
    int inARow_ = 0;
    int64_t lostPixels_ = 0;
    int64_t lastNs_ = -1;   // the last picture since the rebuild; -1: none yet
    int64_t runNs_ = 0;     // where the pictures without a gap began
};

// How long the decoder has been silent although it had work. Pauses, reads that wait for the network and
// a demuxer with nothing to give are not the decoder's fault and do not count.
class StallClock {
public:
    static constexpr int64_t kFedNs = 4 * kSecNs;
    static constexpr int64_t kExtractorNs = 7 * kSecNs;   // 1080p AVC can be slow to start after a boot
    static constexpr int64_t kDryNs = kSecNs;             // no input for this long: the demuxer has none
    static constexpr int64_t kSlowReadNs = kSecNs / 2;

    explicit StallClock(int64_t nowNs) { emptied(nowNs); }

    // A new or flushed decoder: it has the whole window for its first picture.
    void emptied(int64_t nowNs) { sinceNs_ = inputNs_ = nowNs; gave_ = false; }
    // Playback was paused until now.
    void paused(int64_t nowNs) { sinceNs_ = inputNs_ = nowNs; }
    // The decoder gave something.
    void output(int64_t nowNs) { sinceNs_ = nowNs; gave_ = true; }
    // It told its format.
    void alive(int64_t nowNs) { sinceNs_ = nowNs; }
    // Fed mode, once per round: whether there was input for it. Only a decoder that has given pictures is
    // excused when the input dries up; one that never gave any keeps its window.
    void input(bool have, int64_t nowNs) {
        if (have) inputNs_ = nowNs;
        else if (gave_ && nowNs - inputNs_ > kDryNs) sinceNs_ = nowNs;
    }
    // Reading one sample took this long.
    void read(int64_t tookNs) {
        if (tookNs > kSlowReadNs) sinceNs_ += tookNs;
    }

    static constexpr int64_t windowNs(bool fed) { return fed ? kFedNs : kExtractorNs; }
    bool stalled(int64_t nowNs, bool fed) const { return nowNs - sinceNs_ > windowNs(fed); }

private:
    int64_t sinceNs_ = 0;
    int64_t inputNs_ = 0;
    bool gave_ = false;
};

// The part of a picture's plane that its memory holds: of COLS x ROWS samples from (OX, OY), in a plane
// of LEN bytes. 0 x 0 when it holds none, or when a value makes no sense. A healthy frame gets all it
// asks for; a crop or stride that a damaged stream made up can never lead past the memory.
struct PlaneFit {
    int cols = 0;
    int rows = 0;
};

inline PlaneFit planeFit(int64_t len, int64_t rowStride, int64_t pixelStride, int64_t ox, int64_t oy,
                         int64_t cols, int64_t rows) {
    PlaneFit fit;
    if (len <= 0 || rowStride <= 0 || pixelStride <= 0 || ox < 0 || oy < 0 || cols <= 0 || rows <= 0) return fit;
    const int64_t first = ox * pixelStride;
    if (first >= rowStride) return fit;
    cols = std::min(cols, (rowStride - 1 - first) / pixelStride + 1);
    const int64_t last = first + (cols - 1) * pixelStride;   // the row's last sample
    if (last >= len) return fit;
    rows = std::min(rows, (len - 1 - last) / rowStride + 1 - oy);
    if (rows <= 0) return fit;
    fit.cols = (int)cols;
    fit.rows = (int)rows;
    return fit;
}

}  // namespace nanovideo
