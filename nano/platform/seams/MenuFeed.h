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

// The menu feed (OVERLAY-QM, CU-W40-D3-1): where the menu's input comes from while Nano holds the
// app's input (sys.gammaos.nano.drop_input) over a running game, when the platform does not leave the
// device nodes to Nano then. NanoMenu::menuFeedPoll reads it each pollInput, after silencing the
// game's pad (nanoplat::InputPolicy::silenceGamePad) exactly while drop_input is set, and pollInput
// reads its events after the device nodes, as one more device.
//
//   firmware  none: Android's overlay reads the device nodes itself while drop_input keeps the app's
//             input from it, and its PhoneWindowManager raises the overlay. menuFeedPresent() is
//             false, so NanoMenu makes none of the other calls; each is a no-op all the same.
//   linux     padd's tap (platform/linux/InputPolicy.h): the lease's connection while silenced, its
//             packets turned into input events by each pad's print; a summon record (padd's hotkey
//             layer saw a chord of the function button while the menu was shown) is an event of type
//             kMenuSummonEvent. The overlay instance keeps the connection while parked (standby), so
//             padd's summon gives it the lease at the chord itself (overlay.md 4.4).
//   host      a pipe the runner's `feed` lines fill, read as Linux reads the tap
//             (platform/host/FakeMenuFeed.h, CU-W40-D3-6).
//
// The render thread only. None blocks.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <vector>

struct input_event;

namespace nanoseam {

// An event of this type is a summon, not an input event: its code is NanoOverlayRaise.h's kSummon*
// (1 the Quick Menu, 2 Applications, 3 the button map). Above EV_MAX; padd's kTapSummonRecord.
constexpr uint16_t kMenuSummonEvent = 0xF5;

// This platform has a menu feed at all: the same answer for the whole run (false on the firmware).
// NanoMenu::menuFeedPoll and pollInput ask it first, so a platform without one pays for none of the
// feed's upkeep on every input poll (the drop_input read, the feed's read, the device list's copy).
bool menuFeedPresent();

// The parked overlay's standby (on) or none (off). A no-op where the platform has no feed. Cheap: a
// flag, and while on and not connected, a connect tried at most once a second.
void menuFeedStandby(bool on);

// The feed's descriptor while the game's pad is silenced, an identity for pollInput's per-device
// state (it changes when the feed is replaced); -1 otherwise and where the platform has none.
int menuFeedFd();

// The number of the summon the show key asks for (padd's kSummonSeqKey), which its record on the feed
// has as its value; 0 when there is none. The record comes after the keys, so the overlay may have
// raised and opened the feed by then: a record with the raise's own number is not another press.
int menuFeedSummonSeq();

// Appends the events waiting on the feed and returns how many. While the pad is not silenced it
// appends nothing (Linux: drops what waits on the standby connection and gives back a summon's
// lease that was not taken). ruleCodes, when given, gets one entry for each appended event: for a
// key, the code Custom Button Actions' capture stores for it (nanoabxy::ruleCode's code space: the
// pad's key as its source sent it, before the feed read it by its print; round 2's I1, DECISIONS.md
// CU-REVIEW-45), and the event's own code for anything else.
size_t readMenuFeed(std::vector<struct input_event>* out, std::vector<int>* ruleCodes = nullptr);

}  // namespace nanoseam
