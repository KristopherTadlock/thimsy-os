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

// The host's WriteBuffer (platform/seams/WriteBuffer.h): nothing is written; the last cap is kept, so
// writeBufferLoop runs as on a device.

#include "platform/seams/WriteBuffer.h"

#include <atomic>

#include "NanoWriteBufferCap.h"

namespace nanoseam {
namespace writebuffer {
namespace {
std::atomic<int64_t> gCap{android::writebuf::kIdleCap};
}  // namespace

bool setCap(int64_t cap, int64_t /*was*/) {
    if (!android::writebuf::capOk(cap)) return false;
    gCap.store(cap);
    return true;
}

int64_t currentCap() { return gCap.load(); }

}  // namespace writebuffer
}  // namespace nanoseam
