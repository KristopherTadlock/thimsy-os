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

// Linux's performance profiles (platform/seams/PerfMode.h): the thimsy-session request
// perf:<mode>. The session runs as root, so it, not Nano, runs the family hook's perf-<mode>
// action (SESSION-SYS's Perf module; linux/docs/session.md). Nano writes no sysfs. Nano will not be
// root (OA-27; today it still is): the privileged work goes through the session now, so nothing
// changes when Nano drops root.

#define LOG_TAG "ThimsyPerfMode"

#include "platform/seams/PerfMode.h"

#include <string>

#include <log/log.h>

#include "SysSeams.h"

namespace nanolinux {
namespace sysseams {

std::string perfVerb(nanoseam::perf::Mode mode) {
    return std::string("perf:") + nanoseam::perf::modeName(mode);
}

}  // namespace sysseams
}  // namespace nanolinux

namespace nanoseam {
namespace perf {

void applyMode(Mode mode) {
    nanolinux::sysseams::request(nanolinux::sysseams::perfVerb(mode));
}

void applyModeAndWait(Mode mode) {
    const nanolinux::sysseams::Answer a =
        nanolinux::sysseams::requestAndWait(nanolinux::sysseams::perfVerb(mode), kPerfWaitMs);
    if (a != nanolinux::sysseams::Answer::Ok) ALOGW("performance mode %s: not confirmed by the session", modeName(mode));
}

}  // namespace perf
}  // namespace nanoseam
