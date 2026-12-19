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

// The files and keys of the shared launch policy (shade/ShadeCompile.h's ShadeIo) on Linux, without
// the spawn: Linux's seam file (ShaderCompile.cpp, which adds the session's spawn) and the host's
// fake (platform/host/ShaderCompile.cpp, which has no compiler) both use it. Header-only.
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

#include <cutils/properties.h>

#include "shade/ShadeCompile.h"

namespace nanolinux {
namespace shadercompile {

// No file the policy reads is this long (a status file and .shader_error are at most 4 KB, a deps
// file a line per include).
constexpr size_t kReadMax = 4u << 20;

class FileShadeIo : public thimsy::shade::ShadeIo {
 public:
    bool readFile(const std::string& path, std::string* out) override {
        const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return false;
        out->clear();
        char buf[8192];
        ssize_t n;
        while ((n = read(fd, buf, sizeof buf)) > 0) {
            out->append(buf, static_cast<size_t>(n));
            if (out->size() > kReadMax) break;
        }
        close(fd);
        return n == 0;
    }

    bool statFile(const std::string& path, thimsy::shade::FileStat* out) override {
        struct stat st;
        if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
        out->size = static_cast<long long>(st.st_size);
        out->mtimeNs = static_cast<long long>(st.st_mtim.tv_sec) * 1000000000LL + st.st_mtim.tv_nsec;
        out->ctimeNs = static_cast<long long>(st.st_ctim.tv_sec) * 1000000000LL + st.st_ctim.tv_nsec;
        return true;
    }

    // A temporary name beside it, then rename: a reader never sees half a file.
    bool writeFile(const std::string& path, const std::string& data) override {
        const std::string tmp = path + ".tmp." + std::to_string(static_cast<long>(getpid()));
        const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0664);
        if (fd < 0) return false;
        size_t done = 0;
        while (done < data.size()) {
            const ssize_t n = write(fd, data.data() + done, data.size() - done);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            done += static_cast<size_t>(n);
        }
        const bool ok = done == data.size() && close(fd) == 0;
        if (!ok || rename(tmp.c_str(), path.c_str()) != 0) {
            if (done != data.size()) close(fd);
            unlink(tmp.c_str());
            return false;
        }
        return true;
    }

    bool exists(const std::string& path) override {
        struct stat st;
        return lstat(path.c_str(), &st) == 0;
    }

    void removeFile(const std::string& path) override { unlink(path.c_str()); }

    void makeDir(const std::string& path) override { mkdir(path.c_str(), 0775); }

    std::string canonical(const std::string& path) override {
        if (path.empty()) return std::string();
        char buf[PATH_MAX];
        return realpath(path.c_str(), buf) ? std::string(buf) : std::string();
    }

    std::string getProperty(const char* key) override {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(key, v, "");
        return v;
    }

    void setProperty(const char* key, const std::string& value) override { property_set(key, value.c_str()); }

    // No compiler here: the launcher treats it as Ended::NotStarted.
    bool spawn(const thimsy::shade::CompileJob& job) override {
        (void)job;
        return false;
    }
};

}  // namespace shadercompile
}  // namespace nanolinux
