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

// The CPU and GPU performance profiles (SEAM-SYS; docs/linux/IMPLEMENTATION.md B.10): Quick Menu >
// Device > Performance Mode, the Control Center's Performance tile, the screen-off clock and the
// per-game restore (NanoMenu::nanoApplyPerfClock and its callers). The user's chosen mode stays in
// persist.gammaos.performance_mode on every platform; these functions apply a mode, they do not
// store it.
//
//   firmware  /vendor/bin/setclock_<mode>.sh, in the background ("&") or waited for, as
//             nanoApplyPerfClock and the Quick Resume preview ran it.
//   linux     the thimsy-session request perf:<mode> (linux/docs/session.md; SESSION-SYS's Perf
//             module runs the family hook's perf-<mode> action as root and remembers the mode).
//   host      recorded (platform/host/FakeSys.h).
//
// Any thread. applyMode does not block. applyModeAndWait blocks until the profile is applied: the
// firmware's script runs to its end (it has a retry loop of up to 20 s); Linux waits for the
// session's answer, at most kPerfWaitMs.
//
// The fixed-performance mode while the in-game overlay is shown is not here: Nano writes
// sys.gammaos.nano.fixedperf as before, which Android's init turns into IPower's FIXED_PERFORMANCE
// and Linux's control keys into the session's perf:fixed-on and perf:fixed-off (S-4b).
#pragma once

#include <cstring>

namespace nanoseam {
namespace perf {

enum class Mode { Stock, Max, Powersave };

// How long Linux's applyModeAndWait waits for the session's answer.
constexpr int kPerfWaitMs = 2000;

// The mode a stored value names: "max" and "powersave"; anything else (unset, unknown) is Stock, as
// nanoApplyPerfClock validated it against the scripts that ship.
inline Mode parseMode(const char* value) {
    if (value != nullptr && std::strcmp(value, "max") == 0) return Mode::Max;
    if (value != nullptr && std::strcmp(value, "powersave") == 0) return Mode::Powersave;
    return Mode::Stock;
}

// The mode's name: the stored value, the firmware script's suffix and the session verb's argument.
inline const char* modeName(Mode mode) {
    switch (mode) {
    case Mode::Max:
        return "max";
    case Mode::Powersave:
        return "powersave";
    case Mode::Stock:
        break;
    }
    return "stock";
}

// Applies `mode` in the background.
void applyMode(Mode mode);

// Applies `mode` and returns once it is applied (see above for how long that can be).
void applyModeAndWait(Mode mode);

}  // namespace perf
}  // namespace nanoseam
