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

// Asked before libziparchive opens a zip. A zip that says it has files, in a list ("central directory") of
// no bytes, ends the program there: the library maps the empty list, gets address 0 for it and reads its
// first record from there. On Android it is the system's own library, so Nano refuses such a file first,
// on both builds. Everything else, damaged or not understood here, is left to the library, so that a zip
// it opens is never refused.
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

namespace nanoarc {

constexpr size_t kZipEndBytes = 22;                       // the end record, without its comment
constexpr size_t kZipTailBytes = kZipEndBytes + 65535;    // where the library looks for it
constexpr size_t kZip64LocatorBytes = 20;                 // right before the end record, names the zip64 one
constexpr size_t kZip64EndBytes = 56;
constexpr size_t kZipListRecordBytes = 46;                // the least one file takes in the list

inline uint64_t zipNumber(const uint8_t* p, size_t bytes) {
    uint64_t v = 0;
    for (size_t i = bytes; i-- > 0;) v = v << 8 | p[i];
    return v;
}

// Whether a zip of fileBytes bytes says it has files and has no room for one in its list. The library
// refuses every such list itself but the one of no bytes. readAt(offset, buffer, bytes) reads all the bytes
// or returns false.
template <typename ReadAt>
bool zipListMissing(uint64_t fileBytes, ReadAt readAt) {
    if (fileBytes < kZipEndBytes) return false;
    std::vector<uint8_t> tail((size_t)std::min<uint64_t>(fileBytes, kZipTailBytes));
    const uint64_t tailAt = fileBytes - tail.size();
    if (!readAt(tailAt, tail.data(), tail.size())) return false;
    // The last one in the file counts, also when it is in a comment.
    size_t i = tail.size() - kZipEndBytes;
    while (zipNumber(&tail[i], 4) != 0x06054b50) {
        if (i-- == 0) return false;
    }
    const uint8_t* end = &tail[i];
    uint64_t filesHere = zipNumber(end + 8, 2), files = zipNumber(end + 10, 2);
    uint64_t listBytes = zipNumber(end + 12, 4);
    if (filesHere == UINT16_MAX || files == UINT16_MAX || listBytes == UINT32_MAX ||
        zipNumber(end + 16, 4) == UINT32_MAX || zipNumber(end + 20, 2) == UINT16_MAX) {
        const uint64_t endAt = tailAt + i;
        uint8_t locator[kZip64LocatorBytes] = {}, end64[kZip64EndBytes] = {};
        if (endAt < sizeof(locator) || !readAt(endAt - sizeof(locator), locator, sizeof(locator)) ||
            zipNumber(locator, 4) != 0x07064b50) return false;
        const uint64_t end64At = zipNumber(locator + 8, 8);
        if (fileBytes < sizeof(end64) || end64At > fileBytes - sizeof(end64) ||
            !readAt(end64At, end64, sizeof(end64)) || zipNumber(end64, 4) != 0x06064b50) return false;
        filesHere = zipNumber(end64 + 24, 8);
        files = zipNumber(end64 + 32, 8);
        listBytes = zipNumber(end64 + 40, 8);
    }
    return (filesHere != 0 || files != 0) && listBytes < kZipListRecordBytes;
}

// The same for a file. false when it can't be read: the library then says what is wrong. It reads the end
// of the file once, which the library reads again from memory.
inline bool zipFileListMissing(const std::string& path) {
    // O_NONBLOCK: a FIFO of that name must not hang the caller.
    const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    bool missing = false;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
        missing = zipListMissing((uint64_t)st.st_size, [fd](uint64_t at, uint8_t* buf, size_t bytes) {
            while (bytes > 0) {
                const ssize_t n = pread(fd, buf, bytes, (off_t)at);
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) return false;
                buf += n;
                at += (uint64_t)n;
                bytes -= (size_t)n;
            }
            return true;
        });
    }
    close(fd);
    return missing;
}

}  // namespace nanoarc
