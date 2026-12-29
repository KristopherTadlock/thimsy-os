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

// Linux's menu feed (platform/seams/MenuFeed.h): padd's tap, through the platform's own input
// policy (LinuxInputPolicy, made by LinuxPlatform; input::active()).

#include "platform/seams/MenuFeed.h"

#include <linux/input.h>

#include <cutils/properties.h>

#include "InputPolicy.h"
#include "thimsy/padd_protocol.h"

static_assert(nanoseam::kMenuSummonEvent == nanolinux::input::kTapSummonRecord,
              "the menu feed's summons are padd's summon records");
static_assert(nanoseam::kMenuSummonEvent > EV_MAX, "a summon is no input event type");

namespace nanoseam {

bool menuFeedPresent() { return true; }

void menuFeedStandby(bool on) {
    if (nanolinux::input::LinuxInputPolicy* in = nanolinux::input::active()) in->standby(on);
}

int menuFeedFd() {
    nanolinux::input::LinuxInputPolicy* in = nanolinux::input::active();
    return in && in->silenced() ? in->tapFd() : -1;
}

int menuFeedSummonSeq() { return property_get_int32(thimsy::padd::kSummonSeqKey, 0); }

size_t readMenuFeed(std::vector<struct input_event>* out, std::vector<int>* ruleCodes) {
    nanolinux::input::LinuxInputPolicy* in = nanolinux::input::active();
    if (!in) return 0;
    return in->silenced() ? in->readTap(out, nullptr, ruleCodes) : in->readStandby();
}

}  // namespace nanoseam
