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

// How the fonts and their pack are read from the card: into memory of Nano's own, never mapped. A read can take
// as long as the card likes, so only threads that may wait use one: the background reader (NanoFontWorker.h) and
// the programs that draw on a thread of their own. The tests give readers of their own that are slow, stop, or
// fail.
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "NanoFontIndex.h"
#include "NanoFontStore.h"

namespace android {
namespace nanofont {

class OpenedFont;   // NanoFontStream.h

class FontReader {
 public:
    static constexpr int64_t kNoFile = -1;   // there is no such file, and asking again does not help
    static constexpr int64_t kError = -2;    // the card did not say

    virtual ~FontReader() = default;
    // The file's bytes, kNoFile or kError.
    virtual int64_t size(const std::string& path) = 0;
    // All n bytes from `off`; false when they did not all come.
    virtual bool read(const std::string& path, uint32_t off, void* dst, uint32_t n) = 0;
};

// Opens a font for the background reader (NanoFontStream.h's fontOpener). nullptr: *never says that asking
// again does not help. *why goes to the log.
using OpenFontFn = std::function<std::shared_ptr<OpenedFont>(std::shared_ptr<FontReader> reader, const std::string& path,
                                                             int face, bool whole, bool* never, std::string* why)>;

// The card. One thread's. A file it has read from stays open.
class FileReader : public FontReader {
 public:
    FileReader() = default;
    FileReader(const FileReader&) = delete;
    FileReader& operator=(const FileReader&) = delete;
    ~FileReader() override {
        for (const auto& [path, fd] : mFds) close(fd);
    }

    int64_t size(const std::string& path) override {
        const int fd = open(path);
        if (fd < 0) return errno == ENOENT || errno == ENOTDIR || errno == EACCES ? kNoFile : kError;
        struct stat st = {};
        if (fstat(fd, &st) != 0) return kError;
        return S_ISREG(st.st_mode) ? (int64_t)st.st_size : kNoFile;
    }

    bool read(const std::string& path, uint32_t off, void* dst, uint32_t n) override {
        const int fd = open(path);
        if (fd < 0) return false;
        uint8_t* to = static_cast<uint8_t*>(dst);
        while (n > 0) {
            const ssize_t got = pread(fd, to, n, (off_t)off);
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) return false;
            to += got;
            off += (uint32_t)got;
            n -= (uint32_t)got;
        }
        return true;
    }

 private:
    int open(const std::string& path) {
        const auto it = mFds.find(path);
        if (it != mFds.end()) return it->second;
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd >= 0) mFds[path] = fd;
        return fd;
    }
    std::map<std::string, int> mFds;
};

// A whole small file, such as the index. false: not read.
inline bool readAll(FontReader& reader, const std::string& path, uint32_t atMost, std::vector<uint8_t>* out) {
    const int64_t n = reader.size(path);
    if (n < 0 || n > (int64_t)atMost) return false;
    out->resize((size_t)n);
    return reader.read(path, 0, out->data(), (uint32_t)n);
}

// Two names of one file, as /system/fonts/DroidSans.ttf is one of Roboto's.
inline bool sameFile(const std::string& a, const std::string& b) {
    struct stat x = {}, y = {};
    return stat(a.c_str(), &x) == 0 && stat(b.c_str(), &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

// The emoji font to use for the one at `path`. Android has two: the one with the usual name describes its pictures
// in a way FreeType does not draw (COLR version 1), so each would be an empty space at the cost of the whole file;
// NotoColorEmojiLegacy.ttf beside it holds pictures, as Linux's only one does.
inline std::string emojiFile(const std::string& path) {
    const std::string legacy = path.substr(0, path.rfind('.')) + "Legacy.ttf";
    return access(legacy.c_str(), R_OK) == 0 ? legacy : path;
}

// The index beside the pack in `dir`, or nullptr: without one the fonts are read by themselves.
inline std::shared_ptr<const FontIndex> readIndex(FontReader& reader, const std::string& dir, std::string* why = nullptr) {
    std::vector<uint8_t> bytes;
    if (!readAll(reader, dir + "/" + kIndexName, 4 * 1024 * 1024, &bytes)) {
        if (why) *why = "not read";
        return nullptr;
    }
    return FontIndex::parse(std::move(bytes), why);
}

// A part of the pack. nullptr: *damaged says whether it was read but is not what the index describes, so
// that reading it again would not help.
inline std::shared_ptr<const FontBlock> readPart(FontReader& reader, const std::string& pack, const FontIndex::Part& part,
                                                 bool* damaged) {
    *damaged = false;
    const int64_t size = reader.size(pack);
    if (size == FontReader::kNoFile || (size >= 0 && (uint64_t)part.off + part.len > (uint64_t)size)) {
        *damaged = true;
        return nullptr;
    }
    std::vector<uint8_t> bytes(part.len);
    if (!reader.read(pack, part.off, bytes.data(), part.len)) return nullptr;
    std::shared_ptr<const FontBlock> block;
    if (crc32Of(bytes.data(), bytes.size()) == part.crc) block = FontBlock::fromPart(std::move(bytes));
    *damaged = !block;
    return block;
}

}  // namespace nanofont
}  // namespace android
