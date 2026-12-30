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

// Linux's LaunchWatch (platform/seams/LaunchWatch.h; CU-W40-C3, nano-144 launchhang-7): the launch
// guard's three facts from the keys thimsy-stage and the session keep for the launch that runs, in
// place of Android's launch_app, win_drawn_pkg and launch_start_ms (which nothing on Linux writes
// for a running game: the launcher clears launch_app at the hand-off, and no system_server draws
// windows). The rule that reads them stays NanoLaunchGuard.h's.

#include "platform/seams/LaunchWatch.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

#include <string>

#include <android-base/properties.h>

#include "thimsy/padd_protocol.h"   // kGameDefinitionKey: the session's key, spelled once (CU-WAVE3-8)

namespace nanoseam {
namespace launchwatch {

namespace {

// The launch's definition, which the session keeps for the launch's length (libthimsy's spelling).
const char* const kAppKey = ::thimsy::padd::kGameDefinitionKey;
// The stage's keys (rust/crates/thimsy-stage/src/core/stage_core.rs; linux/docs/session.md). The stage is
// MIT and reads no Nano header, so each side names them; launchwatch_test and stage_core_test pin both.
const char kDrawnKey[] = "sys.thimsy.game.drawn";      // the stage: the definition at the first frame
const char kStartKey[] = "sys.thimsy.game.start_ms";   // the stage: its start, CLOCK_BOOTTIME ms
const char kPidKey[] = "sys.thimsy.game.pid";          // the session: the running game's pid

// A whole positive number of milliseconds, else 0 (unknown: the guard then judges nothing).
int64_t millisOf(const std::string& v) {
    if (v.empty()) return 0;
    char* end = nullptr;
    errno = 0;
    const long long n = strtoll(v.c_str(), &end, 10);
    if (errno != 0 || end == v.c_str() || *end != '\0' || n <= 0) return 0;
    return static_cast<int64_t>(n);
}

// Whether the session's game runs: its pid key names a live process.
bool gameRuns() {
    const std::string v = android::base::GetProperty(kPidKey, "");
    char* end = nullptr;
    const long pid = v.empty() ? 0 : strtol(v.c_str(), &end, 10);
    return pid > 1 && end != nullptr && *end == '\0' && (kill((pid_t)pid, 0) == 0 || errno == EPERM);
}

}  // namespace

Signals current() {
    Signals s;
    s.app = android::base::GetProperty(kAppKey, "");
    s.drawn = android::base::GetProperty(kDrawnKey, "");
    s.startMs = millisOf(android::base::GetProperty(kStartKey, ""));
    return s;
}

std::string drawn() { return android::base::GetProperty(kDrawnKey, ""); }

// The Close row's facts (seams/LaunchWatch.h): one game runs at a time, so while the
// session's game pid runs, the app with focus is that game; once the pid is cleared or
// dead, it is gone. Before any game ran the pid key is empty and nothing has focus, so
// published is the key having been written at all is not distinguishable here: a focus
// exists only over a launch, whose pid the session wrote, so empty means gone.
LiveFacts liveFacts(const std::string& pkg) {
    LiveFacts f;
    f.published = true;
    const bool running = gameRuns();
    f.front = running ? pkg : std::string();
    f.frontGone = !running;
    return f;
}

// The session writes the package before the pids and clears the pids first (launch.rs's set_game_keys and
// clear_keys), so with a live pid the package is this launch's.
std::string runningPackage() {
    if (!gameRuns()) return "";
    const std::string pkg = android::base::GetProperty(::thimsy::padd::kGamePackageKey, "");
    return pkg.empty() ? android::base::GetProperty(kAppKey, "") : pkg;
}

}  // namespace launchwatch
}  // namespace nanoseam
