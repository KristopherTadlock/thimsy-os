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

// Reads the player's .m3u playlists and writes changes into them. Never on the render thread: the file may
// be on a slow card or on a network share. The code is Rust: rust/crates/nano-core/src/m3u_file.rs.
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "NanoM3u.h"
#include "NanoSharedFiles.h"

namespace android {
namespace nanom3u {

// The whole file, of at most 8 MB, with what it was (*st) and where it really is (*real). 0 or the errno.
inline int readFile(const std::string& path, std::string* text, struct stat* st, std::string* real) {
    int err = 0;
    std::tie(err, *text, *real) = nanoffi::call<std::tuple<int, std::string, std::string>>(
            nano_ffi_m3u_read_file, nanoshared::Places(), path);
    if (err == 0) (void)!stat(path.c_str(), st);
    return err;
}

// The mode of a file whose owner or group could not be kept: who had the old one as its owner or through
// its group reads and writes the new one through its group, or else as anybody.
inline mode_t modeWithout(mode_t was, bool ownerKept, bool groupKept) {
    return nanoffi::call<mode_t>(nano_ffi_m3u_mode_without, was, ownerKept, groupKept);
}

// Whether something is mounted at dir: an empty folder for a card that is out is on the device itself.
inline bool isMounted(const std::string& dir) { return nanoffi::call<bool>(nano_ffi_m3u_is_mounted, dir); }

// Makes the changes in the file as it is now, not as the last scan saw it. The old file stays until the
// new one is whole and on the disk; the new one has its owner and mode, and a link to a playlist stays a
// link. 0, also when there was nothing to change, or the errno, with the file as it was. *left: the
// changes the file cannot hold, which do not keep the others out of it. beforeCheck is for the tests:
// what another program does while the new file goes to the disk. A file that is not there is made only for a
// playlist made in Nano (Edit::Kind::Make), never one that was deleted; mounted is for the tests too.
inline int writeEdits(const std::string& path, const std::vector<Edit>& edits, std::vector<Edit>* left,
                      const std::function<void()>& beforeCheck = nullptr,
                      const std::function<bool(const std::string&)>& mounted = isMounted) {
    const nanoffi::Host host([&](uint32_t which, nanoffi::In& in, nanoffi::Out& out) {
        if (which == 1) out(mounted(in.take<std::string>()));
        else if (beforeCheck) beforeCheck();
    });
    auto [err, notHeld] = nanoffi::call<std::pair<int, std::optional<std::vector<Edit>>>>(
            nano_ffi_m3u_write_edits, host, nanoshared::Places(), storageNames(), path, edits);
    if (notHeld) *left = std::move(*notHeld);
    return err;
}

// Deletes the playlist's file for good, never a folder. 0 when it is gone, or the errno.
inline int removeFile(const std::string& path) { return nanoffi::call<int>(nano_ffi_m3u_remove_file, path); }

}  // namespace nanom3u
}  // namespace android
