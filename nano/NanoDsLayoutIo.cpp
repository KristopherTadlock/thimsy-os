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

#include "NanoDsLayoutIo.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <vector>

#include "NanoRaConfig.h"

namespace android {
namespace nanodsl {

bool readFile(const std::string& path, std::string* out) {
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > (16 << 20)) {
        close(fd);
        return false;
    }
    out->clear();
    char buf[16384];
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0) out->append(buf, (size_t)n);
    close(fd);
    return n == 0;
}

namespace {

int mkdirsLike(const std::string& path) {
    std::vector<std::string> todo;
    std::string p = path;
    struct stat st;
    while (!p.empty() && lstat(p.c_str(), &st) != 0) {
        todo.push_back(p);
        const size_t slash = p.find_last_of('/');
        if (slash == std::string::npos) return EINVAL;
        p = p.substr(0, slash);
    }
    for (auto it = todo.rbegin(); it != todo.rend(); ++it)
        if (const int err = nanora::raMakeDirLike(*it)) return err;
    return 0;
}

}  // namespace

Io fileIo(const std::string& root) {
    Io io;
    io.read = [root](const std::string& path, std::string* out) { return readFile(root + path, out); };
    io.write = [root](const std::string& path, const std::string& text) {
        return nanora::raEditFile(root + path, [&](std::string* t) {
            if (*t == text) return false;
            *t = text;
            return true;
        });
    };
    io.create = [root](const std::string& path, const std::string& text) {
        return nanora::raReplaceFile(root + path, text, [](bool, const std::string&) { return true; });
    };
    io.isDir = [root](const std::string& path) {
        struct stat st;
        return stat((root + path).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    };
    io.mkdirs = [root](const std::string& path) { return mkdirsLike(root + path); };
    return io;
}

}  // namespace nanodsl
}  // namespace android
