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

// The rules of the background look at Wi-Fi and Bluetooth (NanoMenuNet.cpp): when it looks again, and what
// the menus show when a look got no answer or a switch is under way. Header only and plain C++, for the
// unit tests (test/unit/NanoNetPoll_test.cpp).
#pragma once

#include <cstdint>

namespace android {
namespace nanonetpoll {

// When to look: every 2 s in use, 4 s and then 8 s while idle. The pause counts from the end of a look,
// so one that took seconds (a daemon that does not answer) is not followed by the next at once.
class Pace {
 public:
    // `wanted`: the player is there, or a network screen is open; it ends a longer pause early.
    bool due(int64_t nowMs, bool wanted) const { return nowMs >= mNextMs || (mPauseMs > kShortMs && wanted); }
    void looked(int64_t endMs, bool active) {
        mPauseMs = active ? kShortMs : mPauseMs < 2 * kShortMs ? 2 * kShortMs : 4 * kShortMs;
        mNextMs = endMs + mPauseMs;
    }

 private:
    static constexpr int64_t kShortMs = 2000;
    int64_t mNextMs = 0;   // the first look at once
    int64_t mPauseMs = kShortMs;
};

// Looks in a row without an answer. The last known state stays for two of them (one timeout made the icons
// go and Network Status say there is no connection); after that it is unknown.
class Unanswered {
 public:
    // Told of each look: whether the last known state is to stay.
    bool keepLast(bool answered) {
        if (answered) {
            mCount = 0;
            return false;
        }
        if (mCount >= kHeld) return false;
        mCount++;
        return true;
    }

 private:
    static constexpr int kHeld = 2;
    int mCount = 0;
};

// Bluetooth just switched by the player: the choice is shown until the radio reports it or its time is up.
enum class BtChoice {
    None,      // no choice waits: what was seen
    Stands,    // the radio has yet to follow, or did not answer: the choice
    Reached,   // the radio follows: what was seen, and the choice is done
};
inline BtChoice btChoice(bool waiting, bool wantOn, bool answered, bool seenOn) {
    if (!waiting) return BtChoice::None;
    return answered && seenOn == wantOn ? BtChoice::Reached : BtChoice::Stands;
}

// Whether a look may say if the Wi-Fi radio is on. Not when the player's switch was under way as it began, nor
// when one began during it (the count of switches went on), even one that is done by its end: it may have read
// the radio before that followed, and the screens said "Wi-Fi is off" again.
inline bool tellsWifiRadio(bool answered, bool switchingBefore, int switchesBefore, int switchesAfter) {
    return answered && !switchingBefore && switchesBefore == switchesAfter;
}

}  // namespace nanonetpoll
}  // namespace android
