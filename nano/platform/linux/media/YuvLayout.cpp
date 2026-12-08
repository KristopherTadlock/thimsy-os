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

// See YuvLayout.h. Written, not compiled yet (decision OA-36).

#include "YuvLayout.h"

namespace nanolinux {
namespace media {

namespace {

bool plane(PlaneUpload* p, uint32_t glFormat, int bytesPerTexel, int linesize, int rows, int visible) {
    if (linesize <= 0 || rows <= 0 || visible <= 0 || linesize % bytesPerTexel != 0) return false;
    p->glFormat = glFormat;
    p->bytesPerTexel = bytesPerTexel;
    p->texWidth = linesize / bytesPerTexel;
    p->texHeight = rows;
    if (p->texWidth < visible) return false;
    p->uScale = (float)visible / (float)p->texWidth;
    return true;
}

}  // namespace

UploadPlan planUpload(YuvLayout layout, int width, int height, const int linesize[3]) {
    UploadPlan u;
    if (width <= 0 || height <= 0 || !linesize) return u;
    const int cw = (width + 1) / 2, ch = (height + 1) / 2;   // 4:2:0 chroma
    bool ok = false;
    switch (layout) {
        case YuvLayout::kNv12:
            u.planes = 2;
            ok = plane(&u.plane[0], kGlLuminance, 1, linesize[0], height, width) &&
                 plane(&u.plane[1], kGlLuminanceAlpha, 2, linesize[1], ch, cw);
            break;
        case YuvLayout::kP010:
            u.planes = 2;
            u.nearest = true;
            ok = plane(&u.plane[0], kGlLuminanceAlpha, 2, linesize[0], height, width) &&
                 plane(&u.plane[1], kGlRgba, 4, linesize[1], ch, cw);
            break;
        case YuvLayout::kI420:
            u.planes = 3;
            ok = plane(&u.plane[0], kGlLuminance, 1, linesize[0], height, width) &&
                 plane(&u.plane[1], kGlLuminance, 1, linesize[1], ch, cw) &&
                 plane(&u.plane[2], kGlLuminance, 1, linesize[2], ch, cw);
            break;
        case YuvLayout::kI420Ten:
            u.planes = 3;
            u.nearest = true;
            ok = plane(&u.plane[0], kGlLuminanceAlpha, 2, linesize[0], height, width) &&
                 plane(&u.plane[1], kGlLuminanceAlpha, 2, linesize[1], ch, cw) &&
                 plane(&u.plane[2], kGlLuminanceAlpha, 2, linesize[2], ch, cw);
            break;
        case YuvLayout::kNone:
            break;
    }
    if (!ok) return UploadPlan();
    u.layout = layout;
    return u;
}

YuvMatrix yuvMatrix(YuvLayout layout, YuvSpace space, YuvRange range, int height) {
    if (space == YuvSpace::kUnknown) space = height >= 720 ? YuvSpace::kBt709 : YuvSpace::kBt601;
    const bool full = range == YuvRange::kFull;

    YuvMatrix m;
    // Every layout's samples become code / maximum code: 8-bit texels already are (/255); the 16-bit
    // ones arrive as value / 65535, so P010 (code << 6) and the low-bit 10-bit planes are rescaled.
    float maxCode = 255.0f;
    if (layout == YuvLayout::kP010) {
        maxCode = 1023.0f;
        m.sampleScale = 65535.0f / (1023.0f * 64.0f);
    } else if (layout == YuvLayout::kI420Ten) {
        maxCode = 1023.0f;
        m.sampleScale = 65535.0f / 1023.0f;
    }
    const float unit = maxCode == 255.0f ? 1.0f : 4.0f;   // 8-bit code values times this
    const float yOff = full ? 0.0f : 16.0f * unit / maxCode;
    const float cOff = 128.0f * unit / maxCode;
    const float yRange = full ? 1.0f : 219.0f * unit / maxCode;
    const float cRange = full ? 1.0f : 224.0f * unit / maxCode;

    float kr = 0.299f, kb = 0.114f;                        // BT.601
    if (space == YuvSpace::kBt709) {
        kr = 0.2126f;
        kb = 0.0722f;
    } else if (space == YuvSpace::kBt2020) {
        kr = 0.2627f;
        kb = 0.0593f;
    }
    const float kg = 1.0f - kr - kb;
    const float ys = 1.0f / yRange;
    // Column 0: Y; column 1: Cb; column 2: Cr. Rows: R, G, B.
    m.matrix[0] = ys;
    m.matrix[1] = ys;
    m.matrix[2] = ys;
    m.matrix[3] = 0.0f;
    m.matrix[4] = -2.0f * kb * (1.0f - kb) / kg / cRange;
    m.matrix[5] = 2.0f * (1.0f - kb) / cRange;
    m.matrix[6] = 2.0f * (1.0f - kr) / cRange;
    m.matrix[7] = -2.0f * kr * (1.0f - kr) / kg / cRange;
    m.matrix[8] = 0.0f;
    m.offset[0] = yOff;
    m.offset[1] = cOff;
    m.offset[2] = cOff;
    return m;
}

}  // namespace media
}  // namespace nanolinux
