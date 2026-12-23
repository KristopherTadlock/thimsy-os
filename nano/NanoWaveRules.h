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

// The XMB wave's decisions that need no GL (NanoMenuPS3Bg.cpp): which files it takes, and when a
// failed load is tried again.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace android {
namespace waverules {

// ---- the two files of nano_xmb/wave ----
constexpr uint32_t kGrid = 128;
constexpr size_t kVerts = (size_t)kGrid * kGrid;
constexpr size_t kGeoBytes = kVerts * 9 * sizeof(float);   // clip4, normal3, uv2; no header
constexpr size_t kSeqHeader = 24;                          // "WSQ2", frames, grid, stride, -, z/w ratio
constexpr uint32_t kSeqStride = 3;                         // X, Y, W as half floats
constexpr size_t kSeqFrameBytes = kVerts * kSeqStride * sizeof(uint16_t);
constexpr uint32_t kSeqMaxFrames = 256;                    // the shipped file has 85
constexpr size_t kMaxFileBytes = kSeqHeader + kSeqMaxFrames * kSeqFrameBytes;   // 24 MB

inline bool geoOk(const uint8_t*, size_t size) { return size >= kGeoBytes; }

inline bool seqOk(const uint8_t* raw, size_t size) {
    if (size < kSeqHeader || memcmp(raw, "WSQ2", 4) != 0) return false;
    uint32_t h[3];   // frames, grid, stride
    memcpy(h, raw + 4, sizeof(h));
    if (h[0] == 0 || h[0] > kSeqMaxFrames || h[1] != kGrid || h[2] != kSeqStride) return false;
    return size >= kSeqHeader + h[0] * kSeqFrameBytes;
}

// ---- a load that failed ----
// Tried again after 2 s, then after twice as long each time, a minute at most: a missing file or a
// shader the driver refuses must not cost every frame, and a moment without memory must not cost the
// wave until the next start.
class Retry {
public:
    bool due(int64_t nowMs) const { return mWaitMs == 0 || nowMs >= mNextMs; }
    void failed(int64_t nowMs) {
        mWaitMs = mWaitMs == 0 ? 2000 : (mWaitMs >= 30000 ? 60000 : mWaitMs * 2);
        mNextMs = nowMs + mWaitMs;
    }
    void reset() { mWaitMs = 0; }
    int64_t waitMs() const { return mWaitMs; }

private:
    int64_t mWaitMs = 0;   // 0: nothing failed
    int64_t mNextMs = 0;
};

} // namespace waverules
} // namespace android
