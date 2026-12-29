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

// The folders a system's games can be in are looked for by many names on every drive (buildScanCandidates),
// each in any mix of capitals. One look read the same few folders hundreds of times for the systems of one
// home. RomFolders reads each folder once and answers from that; the answers are the ones the folders
// themselves give. For one look at a time, on one thread: what it holds is as old as its first question.
// No Android or NanoMenu dependencies, so host tests can use it.
#pragma once

#include <dirent.h>
#include <errno.h>
#include <strings.h>
#include <sys/stat.h>

#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace android {

class RomFolders {
public:
    struct Entry {
        std::string name;
        bool isDir;   // known to be a folder; false: a file, a link, or a drive that does not say
    };

    // What dir holds, in the drive's order ("." and ".." too); none when it cannot be read.
    const std::vector<Entry>& entries(const std::string& dir) { return listing(dir).entries; }

    // The first name in parent that is target in any capitals, with its path; "" for none.
    std::string find(const std::string& parent, const std::string& target) {
        for (const Entry& e : entries(parent))
            if (strcasecmp(e.name.c_str(), target.c_str()) == 0) return parent + "/" + e.name;
        return "";
    }

    // Whether path is a folder, as stat() says. The drive is only asked where its listing leaves a doubt: a
    // name in other capitals (one folder to exFAT, two to ext4), a link, a name FAT may know by another
    // (letters outside ASCII, a dot or a space at the end, a "~"), a parent that can be entered but not listed.
    bool isDir(const std::string& path) {
        const size_t slash = path.rfind('/');
        const std::string name = slash == std::string::npos ? std::string() : path.substr(slash + 1);
        if (slash == 0 || name.empty()) return ask(path);
        for (unsigned char c : name) if (c >= 0x80 || c == '~') return ask(path);
        if (name.back() == '.' || name.back() == ' ') return ask(path);
        const Listing& in = listing(path.substr(0, slash));
        if (!in.read) return in.gone ? false : ask(path);
        bool other = false;
        for (const Entry& e : in.entries) {
            if (e.name == name) return e.isDir || ask(path);
            other = other || strcasecmp(e.name.c_str(), name.c_str()) == 0;
        }
        return other && ask(path);
    }

    // The mounted network shares' names, read once too.
    const std::vector<std::string>& shares(const std::function<std::vector<std::string>()>& read) {
        if (!sharesRead_) {
            shares_ = read();
            sharesRead_ = true;
        }
        return shares_;
    }

    int foldersRead() const { return (int)listings_.size(); }

private:
    struct Listing {
        bool read = false, gone = false;   // gone: there is no such folder
        std::vector<Entry> entries;
    };

    static bool ask(const std::string& path) {
        struct stat st;
        return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    }

    const Listing& listing(const std::string& dir) {
        auto it = listings_.find(dir);
        if (it != listings_.end()) return it->second;
        Listing& l = listings_[dir];
        if (DIR* d = opendir(dir.c_str())) {
            while (true) {
                errno = 0;
                struct dirent* e = readdir(d);
                if (!e) break;
                l.entries.push_back({e->d_name, e->d_type == DT_DIR});
            }
            l.read = errno == 0;   // a card pulled halfway: what came is used, the rest is asked for
            closedir(d);
        } else {
            l.gone = errno == ENOENT || errno == ENOTDIR;
        }
        return l;
    }

    std::unordered_map<std::string, Listing> listings_;
    std::vector<std::string> shares_;
    bool sharesRead_ = false;
};

}  // namespace android
