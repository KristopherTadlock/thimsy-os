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

// A media library's file (nano_music.json, nano_video.json, nano_photo.json) as one of the two Nanos has
// it: the menu's thread hands copies over, the writer's thread makes the newest into text and puts it on
// the drive. The home's Nano and the menu over a game each have their own copy of the library, so a write
// that finds the file changed since this process last read or wrote it is not made: the menu reads the
// file again.
// The threads and what waits between them are here; the file is Rust's (rust/crates/nano-core/src/library_file.rs).
#pragma once

#include <errno.h>
#include <stdint.h>
#include <sys/stat.h>
#include <time.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

#include "NanoAtomicFile.h"
#include "NanoFfiCall.h"

namespace android {
namespace libraryfile {

// Copies handed over and not on the drive yet, of every library of this process. Read by the overlay's
// SIGTERM handler, which may take no lock.
inline std::atomic<int> gWaiting{0};

// For a signal handler: waits until nothing waits any more, up to about `ms`.
inline void waitWritten(int ms) {
    for (int i = 0; i < ms / 10 && gWaiting.load() > 0; i++) {
        struct timespec t = {0, 10 * 1000000L};
        nanosleep(&t, nullptr);
    }
}

inline int64_t stampOf(const struct stat& st) {
    return (int64_t)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
}

enum class Put {
    Written,
    Nothing,   // the turn before wrote this one's state
    Changed,   // not written: the other Nano has written the file since
    Failed,    // not written, with errno: the file is as it was
};

template <typename Library>
class LibraryFile {
public:
    explicit LibraryFile(std::string path) : mPath(std::move(path)) {}
    LibraryFile(const LibraryFile&) = delete;
    LibraryFile& operator=(const LibraryFile&) = delete;

    const std::string& path() const { return mPath; }

    // The file was read: its stamp (of the open file, so a write right after is seen), -1 when there is
    // none. Only while no write waits.
    void wasRead(int64_t stamp) { mKnown.store(stamp); }

    // The file is not the one this process last read or wrote.
    bool changed() const { return stampNow() != mKnown.load(); }

    // Menu thread: the library as it is now. One not begun on yet is replaced.
    void hand(std::unique_ptr<Library> copy) {
        std::lock_guard<std::mutex> lk(mMu);
        if (!mNext) gWaiting.fetch_add(1);
        mNext = std::move(copy);
    }

    // Writer's thread: the newest copy, made into text by text(). On the drive when it returns Written.
    template <typename Text>
    Put put(Text&& text) {
        std::unique_ptr<Library> copy;
        {
            std::lock_guard<std::mutex> lk(mMu);
            copy = std::move(mNext);
        }
        if (!copy) return Put::Nothing;
        const Put did = write(text(*copy));
        const int err = errno;
        gWaiting.fetch_sub(1);
        errno = err;
        return did;
    }

private:
    int64_t stampNow() const { return nanoffi::call<int64_t>(nano_ffi_library_stamp, mPath); }
    Put write(const std::string& text) {
        const auto [error, stamp] =
            nanoffi::call<std::pair<int, std::optional<int64_t>>>(nano_ffi_library_write, mPath, text, mKnown.load());
        if (!nanoffi::done(error)) return Put::Failed;
        if (!stamp) return Put::Changed;
        mKnown.store(*stamp);
        return Put::Written;
    }

    const std::string mPath;
    std::atomic<int64_t> mKnown{-1};
    std::mutex mMu;
    std::unique_ptr<Library> mNext;
};

}  // namespace libraryfile
}  // namespace android
