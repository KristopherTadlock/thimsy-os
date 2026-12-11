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

// The firmware's WriteBuffer (platform/seams/WriteBuffer.h): Nano writes the two sysctls itself, as
// nano-144's writeBufferLoop did (the code moved here unchanged).

#include "platform/seams/WriteBuffer.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "NanoWriteBufferCap.h"

namespace nanoseam {
namespace writebuffer {
namespace {

bool writeSmall(const char* path, const char* val) {
    const int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const ssize_t n = write(fd, val, strlen(val));
    close(fd);
    return n == (ssize_t)strlen(val);
}

}  // namespace

bool setCap(int64_t cap, int64_t was) {
    using namespace android::writebuf;
    char limit[32], background[32];
    snprintf(limit, sizeof limit, "%lld", (long long)cap);
    snprintf(background, sizeof background, "%lld", (long long)backgroundFor(cap));
    if (backgroundFirst(cap, was))
        return writeSmall(kDirtyBackgroundBytes, background) && writeSmall(kDirtyBytes, limit);
    return writeSmall(kDirtyBytes, limit) && writeSmall(kDirtyBackgroundBytes, background);
}

int64_t currentCap() {
    char buf[32] = {};
    const int fd = open(android::writebuf::kDirtyBytes, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    const ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    int64_t v = -1;
    if (n <= 0 || !android::writebuf::parseCap(buf, &v)) return -1;
    return v;
}

}  // namespace writebuffer
}  // namespace nanoseam
