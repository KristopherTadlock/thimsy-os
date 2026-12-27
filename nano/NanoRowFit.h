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

// How a list row shares its width between a name at its left and a detail at its right edge, so one
// is never drawn over the other. No Android code: host tested.
#pragma once

#include <cmath>

namespace android {
namespace rowfit {

// What to multiply a text's size by so its width fits in room (1 when it already fits).
inline float shrink(float room, float width) {
    return room > 0.0f && width > room ? room / width : 1.0f;
}

// The same for one line of hints across a screen or a panel: untouched while all of it shows, else small
// enough to leave a margin.
inline float shrinkLine(float room, float width) {
    return width > room ? shrink(room * 0.96f, width) : 1.0f;
}

struct Scales { float name = 1.0f, detail = 1.0f; };

// room: from the name's left edge to the detail's right edge. Both keep their size when they fit with
// gap between them. Else the detail gets what the name leaves, at least two fifths, and the name the rest.
inline Scales fit(float room, float gap, float nameW, float detailW) {
    Scales s;
    const float usable = room - gap;
    if (usable <= 0.0f || nameW + detailW <= usable) return s;
    s.detail = shrink(std::fmax(usable * 0.4f, usable - nameW), detailW);
    s.name = shrink(usable - detailW * s.detail, nameW);
    return s;
}

}  // namespace rowfit
}  // namespace android
