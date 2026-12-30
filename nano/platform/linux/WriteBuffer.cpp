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

// Linux's WriteBuffer (platform/seams/WriteBuffer.h; docs/linux/DECISIONS.md CU-W40-D8-6): Nano runs
// as user nano (OA-27) and cannot write /proc/sys, so it asks the session, whose WriteBuffer module
// (rust/crates/thimsy-session/src/modules/write_buffer.rs, root) writes both files by
// NanoWriteBufferCap.h's rules and answers in kCapAppliedKey.

#include "platform/seams/WriteBuffer.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <cutils/properties.h>

#include "NanoWriteBufferCap.h"

namespace nanoseam {
namespace writebuffer {
namespace {

int64_t keyCap(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    int64_t cap = -1;
    return android::writebuf::parseCap(v, &cap) ? cap : -1;
}

int64_t kernelCap() {
    char buf[32] = {};
    const int fd = open(android::writebuf::kDirtyBytes, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    const ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    int64_t v = -1;
    if (n <= 0 || !android::writebuf::parseCap(buf, &v)) return -1;
    return v;
}

}  // namespace

// `was` is the session's to know: it reads the file before it writes.
bool setCap(int64_t cap, int64_t /*was*/) {
    if (!android::writebuf::capOk(cap)) return false;
    char v[32];
    snprintf(v, sizeof v, "%lld", (long long)cap);
    return property_set(android::writebuf::kCapRequestKey, v) == 0;
}

int64_t currentCap() {
    const int64_t asked = keyCap(android::writebuf::kCapRequestKey);
    // Nothing asked yet: the kernel's own (S00base's idle size at boot).
    if (asked < 0) return kernelCap();
    char applied[PROPERTY_VALUE_MAX] = {};
    property_get(android::writebuf::kCapAppliedKey, applied, "");
    char failed[48];
    snprintf(failed, sizeof failed, "%s%lld", android::writebuf::kCapError, (long long)asked);
    // Applied, or the session's write of this request failed: the kernel's own, so a failure reads
    // back as one, as on Android.
    if (strcmp(applied, failed) == 0) return kernelCap();
    int64_t done = -1;
    if (android::writebuf::parseCap(applied, &done) && done == asked) return kernelCap();
    // Asked and not applied yet: what was asked, so a request in flight is not taken for a change by
    // someone else.
    return asked;
}

}  // namespace writebuffer
}  // namespace nanoseam
