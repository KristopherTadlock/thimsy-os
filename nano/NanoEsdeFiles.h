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

// Reading the ES-DE folder's files. Anything can write to the card they are on, and Nano reads them as
// root: only a regular file of a sensible size is read, and a game's path stays below its ROM folder.
// Header only, plain POSIX, host-tested (test/unit/NanoEsdeFiles_test.cpp).
#pragma once

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <string>
#include <unordered_map>
#include <unordered_set>

namespace android {
namespace esdefiles {

constexpr long long kMaxBytes = 64LL << 20;

// Whether a file of the ES-DE folder is one Nano reads (its stat).
inline bool readable(const struct stat& st) {
    return S_ISREG(st.st_mode) && st.st_size >= 0 && (long long)st.st_size < kMaxBytes;
}

// The whole file in *out. false: not there, not such a file, or not read to its end.
inline bool readFile(const std::string& path, std::string* out) {
    const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);   // a FIFO answers at once
    if (fd < 0) return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && readable(st);
    if (ok) {
        out->resize((size_t)st.st_size);
        size_t got = 0;
        while (got < out->size()) {   // FUSE and network-backed storage return short reads
            const ssize_t n = read(fd, &(*out)[got], out->size() - got);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            got += (size_t)n;
        }
        ok = got == out->size();
    }
    close(fd);
    return ok;
}

// Whether a folder holds anything. One that is there and cannot be listed counts as holding something.
inline bool folderHolds(const std::string& path) {
    DIR* d = opendir(path.c_str());
    if (!d) return errno != ENOENT && errno != ENOTDIR;
    bool any = false;
    while (const struct dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n != "." && n != "..") { any = true; break; }
    }
    closedir(d);
    return any;
}

// The names in the media folders that a search over many games goes through. Each folder is read once, when
// it is first asked for, so a game costs a look in memory and not one on the card per file type. Upper and
// lower case are the same (ASCII), as on a card: what is found here is still to be looked for by its path.
class FolderNames {
public:
    // Whether dir holds a file of this name with an extension. The name can have folders ("Game/EBOOT").
    bool has(const std::string& dir, const std::string& name) {
        const size_t sl = name.find('/');
        if (sl == std::string::npos) return at(dir).count(fold(name)) != 0;
        // A folder below is opened only when it is there: a system can have one for each game.
        const std::string sub = name.substr(0, sl);
        return at(dir).count(fold(sub) + "/") != 0 && has(dir + "/" + sub, name.substr(sl + 1));
    }

private:
    static std::string fold(std::string s) {
        for (char& c : s)
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        return s;
    }
    // A folder's files without their extension, and its folders with a '/' after them.
    const std::unordered_set<std::string>& at(const std::string& dir) {
        const auto [it, fresh] = mRead.try_emplace(dir);
        std::unordered_set<std::string>& names = it->second;
        DIR* d = fresh ? opendir(dir.c_str()) : nullptr;
        if (!d) return names;
        while (const struct dirent* e = readdir(d)) {
            const std::string n = fold(e->d_name);
            const size_t dot = n.find_last_of('.');
            if (e->d_type != DT_REG) names.insert(n + "/");   // or a file system that does not tell
            if (e->d_type != DT_DIR && dot != std::string::npos) names.insert(n.substr(0, dot));
        }
        closedir(d);
        return names;
    }

    std::unordered_map<std::string, std::unordered_set<std::string>> mRead;
};

// A game's path as a gamelist or collection gives it (below its ROM folder): it names something, and no
// folder of it is "..".
inline bool gameRelOk(const std::string& rel) {
    bool named = false;
    for (size_t a = 0; a <= rel.size();) {
        size_t b = rel.find('/', a);
        if (b == std::string::npos) b = rel.size();
        if (b - a == 2 && rel.compare(a, 2, "..") == 0) return false;
        named = named || (b > a && !(b - a == 1 && rel[a] == '.'));
        a = b + 1;
    }
    return named;
}

}  // namespace esdefiles
}  // namespace android
