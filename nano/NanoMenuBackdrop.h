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

// The blurred home behind the ES-DE menu (NanoMenuEsdeMenu.cpp): when the kept picture is taken again.
// Taking it copies the whole screen, about 20 ms on a tiler GPU, so not in every frame drawn.
#pragma once

#include <stdint.h>

#include <algorithm>
#include <iterator>

namespace android {
namespace menubackdrop {

// What the picture was taken of. Any difference takes it again in the same frame.
struct View {
    int w = 0, h = 0;                          // the menu's canvas
    int port[4] = {0, 0, 0, 0};                // where on the screen
    float turn[4] = {0.0f, 0.0f, 0.0f, 0.0f};  // the panel's rotation and flip
    unsigned theme = 0;                        // the parsed theme: its set, colours, options and system
    int system = -1, game = -1;
    bool gamelist = false;
    bool overApp = false;                      // over a running app, without the home's own background

    bool operator==(const View& o) const {
        return w == o.w && h == o.h && std::equal(std::begin(port), std::end(port), std::begin(o.port)) &&
               std::equal(std::begin(turn), std::end(turn), std::begin(o.turn)) && theme == o.theme &&
               system == o.system && game == o.game && gamelist == o.gamelist && overApp == o.overApp;
    }
};

class Keep {
public:
    static constexpr int64_t kMovingMs = 100;   // over a video, an animation or a text that scrolls
    static constexpr int64_t kStillMs = 1000;   // what nothing announces: the clock, the battery, a new cover

    // Whether to take the picture for a frame. moving: the home below is not at rest in this frame.
    bool due(const View& v, bool moving, int64_t nowMs) const {
        if (!mHave || !(v == mView)) return true;
        if (moving) return nowMs - mTakenMs >= kMovingMs;
        return mMoving || nowMs - mTakenMs >= kStillMs;   // a movement ends on its last picture
    }
    void taken(const View& v, bool moving, int64_t nowMs) {
        mHave = true;
        mView = v;
        mMoving = moving;
        mTakenMs = nowMs;
    }
    void forget() { mHave = false; }
    bool have() const { return mHave; }

private:
    bool mHave = false, mMoving = false;
    View mView;
    int64_t mTakenMs = 0;
};

}  // namespace menubackdrop
}  // namespace android
