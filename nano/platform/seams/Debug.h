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

// USB / Wireless Debugging's credential rule (parity-14; FEATURE-GAPS S-21).
// On Android adbd asks per computer/network and Nano asks nothing, so
// passwordSet() is true and setPassword() is never called. On Linux both
// switches are SSH and refuse to turn on while root's password is still the
// public default and no authorized key exists: Nano asks the session
// (debug:password-set, answered yes/no without Nano reading the hash file),
// opens its keyboard, and hands the text to setPassword(), which pipes it to
// thimsy-ssh-passwd --stdin (hash only kept, never on a command line or in
// the store). helpText() is the row's own description where it differs from
// Android's adb text, else nullptr. Called on the input thread; passwordSet
// may wait briefly for the session's answer.
#pragma once

#include <string>

namespace nanoseam {
namespace debug {

bool passwordSet();
bool setPassword(const std::string& text);
const char* helpText(const char* label);   // "USB Debugging" / "Wireless Debugging", or nullptr
void setPasswordSetForTest(bool on);       // the host's switch; a no-op elsewhere

}  // namespace debug
}  // namespace nanoseam
