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

// The system clock and time zone (SEAM-SYS; docs/linux/IMPLEMENTATION.md B.10): System Settings >
// Date and Time's Set via Internet, Set Manually, Daylight Saving and the time zone globe, and the
// setup wizard's network time (NanoMenuPS3Menu.cpp and NanoMenuSetupWizard.cpp). Network time on or
// off is the settings row global auto_time (on Linux persist.thimsy.time.ntp, settings.d/sys.inc).
//
//   firmware  Android's commands, as the menus ran them: settings put global auto_time and
//             auto_time_zone, cmd alarm set-time <ms> and set-timezone <zone>, setprop
//             persist.sys.timezone, and the HTTP Date header fetched with curl.
//   linux     setTimeManually: persist.thimsy.time.ntp=0 (the session's Clock module stops D40time),
//             then the session request set-time:<ms> (clock_settime and the RTC, as root).
//             setFromInternet: persist.thimsy.time.ntp=1, then the request sync-time (ntpd once, then
//             the RTC); it waits for the session's answer. The zones: SystemActions::setTimeZone
//             (the localtime link and persist.sys.timezone). Linux has no automatic time zone, and
//             neither has Android here (no telephony or location provider), so setAutoTimeZone only
//             goes back to the named zone.
//   host      recorded (platform/host/FakeSys.h); setFromInternet answers what the test set.
//
// Call them from a worker thread: the firmware's commands take seconds, and setFromInternet blocks
// for the fetch (the firmware's curl gives up after 8 s; Linux waits at most kSyncWaitMs).
#pragma once

#include <string>

namespace nanoseam {
namespace sysclock {

// How long Linux's setFromInternet waits for the session's answer (ntpd's one try and the RTC).
// Longer than the try itself may take (THIMSY_NTP_SYNC_S in D40time, 20 s, up to a second more for its
// loop): giving up first says the clock could not be set, and the session then sets it.
// linux/tests/test_session_sys.py holds the two together.
constexpr int kSyncWaitMs = 22000;

// Set Manually: network time off, then the clock set to `epochMs` (milliseconds since the epoch,
// UTC). Nothing for epochMs <= 0.
void setTimeManually(long long epochMs);

// Set via Internet (and the setup wizard): network time on, then the clock set from the network now.
// True when the clock was set.
bool setFromInternet();

// Daylight Saving: the zone `tz` (an Olson id, or an Etc/GMT zone with no daylight saving) set by
// hand, so the automatic zone is turned off where there is one.
void setTimeZoneManually(const std::string& tz);

// Set via Internet: the automatic zone on where there is one, and back to `olson` when it is not
// empty (the zone that Daylight Saving Off stood in for).
void setAutoTimeZone(const std::string& olson);

// The time zone globe: `tz` becomes the system zone (persist.sys.timezone reads it back).
void setTimeZone(const std::string& tz);

}  // namespace sysclock
}  // namespace nanoseam
