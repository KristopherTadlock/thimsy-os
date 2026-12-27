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

// A server the mount talks to: WebDAV (DavBackend.cpp) or FTP (FtpBackend.cpp), both on libcurl.
// Paths are the mount's ("/" is the share's folder). Every call returns 0 (or a byte count) or a
// negative errno; none keeps state the file system layer (FsCore.h) relies on, which caches.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <memory>
#include <string>
#include <vector>

#include "Options.h"
#include "ShareTypes.h"

namespace thimsysharefs {

// A file's whole new content.
struct Upload {
    int fd = -1;             // read from its start
    uint64_t size = 0;
    bool keepOld = false;    // a file is there, and stays as it is until the new content is on the server
                             // whole (StoreBeside.h). Not for a link: its target is written.
    uint64_t content = 0;    // the same number for the same content sent again; 0: not known
};

class Backend {
 public:
    virtual ~Backend() = default;

    // Reaches the share's folder and signs in. None when it is there and is a folder; *detail says
    // more for the log (never the password).
    virtual Error probe(std::string* detail) = 0;
    // One path's attributes (the share's folder included).
    virtual int stat(const std::string& path, Entry* out) = 0;
    // A folder's entries. A link on an FTP server is what it points to (Entry::link stays set); one
    // that points to nothing, leads round in a circle or is refused is not there, here and in stat.
    // Never fewer than the server has without an error: rmdir believes an empty one.
    virtual int list(const std::string& dir, std::vector<Entry>* out) = 0;
    // Up to len bytes from offset off into *out (fewer at the end of the file; none past it).
    virtual int read(const std::string& path, uint64_t off, size_t len, std::string* out) = 0;
    // Replaces (or makes) the file.
    virtual int upload(const std::string& path, const Upload& u) = 0;
    virtual int makeDir(const std::string& path) = 0;
    virtual int removeFile(const std::string& path) = 0;
    // An empty folder only: the caller checks (a WebDAV DELETE would take everything in it).
    virtual int removeDir(const std::string& path) = 0;
    // dir: from is a folder. replace: a file at to is replaced (else -EEXIST when one is there).
    virtual int rename(const std::string& from, const std::string& to, bool dir, bool replace) = 0;
    // The share's size and free space; -ENOSYS when the server does not say.
    virtual int space(uint64_t* total, uint64_t* available) = 0;
};

std::unique_ptr<Backend> makeDavBackend(const Options& o);
std::unique_ptr<Backend> makeFtpBackend(const Options& o);

}  // namespace thimsysharefs
