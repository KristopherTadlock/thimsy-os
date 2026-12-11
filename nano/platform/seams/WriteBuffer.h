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

// WriteBuffer: setting the kernel write buffer's size that NanoWriteBuffer.h's controller decides
// (nano-144 wbuf-1 to wbuf-6; docs/linux/DECISIONS.md CU-W40-D8-6). The rules (the files, the order
// of the two writes, the range) are NanoWriteBufferCap.h's, the same on every platform.
//
//   firmware  Nano writes vm.dirty_bytes and vm.dirty_background_bytes itself, as nano-144 does.
//   linux     Nano (user nano, OA-27) cannot write /proc/sys: it puts the cap in sys.thimsy.wbuf.cap,
//             and the session's WriteBuffer module (root) writes both files by the same rules and
//             answers in sys.thimsy.wbuf.applied.
//   host      nothing is written; the last cap is kept in memory, so the loop runs as on a device.
//
// Both are called from writeBufferLoop's thread, at most every 100 ms; neither waits on storage.
#pragma once

#include <stdint.h>

namespace nanoseam {
namespace writebuffer {

// Sets the cap (bytes; NanoWriteBufferCap.h capOk), `was` the cap last set (-1 unknown). False when it
// could not be set or asked for; the loop tries again at its next look.
bool setCap(int64_t cap, int64_t was);

// The cap in force now, to see whether something else changed it since setCap (Android: init writes
// the idle size when the other Nano process stops). -1 when it cannot be read. Linux: the cap asked for
// while the session has not applied it yet, so a request in flight is not taken for a change.
int64_t currentCap();

}  // namespace writebuffer
}  // namespace nanoseam
