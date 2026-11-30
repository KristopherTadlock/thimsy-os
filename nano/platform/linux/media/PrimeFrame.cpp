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

// See PrimeFrame.h. Written, not compiled yet (decision OA-36).

#include "PrimeFrame.h"

#include <vector>

namespace nanolinux {
namespace media {

int planesOf(uint32_t f) {
    if (f == kDrmNv12 || f == kDrmNv16 || f == kDrmNv15 || f == kDrmP010) return 2;
    if (f == kDrmYuv420) return 3;
    return 0;
}

std::vector<int32_t> primeAttribs(const PrimeFrame& f, bool withModifiers) {
    using namespace egltok;
    if (f.width <= 0 || f.height <= 0 || f.fourcc == 0) return {};
    if (f.planeCount < 1 || f.planeCount > 3) return {};
    const int want = planesOf(f.fourcc);
    if (want != 0 && want != f.planeCount) return {};
    bool anyModifier = false;
    for (int i = 0; i < f.planeCount; i++) {
        const PrimePlane& p = f.planes[i];
        if (p.fd < 0 || p.pitch == 0) return {};
        if (p.modifier == kDrmModInvalid) continue;
        anyModifier = true;
        // Without the modifiers extension only a linear buffer imports right.
        if (!withModifiers && p.modifier != kDrmModLinear) return {};
    }

    std::vector<int32_t> a = {
        kWidth, f.width,
        kHeight, f.height,
        kLinuxDrmFourcc, (int32_t)f.fourcc,
    };
    for (int i = 0; i < f.planeCount; i++) {
        const PrimePlane& p = f.planes[i];
        a.push_back(kPlaneFd[i]);
        a.push_back(p.fd);
        a.push_back(kPlaneOffset[i]);
        a.push_back((int32_t)p.offset);
        a.push_back(kPlanePitch[i]);
        a.push_back((int32_t)p.pitch);
        if (withModifiers && anyModifier) {
            // A plane with no modifier of its own shares the frame's (one buffer, one layout).
            uint64_t m = p.modifier;
            if (m == kDrmModInvalid) {
                for (int j = 0; j < f.planeCount; j++) {
                    if (f.planes[j].modifier != kDrmModInvalid) {
                        m = f.planes[j].modifier;
                        break;
                    }
                }
            }
            a.push_back(kPlaneModifierLo[i]);
            a.push_back((int32_t)(uint32_t)(m & 0xffffffffu));
            a.push_back(kPlaneModifierHi[i]);
            a.push_back((int32_t)(uint32_t)(m >> 32));
        }
    }

    YuvSpace space = f.space;
    if (space == YuvSpace::kUnknown) space = f.height >= 720 ? YuvSpace::kBt709 : YuvSpace::kBt601;
    a.push_back(kYuvColorSpaceHint);
    a.push_back(space == YuvSpace::kBt2020 ? kItuRec2020 : space == YuvSpace::kBt709 ? kItuRec709 : kItuRec601);
    a.push_back(kSampleRangeHint);
    a.push_back(f.range == YuvRange::kFull ? kYuvFullRange : kYuvNarrowRange);
    int32_t h = kChromaSiting0, v = kChromaSiting0_5;   // kLeft, and unknown
    if (f.siting == ChromaSiting::kCenter) {
        h = kChromaSiting0_5;
    } else if (f.siting == ChromaSiting::kTopLeft) {
        v = kChromaSiting0;
    }
    a.push_back(kChromaHorizontalSitingHint);
    a.push_back(h);
    a.push_back(kChromaVerticalSitingHint);
    a.push_back(v);
    a.push_back(kNone);
    return a;
}

}  // namespace media
}  // namespace nanolinux
