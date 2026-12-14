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

// The host's LaunchWatch (platform/seams/LaunchWatch.h; CU-W40-C3): Android's three properties from
// the host's property store, so a headless scenario sets them as system_server and the overlay would.

#include "platform/seams/LaunchWatch.h"

#include <stdlib.h>

#include <string>

#include <android-base/properties.h>

namespace nanoseam {
namespace launchwatch {

Signals current() {
    Signals s;
    s.app = android::base::GetProperty("sys.gammaos.nano.launch_app", "");
    s.drawn = android::base::GetProperty("sys.gammaos.nano.win_drawn_pkg", "");
    s.startMs = atoll(android::base::GetProperty("sys.gammaos.nano.launch_start_ms", "0").c_str());
    return s;
}

std::string drawn() { return android::base::GetProperty("sys.gammaos.nano.win_drawn_pkg", ""); }

}  // namespace launchwatch
}  // namespace nanoseam
