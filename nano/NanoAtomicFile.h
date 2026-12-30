/*
 * Copyright (C) 2026 GammaOS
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

// Replacing a whole file safely, for every file Nano owns, on both builds: a temporary file in the same
// folder, synced, then renamed over the target, so a reader (the other Nano process too) and a power cut
// see the old file or the new one, never a part. The Rust is rust/crates/nano-core/src/files.rs.
//
// The temporary file is this call's own (".<name>.<pid>-<n>.tmp", made new and never through a link), so
// the home and the overlay, or two threads, that save the same file at once do not write into one file.
// A leading dot and ".tmp" are what the folder scans and the emulator sync skip.
//
// Not for an emulator's own settings (NanoProvisionFile.h, NanoRaConfig.h: their owner, links and
// changes made meanwhile matter there). Linux's own programs use libthimsy's atomic_file.h.
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <string>
#include <tuple>
#include <utility>

#include "NanoFfiCall.h"

namespace android {
namespace atomicfile {

enum class Sync {
    None,     // a file that can be made again, or is on a tmpfs
    File,     // after a power cut the target is whole: the old text or the new
    Folder,   // and the new text is there once this returns (a power off right after)
};

// A call's own temporary file beside path, new and open for writing (its name in *tmp); -1 with errno.
inline int openTemp(const std::string& path, std::string* tmp) {
    int fd;
    std::tie(fd, *tmp) = nanoffi::call<std::pair<int, std::string>>(nano_ffi_atomic_open_temp, path);
    return nanoffi::opened(fd);
}

// Puts text in path with this mode (whatever the umask). false on any failure, with errno set: the
// target is then as it was and nothing is left behind. Sync::File and Folder wait for the disk.
inline bool writeFile(const std::string& path, const std::string& text, mode_t mode = 0644,
                      Sync sync = Sync::File) {
    return nanoffi::done(nanoffi::call<int>(nano_ffi_atomic_write, path, text, mode, sync));
}

// Copies the regular file src over dst the same way, synced. false on any failure, with errno set (EINVAL:
// src is no regular file); dst is then as it was.
inline bool copyFile(const std::string& src, const std::string& dst, mode_t mode = 0644) {
    return nanoffi::done(nanoffi::call<int>(nano_ffi_atomic_copy, src, dst, mode));
}

}  // namespace atomicfile
}  // namespace android
