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

// The firmware's clock and time zone (platform/seams/Clock.h): the commands System Settings > Date
// and Time and the setup wizard ran (NanoMenuPS3Menu.cpp's Set Manually, Daylight Saving, Set via
// Internet, setClockFromInternet and closeTimezoneGlobe), as they were, but for the zone's quotes: its name
// comes from a file or a stored setting.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <string>

#include "NanoLaunch.h"   // shellQuote
#include "platform/seams/Clock.h"

namespace nanoseam {
namespace sysclock {

namespace {

int run(const char* cmd) {
    return system(cmd);
}

}  // namespace

// Set Manually: turn network time off so the manual instant sticks, then set the clock.
void setTimeManually(long long epochMs) {
    if (epochMs <= 0) return;
    run("settings put global auto_time 0 2>/dev/null");
    char cmd[96];
    snprintf(cmd, sizeof(cmd), "cmd alarm set-time %lld 2>/dev/null", epochMs);   // set-time wants MILLISECONDS
    run(cmd);
}

// Turn Android automatic time on for ongoing syncs, then ACTIVELY fetch the current UTC and set the
// clock: the network_time_update service is not reachable on this build, so just enabling auto_time
// does not re-sync (it stays on whatever Set Manually left). curl the Date response header (UTC,
// second precision) and set-time from it.
bool setFromInternet() {
    run("settings put global auto_time 1 2>/dev/null");
    FILE* f = popen("curl -sI --max-time 8 http://example.com 2>/dev/null | grep -i '^date:'", "r");
    if (!f) return false;
    char line[160] = {};
    bool got = fgets(line, sizeof(line), f) != nullptr;
    pclose(f);
    const char* colon = got ? strchr(line, ':') : nullptr;   // after "Date"
    if (!colon) return false;
    const char* ds = colon + 1;
    while (*ds == ' ') ds++;                                   // -> "Wed, 04 Jun 2026 13:57:10 GMT"
    struct tm tmv;
    memset(&tmv, 0, sizeof(tmv));
    if (!strptime(ds, "%a, %d %b %Y %H:%M:%S", &tmv)) return false;
    time_t epoch = timegm(&tmv);                               // header is GMT/UTC
    if (epoch <= 0) return false;
    char cmd[96];
    snprintf(cmd, sizeof(cmd), "cmd alarm set-time %lld 2>/dev/null", (long long)epoch * 1000LL);
    return run(cmd) == 0;
}

// Daylight Saving: a manual zone override, so auto_time_zone is turned off.
void setTimeZoneManually(const std::string& tz) {
    if (tz.empty()) return;
    run("settings put global auto_time_zone 0 2>/dev/null");
    std::string c = "cmd alarm set-timezone " + nanolaunch::shellQuote(tz) + " 2>/dev/null";
    run(c.c_str());
}

// Set via Internet: automatic zone on, and back to the real zone Daylight Saving Off stood in for.
void setAutoTimeZone(const std::string& olson) {
    run("settings put global auto_time_zone 1 2>/dev/null");
    if (!olson.empty())
        run(("cmd alarm set-timezone " + nanolaunch::shellQuote(olson) + " 2>/dev/null").c_str());
}

// The time zone globe's apply.
void setTimeZone(const std::string& tz) {
    if (tz.empty()) return;
    run(("setprop persist.sys.timezone " + nanolaunch::shellQuote(tz)).c_str());
}

}  // namespace sysclock
}  // namespace nanoseam
