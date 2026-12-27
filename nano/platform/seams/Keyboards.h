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

// Keyboards: which on-screen keyboard the system uses, for the shared code that switched Android's
// input methods with `ime`, read the current one from `dumpsys input_method`, and read the default
// one for a RetroArch launch's IME extra (Nano's own keyboard, the build's default, and the
// system's keyboard for a field on Dual Screen's second screen; C1, OA-4 follow-up; CU-W40-C1;
// the default, CU-W40-C1-5).
//
// Each platform:
//   Android (platform/firmware/Keyboards.cpp): the commands the shared code ran before, moved
//     unchanged: `ime enable <id>; ime set <id>`, `dumpsys input_method | grep -m1 mCurMethodId`,
//     `ime list -s`, `ime reset` and `settings get secure default_input_method`.
//   Linux (platform/linux/Keyboards.cpp): no input-method service. Nano draws its own keyboard over a
//     field of its own (NanoOsk), so there is nothing to switch: select answers true at once (no retry),
//     the current keyboard, the default and the list are empty, and reset does nothing.
//   The host (platform/host/Keyboards.cpp): records "keyboard select <id>" and "keyboard reset"
//     (FakeSys.h) and answers as Linux.
//
// Threads: any. Every call blocks while its command runs (Android: a few hundred milliseconds, more on
// the first boot): the callers run them on threads of their own, never on the render thread.
#pragma once

#include <string>

namespace nanoseam {
namespace keyboards {

// Makes the input method `id` (Android: "<package>/<service class>") enabled and current, and logs
// what the system said. False when the system does not know it yet (Android: "Unknown input method",
// as on the first boot before it has listed Nano's keyboard): the caller tries again later.
bool select(const std::string& id);

// The system's line naming its current input method (Android: dumpsys input_method's mCurMethodId
// line, as it is); "" when it cannot be read or there is none.
std::string currentLine();

// The input methods the system has enabled, one id a line (Android: `ime list -s`); "" when none.
std::string enabledList();

// Back to the system's default input methods (Android: `ime reset`), as its own setup would.
void reset();

// The system's default input method's id (Android: `settings get secure default_input_method`,
// trailing blanks trimmed, its "null" for unset read as none); "" when there is none or it cannot
// be read. The overlay's RetroArch launch passes it as the IME extra while it is non-empty.
std::string defaultId();

// Whether text copied in another program can be pasted with Nano's keyboard (NanoOsk.cpp): Android's
// system clipboard, through the system server; Linux has none, so its keyboard offers no Paste.
bool hasClipboard();

}  // namespace keyboards
}  // namespace nanoseam
