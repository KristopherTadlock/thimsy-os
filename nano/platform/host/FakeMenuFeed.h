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

// The host's menu feed (platform/seams/MenuFeed.h; FakeMenuFeed.cpp), standing in for Linux's padd
// tap (platform/linux/MenuFeed.cpp, CU-W40-D3-1) so the `--overlay` scenarios drive the menu through
// pollInput's feed as a device does (W40-D3c, CU-W40-D3-6). The runner writes events with the control
// channel's `feed <type> <code> <value>` (HostControl.h), each into a pipe; Nano reads them as Linux
// reads the tap:
//   - menuFeedFd() is the pipe's read end while the fake input policy has the game's pad silenced
//     (FakeInput.h's record: silenceGamePad, called by NanoMenu::menuFeedPoll while drop_input is set),
//     -1 otherwise, as Linux's tap is the feed only while the lease is held;
//   - readMenuFeed() hands over what the pipe holds while silenced, and otherwise drops it, as Linux's
//     standby connection drops what arrived before the lease (readStandby);
//   - menuFeedStandby() is recorded, and told to the runner on each change as
//     {"ev":"input","op":"standby","on":true|false}.
// A summon is an event of type nanoseam::kMenuSummonEvent (0xF5) whose code is the summon (1 to 3,
// NanoOverlayRaise.h), as padd's summon record reaches Nano on Linux. Each written event is told as
// {"ev":"feed","type":T,"code":C,"value":V}.
#pragma once

#include <cstddef>
#include <cstdint>

namespace nanohost {

// Makes the pipe and gives the control channel its `feed` handler. The host platform calls it once;
// again, it does nothing.
bool installMenuFeed();

// Writes one event into the feed, stamped now. false when the feed is not installed or full.
bool feedEvent(uint16_t type, uint16_t code, int32_t value);

struct MenuFeedRecord {
    bool installed = false;
    bool standby = false;
    int standbyCalls = 0;
    size_t written = 0;    // events written into the pipe
    size_t delivered = 0;  // events readMenuFeed handed to Nano
    size_t dropped = 0;    // events readMenuFeed dropped while the pad was not silenced
};
MenuFeedRecord menuFeedRecord();

// Closes the pipe and clears the record (tests only).
void resetMenuFeedForTest();

}  // namespace nanohost
