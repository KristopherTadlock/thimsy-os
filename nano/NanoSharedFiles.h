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

// Files Nano writes, reads and moves in folders that other programs may write too: the games folder,
// a chosen Boxart Folder, an ES-DE folder. Whoever can write there can leave a link under the name
// Nano is about to use, or in a folder's place, so that Nano's own rights carry the write somewhere
// else (ROOT-ORDERS-8). So here:
//   - a new file is made under a temporary name that is removed first and never opened if it is there
//     (O_EXCL), and takes the real name by a rename, which replaces a link and does not follow it. The
//     name is this call's own, as NanoAtomicFile.h's (".<name>.<pid>-<n>.tmp"), so two homes or two
//     threads that save one file at once do not write into one file;
//   - a folder reached through a link is used, as Move to SD card leaves links on purpose, unless the
//     link leads into Nano's and the system's own places (privateRoots) and the path did not say so.
//     The folder is held open, so what was checked is what is written;
//   - only a regular file is read, and none of Nano's own through somebody's link.
// The private places are Linux's (platform/seams/PrivatePlaces.h); on Android no path is under them and
// only the first rule acts. A file in a folder that is only Nano's goes through NanoAtomicFile.h.
// The Rust is rust/crates/nano-core/src/files.rs; every call gives it the private places as they are then.
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <string_view>
#include <vector>

#include "NanoFfiCall.h"
#include "platform/seams/PrivatePlaces.h"

namespace nanoshared {

namespace nanoffi = android::nanoffi;

inline std::vector<std::string>& privateRoots() {   // tests add their own
    static std::vector<std::string> roots = nanoseam::privateplaces::roots();
    return roots;
}

// What the Rust gets of nanoseam::privateplaces, for this module and for others that read and write shared folders.
struct Places {
    std::vector<std::string> roots = privateRoots();
    std::string ownTree = nanoseam::privateplaces::ownTree();
    std::string sharedInOwnTree = nanoseam::privateplaces::sharedInOwnTree();
};
template <class W>
void wire(W& w, Places& p) { w(p.roots, p.ownTree, p.sharedInOwnTree); }

inline bool isPrivate(const std::string& path) { return nanoffi::call<bool>(nano_ffi_shared_is_private, Places(), path); }

// Whether a path that was asked for may lead to `real`: one that names a private place itself, or
// Nano's own tree (a link into the settings store on Linux) but for internal storage's place in it.
inline bool mayLeadTo(const std::string& asked, const std::string& real) {
    return nanoffi::call<bool>(nano_ffi_shared_may_lead_to, Places(), asked, real);
}

// Where an open descriptor really is; "" when the kernel does not say.
inline std::string realPathOf(int fd) { return nanoffi::call<std::string>(nano_ffi_shared_real_path, fd); }

// The folder, to use its names through (O_PATH). -1 with errno; ELOOP: a link leads out of bounds.
inline int openFolder(const std::string& dir) {
    return nanoffi::opened(nanoffi::call<int>(nano_ffi_shared_open_folder, Places(), dir));
}

// A regular file to read. -1 with errno; ELOOP as above, EINVAL: something else (a FIFO, a folder).
inline int openRead(const std::string& path) {
    return nanoffi::opened(nanoffi::call<int>(nano_ffi_shared_open_read, Places(), path));
}

inline std::string folderOf(const std::string& path) {
    return nanoffi::call<std::string>(nano_ffi_shared_folder_of, path);
}

// A new file under the name itself; what has the name now is removed first. -1 with errno.
inline int createNew(const std::string& path, mode_t mode) {
    return nanoffi::opened(nanoffi::call<int>(nano_ffi_shared_create_new, Places(), path, mode));
}

// Whether what is written in this folder stays out of Nano's own places; false with errno.
inline bool mayWriteIn(const std::string& dir) {
    return nanoffi::done(nanoffi::call<int>(nano_ffi_shared_may_write_in, Places(), dir));
}

// A file that takes the place of `path` once it is whole. Until commit() the old one stays; without
// it nothing is left behind. With a suffix it is made as `path` + suffix, for one whose growing file
// is looked at; else under this call's own name.
class NewFile {
 public:
    explicit NewFile(const std::string& path, mode_t mode = 0600, const std::string& suffix = std::string())
        : file_(nano_ffi_new_file, nano_ffi_new_file_free, nullptr, Places(), path, mode, suffix),
          fd_(nanoffi::opened(file_.call<int>(nano_ffi_new_file_fd))) {}
    ~NewFile() {
        const int err = errno;
        file_ = nanoffi::Object();
        errno = err;
    }
    NewFile(const NewFile&) = delete;
    NewFile& operator=(const NewFile&) = delete;

    bool ok() const { return fd_ >= 0; }
    int fd() const { return fd_; }

    bool write(const void* data, size_t size) {
        return nanoffi::done(file_.call<int>(nano_ffi_new_file_write, std::string_view(static_cast<const char*>(data), size)));
    }
    bool write(const std::string& text) { return write(text.data(), text.size()); }

    // sync: on the disk before it takes the name. syncFolder: and the new name too, once this returns
    // (a power off, or a card pulled out, right after).
    bool commit(bool sync, bool syncFolder = false) {
        if (fd_ < 0) return false;   // with the errno of what went wrong before
        fd_ = -1;
        return nanoffi::done(file_.call<int>(nano_ffi_new_file_commit, sync, syncFolder));
    }

 private:
    nanoffi::Object file_;
    int fd_;
};

// The whole text as `path`. The folder must be there.
inline bool replaceFile(const std::string& path, const std::string& text, mode_t mode, bool sync,
                        bool syncFolder = false) {
    return nanoffi::done(nanoffi::call<int>(nano_ffi_shared_replace, Places(), path, text, mode, sync, syncFolder));
}

inline bool copyFile(const std::string& src, const std::string& dst, mode_t mode = 0600) {
    return nanoffi::done(nanoffi::call<int>(nano_ffi_shared_copy, Places(), src, dst, mode));
}

// A rename on one file system, else a copy; the source stays whole on any failure.
inline bool moveFile(const std::string& src, const std::string& dst) {
    return nanoffi::done(nanoffi::call<int>(nano_ffi_shared_move, Places(), src, dst));
}

}  // namespace nanoshared
