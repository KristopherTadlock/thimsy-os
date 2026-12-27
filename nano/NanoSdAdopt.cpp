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

#include "NanoSdAdopt.h"

#include "NanoJson.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <map>
#include <utility>
#include <vector>

namespace android {
namespace sdadopt {

std::string setAsideName(const std::string& path, time_t when) {
    struct tm lt = {};
    localtime_r(&when, &lt);
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &lt);
    return path + ".damaged-" + stamp;
}

bool setAside(const std::string& path, time_t when, std::string* to) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    const std::string base = setAsideName(path, when);
    for (int n = 1; n <= 99; n++) {
        const std::string name = n == 1 ? base : base + "-" + std::to_string(n);
        struct stat there;
        if (lstat(name.c_str(), &there) == 0) continue;   // taken: rename() would replace it
        if (rename(path.c_str(), name.c_str()) != 0) return false;
        if (to) *to = name;
        return true;
    }
    return false;
}

namespace {

// Whether path is a file holding exactly text (one that cannot be read does not).
bool holds(const std::string& path, const std::string& text) {
    FILE* f = fopen(path.c_str(), "rbe");
    if (!f) return false;
    std::string got;
    char buf[4096];
    size_t n;
    while (got.size() <= text.size() && (n = fread(buf, 1, sizeof(buf), f)) > 0) got.append(buf, n);
    const bool ok = !ferror(f);
    fclose(f);
    return ok && got == text;
}

bool freeOrHolds(const std::string& path, const std::string& text) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return errno == ENOENT;
    return S_ISREG(st.st_mode) && holds(path, text);
}

}  // namespace

std::string keepName(const std::string& path, const std::string& text, time_t when) {
    const std::string bak = path + ".bak";
    if (freeOrHolds(bak, text)) return bak;
    struct tm lt = {};
    localtime_r(&when, &lt);
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &lt);
    const std::string base = bak + "-" + stamp;
    for (int n = 1; n <= 99; n++) {
        const std::string name = n == 1 ? base : base + "-" + std::to_string(n);
        if (freeOrHolds(name, text)) return name;
    }
    return "";
}

bool sameFile(const struct stat& a, const struct stat& b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size
           && a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec;
}

bool setAsideIfSame(const std::string& path, const struct stat& seen, time_t when, std::string* to) {
    struct stat now;
    if (lstat(path.c_str(), &now) != 0 || !sameFile(now, seen)) return false;
    return setAside(path, when, to);
}

bool itemsRoot(const njson::Value& root) {
    if (!root.isObject()) return false;
    const njson::Value* items = root.find("items");
    return !items || items->isArray();
}

bool itemsReadable(const std::string& text) {
    njson::Value root;
    return njson::parse(text, &root) && itemsRoot(root);
}

namespace {

// An index's journal as (scrape number, bytes of its results held): the greater holds more.
std::pair<long long, long long> journalAt(const std::string& run, long long offset) {
    return {strtoll(run.c_str(), nullptr, 10), offset};
}
std::pair<long long, long long> journalAt(const njson::Value* j) {
    if (!j || !j->isObject()) return {-1, -1};
    return journalAt(j->getString("run"), j->getInt("offset"));
}

}  // namespace

bool journalLater(const std::string& run, long long offset, const std::string& thanRun, long long thanOffset) {
    return journalAt(run, offset) > journalAt(thanRun, thanOffset);
}

Merge mergeItems(const std::string& cardText, const std::string& mineText, const char* key, std::string* out,
                 bool* gaveWay, std::string (*keyOf)(const njson::Value&)) {
    if (gaveWay) *gaveWay = false;
    njson::Value cardRoot, mine;
    if (!njson::parse(cardText, &cardRoot) || !itemsRoot(cardRoot)) return Merge::CardDamaged;
    if (!njson::parse(mineText, &mine)) return Merge::MineBad;
    auto keyIs = [&](const njson::Value& it) { return keyOf ? keyOf(it) : it.getString(key); };
    njson::Value items = njson::Value::makeArray();
    std::vector<njson::Value> added;
    std::map<std::string, std::string> have;   // the card's keys, with their entries when gaveWay is asked
    if (const njson::Value* ci = cardRoot.find("items"))
        for (const auto& it : ci->arr) {
            if (it.isObject()) have.emplace(keyIs(it), gaveWay ? njson::serialize(it, false) : std::string());
            items.arr.push_back(it);
        }
    if (const njson::Value* mi = mine.find("items"))
        if (mi->isArray())
            for (const auto& it : mi->arr) {
                if (!it.isObject()) continue;
                const auto card = have.find(keyIs(it));
                if (card == have.end()) added.push_back(it);
                else if (gaveWay && card->second != njson::serialize(it, false)) *gaveWay = true;
            }
    items.arr.insert(keyOf ? items.arr.begin() : items.arr.end(), added.begin(), added.end());
    cardRoot.set("items") = std::move(items);
    if (const njson::Value* j = mine.find("journal"))
        if (journalAt(j) > journalAt(cardRoot.find("journal"))) cardRoot.set("journal") = *j;
    *out = njson::serialize(cardRoot, true);
    return Merge::Merged;
}

Index indexVerdict(bool whole, bool parsed, bool folderThere, bool readError) {
    if (whole && parsed) return Index::Ok;
    if (!folderThere || (!whole && readError)) return Index::Unread;
    return Index::Damaged;
}

namespace {

bool folderThere(const std::string& path) {
    struct stat st;
    return stat(path.substr(0, path.find_last_of('/')).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// size bytes of an open file from its start into *out: whether all were there. *failed: a read failed.
bool readFromStart(int fd, size_t size, std::string* out, bool* failed) {
    out->clear();
    if (lseek(fd, 0, SEEK_SET) != 0) { *failed = true; return false; }
    out->resize(size);
    size_t got = 0;
    while (got < size) {   // a card through /storage (FUSE) may give a file in parts
        const ssize_t n = read(fd, &(*out)[got], size - got);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) *failed = true;
        if (n <= 0) break;
        got += (size_t)n;
    }
    out->resize(got);
    return got == size;
}

}  // namespace

Load loadItems(const std::string& path, size_t maxBytes, time_t when, njson::Value* root, std::string* note) {
    for (int look = 1; look <= 2; look++) {
        *root = njson::Value();
        note->clear();
        const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            // Gone since the first look: set aside by the other process, or with its card.
            if (errno == ENOENT && (look == 1 || folderThere(path))) return Load::None;
            *note = strerror(errno);
            return Load::Unread;
        }
        struct stat st = {};
        if (fstat(fd, &st) != 0 || st.st_size < 0 || (unsigned long long)st.st_size >= maxBytes) {
            close(fd);
            *note = "too big, or it cannot be looked at";
            return Load::Unread;
        }
        std::string text;
        bool failed = false;
        bool whole = readFromStart(fd, (size_t)st.st_size, &text, &failed);
        if (!whole) whole = readFromStart(fd, (size_t)st.st_size, &text, &failed);   // once more
        close(fd);
        if (whole && text.empty()) return Load::None;
        const bool parsed = whole && njson::parse(text, root) && itemsRoot(*root);
        if (parsed) return Load::Read;
        *root = njson::Value();
        if (indexVerdict(whole, parsed, folderThere(path), failed) != Index::Damaged) {
            *note = "a read failed, or its folder is gone";
            return Load::Unread;
        }
        if (setAsideIfSame(path, st, when, note)) return Load::SetAside;
        *note = "damaged, and it cannot be set aside";
        struct stat now;
        if (lstat(path.c_str(), &now) == 0 && sameFile(now, st)) return Load::Unread;
        // Not the file read any more (the other process was first): what is there now is looked at.
    }
    return Load::Unread;
}

Act esdeDecide(const EsdeCard& s) {
    if (s.want == "-") return Act::None;
    if (s.storeMode) return s.want.empty() ? Act::None : Act::Forget;   // done
    if (s.cardId.empty()) return Act::None;                              // waits for the card
    if (s.want.empty())   // set up before build 43: a card of Nano's store, with emulator files kept on it,
        // used as it is (nothing moved or asked: what is on internal storage stays there), unless a move from
        // this device was cut short there
        return s.emuSd && s.slotCard && s.cardHasNanoSystems && !(s.cardCut && s.internalHasFiles) ? Act::UseAsIs : Act::None;
    if (s.cardId != s.want) return Act::None;   // another card: the one chosen is waited for
    if (!s.internalHasFiles) return s.cardHasEsde ? Act::UseAsIs : Act::None;
    return s.triedThisMount ? Act::None : Act::Move;
}

Act afterSetupMove(bool storeMode, bool cardHasEsde, bool cardCut) {
    return !storeMode && cardHasEsde && !cardCut ? Act::UseAsIs : Act::None;
}

Act afterHomeMove(bool cancelled, bool cardIn, bool cardHasEsde, bool cardCut) {
    if (cancelled) return Act::Forget;
    return cardIn && cardHasEsde && !cardCut ? Act::UseAsIs : Act::None;
}

}  // namespace sdadopt
}  // namespace android
