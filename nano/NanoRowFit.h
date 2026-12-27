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

// How much smaller a line of text is drawn so that it is no wider than the room it has. No Android code: host
// tested.
#pragma once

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

}  // namespace rowfit
}  // namespace android
