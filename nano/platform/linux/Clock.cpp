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

// Linux's clock and time zone (platform/seams/Clock.h). Setting the clock needs root
// (CAP_SYS_TIME, /dev/rtc0), so it is a thimsy-session request (SESSION-SYS's Clock module):
// set-time:<epochMs> and sync-time. Nano will not be root (OA-27; today it still is): the privileged
// work goes through the session now, so nothing changes when Nano drops root. Network time on or off is persist.thimsy.time.ntp, which the
// module watches to start or stop D40time. The zone is the platform's SystemActions::setTimeZone.

#define LOG_TAG "ThimsyClock"

#include "platform/seams/Clock.h"

#include <string>

#include <cutils/properties.h>
#include <log/log.h>

#include "SysSeams.h"

namespace nanolinux {
namespace sysseams {

std::string setTimeVerb(long long epochMs) {
    return "set-time:" + std::to_string(epochMs);
}

}  // namespace sysseams
}  // namespace nanolinux

namespace nanoseam {
namespace sysclock {

namespace {

using namespace nanolinux::sysseams;

void setNetworkTime(bool on) {
    if (property_set(kNtpKey, on ? "1" : "0") != 0) ALOGE("could not write %s", kNtpKey);
}

void zone(const std::string& tz) {
    if (tz.empty()) return;
    if (nanoplat::SystemActions* a = actions()) a->setTimeZone(tz);
}

}  // namespace

void setTimeManually(long long epochMs) {
    if (epochMs <= 0) return;
    setNetworkTime(false);   // first, so D40time's ntpd does not undo the clock just set
    request(setTimeVerb(epochMs));
}

bool setFromInternet() {
    setNetworkTime(true);
    const Answer a = requestAndWait(kSyncTimeVerb, kSyncWaitMs);
    if (a != Answer::Ok) ALOGW("network time: the clock was not set");
    return a == Answer::Ok;
}

// No automatic zone on Linux: setting one by hand needs nothing turned off.
void setTimeZoneManually(const std::string& tz) {
    zone(tz);
}

// No automatic zone on Linux (nor a provider on Android here): only the way back to the real zone.
void setAutoTimeZone(const std::string& olson) {
    zone(olson);
}

void setTimeZone(const std::string& tz) {
    zone(tz);
}

}  // namespace sysclock
}  // namespace nanoseam
