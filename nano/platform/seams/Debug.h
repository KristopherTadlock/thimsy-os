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

// USB / Wireless Debugging's credential rule (parity-14; FEATURE-GAPS S-21; NanoDebugGate.h).
// On Android adbd asks per computer and per network and Nano asks nothing, so passwordSet() is
// true and setPassword() is never called. On Linux both switches are SSH and refuse to turn on
// while root's password is still the public default and no authorized key exists:
//   - passwordSet() reads the session's answer (sys.thimsy.ssh.credential) without waiting; unset
//     reads as no, so a switch stays off. Any thread.
//   - setPassword() hands the keyboard's text to the session, which sets it as root through
//     thimsy-ssh-passwd (Nano runs as nano and cannot write root's hash): a new 0600 file in
//     Nano's own folder, then debug:set-password:<nonce>, waited on. Only the hash is kept; the
//     text never reaches the store or a command line. Blocks: a worker thread only.
//     SetResult says why it was refused; Public is the published default password, which a
//     release image never takes, and TooLong one SSH would refuse at every login.
//   - helpText() is the row's own description where it differs from Android's adb text, else
//     nullptr.
#pragma once

#include <string>

namespace nanoseam {
namespace debug {

enum class SetResult {
    Ok,
    Public,   // the published default password, which everybody knows; nothing changed
    TooLong,  // longer than SSH takes; nothing changed
    Failed,   // not set, for any other reason (the log says which)
};

bool passwordSet();
SetResult setPassword(const std::string& text);
const char* helpText(const char* label);   // "USB Debugging" / "Wireless Debugging", or nullptr
void setPasswordSetForTest(bool on);       // the host's switch; a no-op elsewhere

}  // namespace debug
}  // namespace nanoseam
