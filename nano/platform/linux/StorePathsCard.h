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

// A card's aliases and the paths its files hold (platform/seams/StorePaths.h, gap G2; CU-ESDE-STORE),
// shared by Linux's StorePaths.cpp and the host's. Header-only for the same reason as FileOpsPosix.h:
// sources.txt's [linux] and [host] sections list only their own folder's files.
//
// The rules (LIBRARY-FORMAT.md 2.2, 2.3, 4.16):
//   - A card's aliases are emulator_config/card.json's "aliases" ids (version 1; unknown fields are
//     ignored, never refused). Without a readable version-1 card.json, they are the Cube ids found in
//     the card's own files: the ES-DE folder's settings/es_settings.xml, collections/*.cfg and
//     nano/*.json, and the text configs in emulator_config up to three folders down, skipping every
//     app/ folder (D20(b)). The card's own id is never an alias.
//   - A path is moved onto a card only when its id is not mounted here and is one of the aliases of
//     the card the file holding it is on. A mounted id means itself; an unknown one is a missing
//     volume (2.3), so nothing is made under it.
//   - The aliases are read once per card and kept. Each lookup stats the card's root, card.json and
//     es_settings.xml. The whole card is read again only when its mount or card.json changed (a card
//     put back in is another mount: it may have been in a Cube meanwhile). When only es_settings.xml
//     changed (Nano itself rewrites it: a collection saved, a scraper key, the ROMDirectory), only
//     that file is scanned and its new ids are added; the ids kept stay, as the files they came from
//     are still on the card. Nothing here runs per frame.
#pragma once

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <cutils/properties.h>
#include <thimsy/json.h>

#include "NanoPlatform.h"
#include "platform/seams/StorePaths.h"

namespace nanolinux {
namespace storecard {

// Where a card keeps card.json, below its root (OA-19, LIBRARY-FORMAT 4.16).
inline const char* cardJsonRel() { return "/emulator_config/card.json"; }

// A file read whole, when it is a regular file of at most `cap` bytes. false otherwise.
inline bool readSmallFile(const std::string& path, size_t cap, std::string* out) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || (size_t)st.st_size > cap) {
        ::close(fd);
        return false;
    }
    out->clear();
    char buf[16384];
    bool ok = true;
    for (;;) {
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { ok = false; break; }
        if (n == 0) break;
        out->append(buf, (size_t)n);
        if (out->size() > cap) { ok = false; break; }
    }
    ::close(fd);
    return ok;
}

// card.json's alias ids, in file order, each once. false (and *ids empty) when the text is not a
// version-1 object with an "aliases" array; entries that are not objects with a volume-shaped "id"
// are skipped.
inline bool aliasesFromCardJson(const std::string& text, std::vector<std::string>* ids) {
    ids->clear();
    thimsy::json::Value root;
    if (!thimsy::json::parse(text, &root, nullptr) || !root.isObject()) return false;
    if (!root["version"].isInt() || root["version"].asInt() != 1) return false;
    const thimsy::json::Value* aliases = root.find("aliases");
    if (!aliases || !aliases->isArray()) return false;
    for (const thimsy::json::Value& a : aliases->elements()) {
        if (!a.isObject() || !a["id"].isString()) continue;
        const std::string& id = a["id"].asString();
        if (!nanoseam::storepaths::volumeIdShape(id)) continue;
        bool have = false;
        for (const std::string& o : *ids) have = have || nanoseam::storepaths::sameVolumeId(o, id);
        if (!have) ids->push_back(id);
    }
    return true;
}

// The text configs the scan reads in emulator_config (by extension, lower case).
inline bool textConfigName(const std::string& name) {
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = name.substr(dot);
    for (char& c : ext) c = (char)tolower((unsigned char)c);
    for (const char* e : {".cfg", ".ini", ".json", ".xml", ".txt", ".conf", ".opt"})
        if (ext == e) return true;
    return false;
}

// Bounds on one scan: a card is read once per mount, but a huge emulator_config must not stall Nano.
constexpr size_t kScanFileCap = 64u * 1024 * 1024;   // index.json on a big library
constexpr int kScanFileLimit = 4096;

inline void scanFile(const std::string& path, std::vector<std::string>* ids, int* budget) {
    if (*budget <= 0) return;
    --*budget;
    std::string text;
    if (readSmallFile(path, kScanFileCap, &text)) nanoseam::storepaths::androidIndexIdsIn(text, ids);
}

// The files in `dir` whose names `want` takes; with depth > 0 also those in its folders (not app/),
// that many folders down.
template <typename Want>
inline void scanDir(const std::string& dir, int depth, const Want& want, std::vector<std::string>* ids, int* budget) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    std::vector<std::string> files, dirs;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        const std::string p = dir + "/" + n;
        struct stat st;
        if (lstat(p.c_str(), &st) != 0) continue;   // links are not followed: they may leave the card
        if (S_ISDIR(st.st_mode)) {
            if (depth > 0 && n != "app") dirs.push_back(p);
        } else if (S_ISREG(st.st_mode) && want(n)) {
            files.push_back(p);
        }
    }
    closedir(d);
    for (const std::string& f : files) scanFile(f, ids, budget);
    for (const std::string& sub : dirs) scanDir(sub, depth - 1, want, ids, budget);
}

// The Cube ids in the card's own files (D20(b)): `esdeDir`'s settings, collections and nano/*.json,
// and `cardRoot`/emulator_config's text configs.
inline std::vector<std::string> scanCardPrefixes(const std::string& cardRoot, const std::string& esdeDir) {
    std::vector<std::string> ids;
    int budget = kScanFileLimit;
    scanFile(esdeDir + "/settings/es_settings.xml", &ids, &budget);
    scanDir(esdeDir + "/collections", 0,
            [](const std::string& n) { return n.size() > 4 && n.compare(n.size() - 4, 4, ".cfg") == 0; }, &ids, &budget);
    scanDir(esdeDir + "/nano", 0,
            [](const std::string& n) { return n.size() > 5 && n.compare(n.size() - 5, 5, ".json") == 0; }, &ids, &budget);
    scanDir(cardRoot + "/emulator_config", 3, &textConfigName, &ids, &budget);
    return ids;
}

// The ids of `ids` that are not `cardId` (the card's own id is never an alias).
inline std::vector<std::string> withoutOwnId(const std::vector<std::string>& ids, const std::string& cardId) {
    std::vector<std::string> out;
    for (const std::string& id : ids)
        if (!nanoseam::storepaths::sameVolumeId(id, cardId)) out.push_back(id);
    return out;
}

// The card's aliases (the rules above), without its own id `cardId`. *fromCardJson (when given) says
// whether they came from card.json rather than the scan.
inline std::vector<std::string> readCardAliases(const std::string& cardRoot, const std::string& cardId,
                                                const std::string& esdeDir, bool* fromCardJson = nullptr) {
    std::vector<std::string> ids;
    std::string text;
    const bool json = readSmallFile(cardRoot + cardJsonRel(), 1024 * 1024, &text) && aliasesFromCardJson(text, &ids);
    if (!json) ids = scanCardPrefixes(cardRoot, esdeDir);
    if (fromCardJson) *fromCardJson = json;
    return withoutOwnId(ids, cardId);
}

// The Cube ids in `esdeDir`'s es_settings.xml alone, without `cardId`: what the scan adds when only
// that file changed.
inline std::vector<std::string> scanSettingsFile(const std::string& esdeDir, const std::string& cardId) {
    std::vector<std::string> ids;
    int budget = 1;
    scanFile(esdeDir + "/settings/es_settings.xml", &ids, &budget);
    return withoutOwnId(ids, cardId);
}

// `more` added to `ids`, each id once.
inline void mergeIds(std::vector<std::string>* ids, const std::vector<std::string>& more) {
    for (const std::string& id : more) {
        bool have = false;
        for (const std::string& o : *ids) have = have || nanoseam::storepaths::sameVolumeId(o, id);
        if (!have) ids->push_back(id);
    }
}

// A file's modification time and size in one number (wrapping); 0 when it is not there.
inline unsigned long long fileStamp(const std::string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0) return 0;
    return ((unsigned long long)st.st_mtim.tv_sec * 1000000000ULL + (unsigned long long)st.st_mtim.tv_nsec) * 31ULL
           + (unsigned long long)st.st_size + 1ULL;
}

// The aliases of each card asked about. The card is read again when its mount or card.json changed.
// Its mount is its device number and `mounts`, how often the card has come in (Linux's timesMounted):
// a card put back mostly gets the same number, and one pulled while it was read left a part of its ids.
// When only es_settings.xml changed, that file alone is scanned and its new ids added (nothing when
// the aliases came from card.json, which wins over the scan). Any thread.
class AliasCache {
 public:
    std::vector<std::string> get(const std::string& cardRoot, const std::string& cardId, const std::string& esdeDir,
                                 unsigned mounts = 0) {
        struct stat st;
        const long long dev = stat(cardRoot.c_str(), &st) == 0 ? (long long)st.st_dev : -1;
        const unsigned long long cardStamp = fileStamp(cardRoot + cardJsonRel());
        const unsigned long long settingsStamp = fileStamp(esdeDir + "/settings/es_settings.xml");
        const std::string key = cardRoot + "\n" + esdeDir;
        bool scanSettings = false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            auto it = byCard_.find(key);
            if (it != byCard_.end() && it->second.isOf(dev, mounts, cardStamp)) {
                Entry& e = it->second;
                if (e.settingsStamp == settingsStamp) return e.ids;
                if (e.fromCardJson) {   // the scan is not used: nothing to read
                    e.settingsStamp = settingsStamp;
                    return e.ids;
                }
                scanSettings = true;
            }
        }
        if (scanSettings) {
            const std::vector<std::string> more = scanSettingsFile(esdeDir, cardId);   // outside the lock
            std::lock_guard<std::mutex> lock(mu_);
            auto it = byCard_.find(key);
            if (it != byCard_.end() && it->second.isOf(dev, mounts, cardStamp)) {
                mergeIds(&it->second.ids, more);
                it->second.settingsStamp = settingsStamp;
                return it->second.ids;
            }
            // Read again by another thread meanwhile (another mount or card.json): read the whole card.
        }
        Entry e;
        e.dev = dev;
        e.mounts = mounts;
        e.cardStamp = cardStamp;
        e.settingsStamp = settingsStamp;
        e.ids = readCardAliases(cardRoot, cardId, esdeDir, &e.fromCardJson);   // outside the lock: it reads files
        std::lock_guard<std::mutex> lock(mu_);
        byCard_[key] = e;
        return e.ids;
    }

 private:
    struct Entry {
        long long dev = -1;
        unsigned mounts = 0;
        unsigned long long cardStamp = 0;       // card.json's (0: not there)
        unsigned long long settingsStamp = 0;   // es_settings.xml's
        bool fromCardJson = false;
        std::vector<std::string> ids;
        bool isOf(long long d, unsigned m, unsigned long long stamp) const {
            return dev == d && mounts == m && cardStamp == stamp;
        }
    };
    std::mutex mu_;
    std::map<std::string, Entry> byCard_;
};

// The store's folder as it is set, without a '/' at its end; "" when none is.
inline std::string storeFolder() {
    char d[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.nano.esde.dir", d, "");
    std::string dir = d;
    while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
    return dir;
}

// Whether a downloaded theme set goes to `storeThemes`, the ES-DE folder's themes ("" when that folder
// cannot be used now): /data (dataBytes; 0 when not known) is small and that folder is on a drive. The data
// partition has 128 MiB (CU-ONE-COPY) and is for what users must not reach (CU-DATA-ROOM-9): one theme's
// zip and its files could fill it, and no setting would be saved.
inline bool setsGoToDrive(uint64_t dataBytes, const std::string& storeThemes) {
    const bool small = dataBytes != 0 && dataBytes < (1ull << 30);
    const bool drive = storeThemes.compare(0, 9, "/storage/") == 0 &&
                       storeThemes.compare(0, 18, "/storage/emulated/") != 0;
    return small && drive;
}

// The ES-DE folder whose files tell a card's aliases: the store when it is on that card, else
// <cardRoot>/ES-DE (where Move ES-DE to microSD and G1 put it).
inline std::string esdeDirFor(const std::string& cardRoot, const std::string& storeDir) {
    if (storeDir.size() > cardRoot.size() && storeDir.compare(0, cardRoot.size(), cardRoot) == 0
        && storeDir[cardRoot.size()] == '/')
        return storeDir;
    return cardRoot + "/ES-DE";
}

// canonicalStorePath (StorePaths.h) over `volumes`, with the drives under `storageRoot` ("/storage"
// on a device; a scratch folder in the tests) and `storeDir` the store's folder
// (persist.gammaos.nano.esde.dir, "" when unset); `mounts` as AliasCache's, for the card `foundIn` is on.
inline std::string canonicalOn(nanoplat::Volumes& volumes, AliasCache& cache, const std::string& storageRoot,
                               const std::string& storeDir, const std::string& path, const std::string& foundIn,
                               unsigned mounts = 0) {
    std::string rest;
    const std::string id = nanoseam::storepaths::volumeIdOf(path, storageRoot, &rest);
    if (id.empty()) return path;
    const std::string cardId = nanoseam::storepaths::volumeIdOf(foundIn, storageRoot, nullptr);
    if (cardId.empty() || nanoseam::storepaths::sameVolumeId(id, cardId)) return path;   // the usual case: no lookup
    if (volumes.present(id) || !volumes.present(cardId)) return path;
    const std::string cardRoot = storageRoot + "/" + cardId;
    const std::vector<std::string> aliases = cache.get(cardRoot, cardId, esdeDirFor(cardRoot, storeDir), mounts);
    return nanoseam::storepaths::ontoCard(path, storageRoot, cardRoot, aliases);
}

// cardAliases (StorePaths.h) over `volumes`: none unless `cardRoot` is <storageRoot>/<id> (or
// /mnt/media_rw/<id>) of a mounted drive.
inline std::vector<std::string> cardAliasesOn(nanoplat::Volumes& volumes, AliasCache& cache,
                                              const std::string& storageRoot, const std::string& storeDir,
                                              const std::string& cardRoot, unsigned mounts = 0) {
    std::string rest;
    const std::string cardId = nanoseam::storepaths::volumeIdOf(cardRoot, storageRoot, &rest);
    if (cardId.empty() || (!rest.empty() && rest != "/") || !volumes.present(cardId)) return {};
    const std::string root = storageRoot + "/" + cardId;
    return cache.get(root, cardId, esdeDirFor(root, storeDir), mounts);
}

}  // namespace storecard
}  // namespace nanolinux
