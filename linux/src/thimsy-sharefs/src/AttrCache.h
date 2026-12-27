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

// What the client knows of the server for a short while (ttlMs, 10 s by default): each path's
// attributes and each folder's listing. A folder's fresh listing also answers "no such file" for a
// name it lacks, so looking up a file costs at most one listing of its folder, and a library scan
// that lists a folder and then reads every entry's attributes asks the server once. A change made
// through the mount forgets what it touched. At most maxEntries attributes (32768 are about 12 MB):
// when more would come the expired ones go, and if that is not enough, all the others. What comes in
// always stays, so a folder with more entries than that is kept whole too: thrown away at once, it
// would be listed again for every file a library scan looks at.
// Pure: the time is passed in, in milliseconds.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <map>
#include <string>
#include <vector>

#include "ShareTypes.h"

namespace thimsysharefs {

class AttrCache {
 public:
    explicit AttrCache(int64_t ttlMs = 10000, size_t maxEntries = 32768);

    enum class Lookup { Found, Missing, Unknown };
    // Found: *out filled. Missing: the folder's fresh listing has no such name. Unknown: ask.
    Lookup lookup(const std::string& path, int64_t now, Entry* out) const;
    // A folder's listing; also each entry's attributes.
    void putListing(const std::string& dir, const std::vector<Entry>& entries, int64_t now);
    bool listing(const std::string& dir, int64_t now, std::vector<Entry>* out) const;
    void put(const std::string& path, const Entry& e, int64_t now);
    // Forgets path, everything under it, and its folder's listing (a change there).
    void forget(const std::string& path);
    void clear();
    size_t size() const { return attrs_.size(); }

 private:
    struct Timed {
        Entry entry;
        int64_t expires;
    };
    struct TimedList {
        std::vector<Entry> entries;
        int64_t expires;
    };
    // Before adding entries come in.
    void makeRoom(size_t adding, int64_t now);

    int64_t ttl_;
    size_t max_;
    std::map<std::string, Timed> attrs_;
    std::map<std::string, TimedList> lists_;
};

}  // namespace thimsysharefs
