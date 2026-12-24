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

// The parts of the Control Center (NanoControlCenter.cpp) that need neither a screen nor a file.
#pragma once

#include <algorithm>
#include <string>

namespace android {
namespace nanocc {

// The Applications page: 5 apps in a row, 4 rows shown at once.
constexpr int kAppCols = 5;
constexpr int kAppRows = 4;

// The first row shown when `want` is asked for: the last row never leaves the bottom of the page.
inline int firstAppRow(int want, int apps) {
    const int rows = (apps + kAppCols - 1) / kAppCols;
    return std::max(0, std::min(want, rows - kAppRows));
}

// The darkest level a brightness slider sets, and the lowest the bottom screen wakes up to: some
// panels count to 255, others only to 15.
inline int darkestLevel(int max) { return std::max(1, std::min(4, max * 4 / 255)); }
inline int wakeLevel(int now, int max) {
    return now >= std::max(1, std::min(8, max * 8 / 255)) ? now : std::max(1, (max + 1) / 2);
}

// The CPU's load between two readings of /proc/stat. Its idle count can run ahead of the total.
inline int busyPct(unsigned long long total, unsigned long long idle) {
    if (total == 0 || idle >= total) return 0;
    return (int)(100.0 * (double)(total - idle) / (double)total);
}

// The idle times the bottom screen sleeps after, and the one a tap goes on to. A time that is not in
// the list goes on to the first.
constexpr int kTimeoutMs[] = {0, 15000, 30000, 60000, 120000, 300000, 600000};
constexpr int kTimeouts = (int)(sizeof(kTimeoutMs) / sizeof(kTimeoutMs[0]));
inline int nextTimeout(int ms) {
    for (int i = 0; i < kTimeouts; i++)
        if (kTimeoutMs[i] == ms) return kTimeoutMs[(i + 1) % kTimeouts];
    return kTimeoutMs[0];
}

// Whether the app opened on the bottom screen is stopped when the Control Center ends: not when it is the
// main app by now (sys.gammaos.nano.launch_app, while app_launched), as a game started in the same
// emulator from the home is.
inline bool stopsBottomApp(const std::string& bottomApp, const std::string& mainApp, bool appLaunched) {
    return !(appLaunched && bottomApp == mainApp);
}

}  // namespace nanocc
}  // namespace android
