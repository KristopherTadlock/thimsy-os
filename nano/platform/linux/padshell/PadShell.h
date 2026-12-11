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

// thimsy-pad-shell (PADD-ACTIONS, W40-D5c; DECISIONS.md CU-W40-D5-10): Custom Button Actions' Run
// Shell Command on Linux. thimsy-session's PadShell module starts it, one command at a time, as an
// ordinary user (uid 1000, no other group, no_new_privs) with its output in
// /run/thimsy/log/pad-shell.log. It hands the command to system(), which this program links through
// the shell gate (ShellGate.h, --wrap=system as thimsy-nano and thimsy-nano-scrape): a command the
// gate passes runs under sh, a setprop, getprop or powerctl is routed, and anything else is refused
// with 127, its shape logged once. So a button runs what Nano itself may run, never more, and with
// an ordinary user's rights where Android's gammapad has root's (OQ-ACTIONS).
#pragma once

namespace nanolinux {
namespace padshell {

// Runs COMMAND through system() (the gate) and returns the program's exit code: the command's own
// code, 127 for a refusal or a missing program, 128 + the signal for a command a signal ended, and
// 2 for no command.
int run(const char* command);

}  // namespace padshell
}  // namespace nanolinux
