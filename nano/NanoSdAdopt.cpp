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

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <unistd.h>

#include <set>
#include <utility>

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

bool itemsReadable(const std::string& text) {
    njson::Value root;
    return njson::parse(text, &root) && root.isObject();
}

Merge mergeItems(const std::string& cardText, const std::string& mineText, const char* key, std::string* out) {
    njson::Value cardRoot, mine;
    if (!njson::parse(cardText, &cardRoot) || !cardRoot.isObject()) return Merge::CardDamaged;
    if (!njson::parse(mineText, &mine)) return Merge::MineBad;
    njson::Value items = njson::Value::makeArray();
    std::set<std::string> have;
    if (const njson::Value* ci = cardRoot.find("items"))
        if (ci->isArray())
            for (const auto& it : ci->arr) {
                if (it.isObject()) have.insert(it.getString(key));
                items.arr.push_back(it);
            }
    if (const njson::Value* mi = mine.find("items"))
        if (mi->isArray())
            for (const auto& it : mi->arr)
                if (it.isObject() && !have.count(it.getString(key))) items.arr.push_back(it);
    cardRoot.set("items") = std::move(items);
    *out = njson::serialize(cardRoot, true);
    return Merge::Merged;
}

Index indexVerdict(bool whole, bool parsed, bool folderThere, bool readError) {
    if (whole && parsed) return Index::Ok;
    if (!folderThere || (!whole && readError)) return Index::Unread;
    return Index::Damaged;
}

std::string keptArt(const std::vector<std::string>& mediaDirs, const std::string& stem,
                    bool (*isIcon)(const std::string&)) {
    for (const auto& dir : mediaDirs)
        for (const char* type : {".png", ".jpg", ".jpeg", ".webp"}) {
            const std::string path = dir + stem + type;
            if (access(path.c_str(), F_OK) != 0) continue;
            if (isIcon(path)) continue;
            return stem + type;
        }
    return std::string();
}

int dropIcons(const std::vector<std::string>& mediaDirs, bool (*isIcon)(const std::string&)) {
    int deleted = 0;
    for (const auto& media : mediaDirs)
        for (const char* folder : {"/androidgames/covers/", "/androidgames/miximages/"}) {
            const std::string dir = media + folder;
            std::vector<std::string> icons;
            if (DIR* d = opendir(dir.c_str())) {
                while (dirent* e = readdir(d))
                    if (e->d_name[0] != '.' && isIcon(dir + e->d_name)) icons.push_back(dir + e->d_name);
                closedir(d);
            }
            for (const auto& icon : icons)
                if (unlink(icon.c_str()) == 0) deleted++;
        }
    return deleted;
}

Act esdeDecide(const EsdeCard& s) {
    if (s.want == "-") return Act::None;
    if (s.storeMode) return s.want.empty() ? Act::None : Act::Forget;   // done
    if (s.cardId.empty()) return Act::None;                              // waits for the card
    if (s.want.empty())   // set up before build 43: a card of Nano's store, with emulator files kept on it,
        // used as it is (nothing moved or asked: what is on internal storage stays there)
        return s.emuSd && s.slotCard && s.cardHasNanoSystems ? Act::UseAsIs : Act::None;
    if (s.cardId != s.want) return Act::None;   // another card: the one chosen is waited for
    if (!s.internalHasFiles) return s.cardHasEsde ? Act::UseAsIs : Act::None;
    return s.triedThisMount ? Act::None : Act::Move;
}

Act afterSetupMove(bool storeMode, bool cardHasEsde) {
    return !storeMode && cardHasEsde ? Act::UseAsIs : Act::None;
}

Act afterHomeMove(bool cancelled, bool cardIn, bool cardHasEsde) {
    if (cancelled) return Act::Forget;
    return cardIn && cardHasEsde ? Act::UseAsIs : Act::None;
}

}  // namespace sdadopt
}  // namespace android
