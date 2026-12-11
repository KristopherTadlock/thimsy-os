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

// MonitorModes: who holds a monitor's output mode, and how Nano's Output Resolution and Main Screen
// (NanoMenuMonitorMode.cpp) ask it (MONITOR-MODES; docs/linux/DECISIONS.md CU-W40-D7-2).
//
//   firmware  system_server holds it (nano-144's DisplayManagerService): displayCommand is
//             `timeout -s KILL 10 cmd display VERB ARGS 2>&1`, as NanoMenuMonitorMode.cpp ran it
//             before the seam; SurfaceFlinger changes the mode, and Nano follows the display
//             (followDisplay0), so renderTick and busy have nothing to do.
//   linux     the home Nano holds it (platform/linux/MonitorModes.h: the shared NanoMonitorHolder,
//             nano-144's verbs, over the shared NanoMonitorPolicy, its rules): displayCommand answers
//             in-process, line for line as Android's shell command; renderTick splashes again at the
//             held mode when the Holder changed it. gammaos-main fails: no Dual Screen on Linux.
//   host      no monitor: every command fails as the firmware's does with none.
//
// displayCommand: Nano's worker thread; blocks (try waits for the mode, up to 3.5 s; the firmware's
// is killed at 10 s). Its text (stdout and stderr) to *out; true for exit 0.
// renderTick and busy: the render thread, each frame of the home (NanoMenu::externalDisplayTick);
// cheap while nothing is due.
#pragma once

#include <string>

namespace nanoseam {
namespace monitormodes {

// `cmd display VERB ARGS` (VERB gammaos-monitor-mode or gammaos-main).
bool displayCommand(const char* verb, const std::string& args, std::string* out);

// The held mode's timers; true when the output was splashed again (its size may have changed: the
// caller takes the new size, as readyToRun takes it).
bool renderTick();

// Whether renderTick has something due soon (a trial, an applying marker's time), so the render
// loop keeps its frames coming.
bool busy();

}  // namespace monitormodes
}  // namespace nanoseam
