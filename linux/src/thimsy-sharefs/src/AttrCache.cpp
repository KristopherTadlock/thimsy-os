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

#include "AttrCache.h"

#include <iterator>

#include "Url.h"

namespace thimsysharefs {

namespace {

// Whether key is path itself or below it.
bool within(const std::string& key, const std::string& path) {
    if (key == path) return true;
    if (path == "/") return true;
    return key.size() > path.size() && key.compare(0, path.size(), path) == 0 && key[path.size()] == '/';
}

}  // namespace

AttrCache::AttrCache(int64_t ttlMs, size_t maxEntries) : ttl_(ttlMs), max_(maxEntries) {}

AttrCache::Lookup AttrCache::lookup(const std::string& path, int64_t now, Entry* out) const {
    auto it = attrs_.find(path);
    if (it != attrs_.end() && it->second.expires > now) {
        *out = it->second.entry;
        return Lookup::Found;
    }
    if (path == "/") return Lookup::Unknown;
    auto list = lists_.find(parentPath(path));
    if (list != lists_.end() && list->second.expires > now) {
        const std::string name = baseName(path);
        for (const Entry& e : list->second.entries) {
            if (e.name == name) {
                *out = e;
                return Lookup::Found;
            }
        }
        return Lookup::Missing;
    }
    return Lookup::Unknown;
}

void AttrCache::putListing(const std::string& dir, const std::vector<Entry>& entries, int64_t now) {
    makeRoom(entries.size(), now);
    lists_[dir] = TimedList{entries, now + ttl_};
    for (const Entry& e : entries) attrs_[childPath(dir, e.name)] = Timed{e, now + ttl_};
}

bool AttrCache::listing(const std::string& dir, int64_t now, std::vector<Entry>* out) const {
    auto it = lists_.find(dir);
    if (it == lists_.end() || it->second.expires <= now) return false;
    *out = it->second.entries;
    return true;
}

void AttrCache::put(const std::string& path, const Entry& e, int64_t now) {
    makeRoom(1, now);
    attrs_[path] = Timed{e, now + ttl_};
}

void AttrCache::forget(const std::string& path) {
    // "/a" and "/a/..." but not "/ab": the map is sorted, so they follow "/a" until one does not
    // match; "/a b" sorts between "/a" and "/a/" and is passed over by within().
    if (path == "/") {
        clear();
        return;
    }
    for (auto it = attrs_.lower_bound(path); it != attrs_.end();) {
        if (it->first.compare(0, path.size(), path) != 0) break;
        it = within(it->first, path) ? attrs_.erase(it) : std::next(it);
    }
    for (auto it = lists_.lower_bound(path); it != lists_.end();) {
        if (it->first.compare(0, path.size(), path) != 0) break;
        it = within(it->first, path) ? lists_.erase(it) : std::next(it);
    }
    lists_.erase(parentPath(path));
}

void AttrCache::clear() {
    attrs_.clear();
    lists_.clear();
}

void AttrCache::makeRoom(size_t adding, int64_t now) {
    if (attrs_.size() + adding <= max_) return;
    for (auto it = attrs_.begin(); it != attrs_.end();) it = it->second.expires <= now ? attrs_.erase(it) : std::next(it);
    for (auto it = lists_.begin(); it != lists_.end();) it = it->second.expires <= now ? lists_.erase(it) : std::next(it);
    if (attrs_.size() + adding > max_) clear();
}

}  // namespace thimsysharefs
