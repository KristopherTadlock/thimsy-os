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

// StorePaths: where Nano's store (the ES-DE folder, persist.gammaos.nano.esde.dir) goes by default,
// and what a path a card's own files hold means here (CU-ESDE-STORE; LIBRARY-FORMAT.md section 2 and
// 4.16, gaps G1 and G2).
//
// Each platform:
//   Android (platform/firmware/StorePaths.cpp): no default store (Nano stays on internal storage
//     until Move ES-DE to microSD or setup's Keep ES-DE on the microSD card), no aliases, and every
//     path means itself. That is what the shared code did before the seam (PARITY PA-62: Android
//     reading card.json comes with the floor).
//   Linux (platform/linux/StorePaths.cpp): the default store is the boot card's games drive's
//     ES-DE folder (decision I44, gap G1); a card's aliases come from its emulator_config/card.json,
//     else from the Cube prefixes in its own files (gap G2, D20(b)).
//   The host (platform/host/StorePaths.cpp): Linux's alias rules over the host's scripted drives; no
//     default store (a scenario sets persist.gammaos.nano.esde.dir in its config).
//
// Downloaded theme sets, too (CU-ONE-COPY-8 and -14): Linux's small data partition has no room for them,
// so they go to the store, which can still be on its way when the home first shows. Android and the host
// keep them on /data.
//
// All three are safe on any thread. hasDefaultStore() is a constant. defaultStoreDir() may make a
// folder. The others return at once for a path on the file's own card or on no card; for a path
// under another id they stat the card's root, card.json and es_settings.xml on each lookup, and read
// the card's files only when its mount or one of those files changed (StorePathsCard.h). So callers
// may use them per item while loading a file, never per frame.
#pragma once

#include <ctype.h>
#include <string.h>

#include <string>
#include <vector>

namespace nanoseam {

// G1. Whether this platform can ever name a default store: a constant, asked once. false lets the
// shared tick skip the whole default-store branch, so a platform without one (Android, the host) pays
// nothing per frame while no store is set (CU-ESDE-STORE-9). Android: false. Linux: true. The host:
// false.
bool hasDefaultStore();

// G1. The ES-DE folder Nano should use as its store when none is set yet
// (persist.gammaos.nano.esde.dir empty): made if it is missing, "" when the platform has none or
// its drive is not in. The caller (NanoEsdeStore.cpp's esdeStoreTick, every two seconds at the home
// while no store is set, only where hasDefaultStore()) then uses it as Move ES-DE to microSD's "use as it is" does (esdeUseCard).
// Android: always "". Linux: <boot card's games drive>/ES-DE once that drive is mounted and Nano can
// write to it; never a second card (G17), never the data partition.
std::string defaultStoreDir();

// Whether a downloaded theme set is installed into the ES-DE folder's own themes (`storeThemes`; "" when
// that folder cannot be used now), not on /data. Android and the host: false. Linux: when /data is small and
// that folder is on a drive (StorePathsCard.h's setsGoToDrive). Asks the file system for /data's size: when
// a set or the list is fetched, on that worker.
bool themesOnStore(const std::string& storeThemes);

// The ROM folder of the platform's own game collection, which the Colorfully themes' platforms list puts
// right after Applications and Recently Played. Android: "androidgames". Linux: "ports" (PortMaster).
const char* featuredSystemDir();

// Whether the store's drive is still on its way while the platform's own boot picture is on the screen,
// so that waiting a moment for a file on it shows nothing new. Android (its boot screen is Nano's own,
// NanoBootScreen.cpp) and the host: false. Linux: until the menu's first frame, while the drive
// persist.gammaos.nano.esde.dir names is not in and the drives have not settled. Asked by the first theme
// load alone, and only for a chosen set that is not found.
bool storeOnItsWay();

// G2. Every other volume id the card mounted at `cardRoot` (/storage/<id>) has been seen under, as
// written in its files: emulator_config/card.json's aliases, else the
// /storage/00000000-0000-0000-0000-NNNNNNNNNNNN/ prefixes found in the card's ES-DE files and
// emulator_config text configs (LIBRARY-FORMAT 2.2). Never the card's own id. Android: none.
std::vector<std::string> cardAliases(const std::string& cardRoot);

// G2. `path`, read from a file kept at `foundIn` (a folder on a card, such as the ES-DE folder), as
// this device names it: a /storage/<id>/... or /mnt/media_rw/<id>/... path whose <id> is not mounted
// but is one of the aliases of the card `foundIn` is on becomes /storage/<that card's id>/...; any
// other path comes back unchanged (a missing volume stays missing, LIBRARY-FORMAT 2.3). Callers keep
// the text they read where they write it back unchanged (collection lines); a file Nano rewrites
// from its own lists (names.json, index.json) is written with the paths as named here (OA-64 A30).
// Android: `path` itself.
std::string canonicalStorePath(const std::string& path, const std::string& foundIn);

// --- shared rules (every platform; no file access) --------------------------------------------------
namespace storepaths {

// A volume id as vold and thimsy-session name volumes: a FAT or exFAT serial "XXXX-XXXX", or a dashed
// UUID (an ext4 UUID, or the Cube's mount-order index), hex digits in either case.
inline bool volumeIdShape(const std::string& id) {
    if (id.size() == 16) {   // NTFS (CU-DRIVERS-4)
        for (char c : id)
            if (!isxdigit((unsigned char)c)) return false;
        return true;
    }
    if (id.size() == 9) {
        for (size_t i = 0; i < 9; ++i)
            if (i == 4 ? id[i] != '-' : !isxdigit((unsigned char)id[i])) return false;
        return true;
    }
    if (id.size() == 36) {
        for (size_t i = 0; i < 36; ++i) {
            const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
            if (dash ? id[i] != '-' : !isxdigit((unsigned char)id[i])) return false;
        }
        return true;
    }
    return false;
}

// The Thimsy Android build's id for a public volume, 00000000-0000-0000-0000-NNNNNNNNNNNN: a mount
// order, not a property of the card (LIBRARY-FORMAT 2.1).
inline bool androidIndexId(const std::string& id) {
    static const char kHead[] = "00000000-0000-0000-0000-";
    return id.size() == 36 && id.compare(0, sizeof(kHead) - 1, kHead) == 0 && volumeIdShape(id);
}

// Two ids name the same volume: hex digits compare without case.
inline bool sameVolumeId(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    return true;
}

// The volume id `path` is on when it is <storageRoot>/<id>[/...] (storageRoot is "/storage" on a
// device) or, under "/storage", the legacy /mnt/media_rw/<id>[/...]; *rest gets what follows the id
// ("" or "/..."). "" when `path` is not on a volume shaped like one (internal storage, a share).
inline std::string volumeIdOf(const std::string& path, const std::string& storageRoot, std::string* rest) {
    std::string tail;
    const std::string root = storageRoot + "/";
    if (path.compare(0, root.size(), root) == 0) {
        tail = path.substr(root.size());
    } else if (storageRoot == "/storage" && path.compare(0, 14, "/mnt/media_rw/") == 0) {
        tail = path.substr(14);
    } else {
        return std::string();
    }
    const size_t sl = tail.find('/');
    const std::string id = tail.substr(0, sl);
    if (!volumeIdShape(id)) return std::string();
    if (rest) *rest = sl == std::string::npos ? std::string() : tail.substr(sl);
    return id;
}

// Every Cube id in `text`, each once, as found: /storage/<id> or /mnt/media_rw/<id> where <id> is
// an androidIndexId followed by '/', a quote, a space, a line end or the end (D20(b)).
inline void androidIndexIdsIn(const std::string& text, std::vector<std::string>* out) {
    static const char kId[] = "00000000-0000-0000-0000-";
    for (const char* pre : {"/storage/", "/mnt/media_rw/"}) {
        const std::string head = std::string(pre) + kId;
        for (size_t at = text.find(head); at != std::string::npos; at = text.find(head, at + 1)) {
            const size_t idAt = at + strlen(pre);
            if (idAt + 36 > text.size()) break;
            const std::string id = text.substr(idAt, 36);
            if (!androidIndexId(id)) continue;
            if (idAt + 36 < text.size()) {
                const char next = text[idAt + 36];
                if (next != '/' && next != '"' && next != '\'' && next != ' ' && next != '\n' && next != '\r'
                    && next != '<' && next != '\t')
                    continue;
            }
            bool have = false;
            for (const std::string& o : *out) have = have || sameVolumeId(o, id);
            if (!have) out->push_back(id);
        }
    }
}

// `path` moved onto the card whose root is `cardRoot` (<storageRoot>/<id>) when the volume it names
// is one of `aliases`; else `path` unchanged. Pure: whether that volume is mounted is the caller's.
inline std::string ontoCard(const std::string& path, const std::string& storageRoot, const std::string& cardRoot,
                            const std::vector<std::string>& aliases) {
    std::string rest;
    const std::string id = volumeIdOf(path, storageRoot, &rest);
    if (id.empty()) return path;
    for (const std::string& a : aliases)
        if (sameVolumeId(a, id)) return cardRoot + rest;
    return path;
}

}  // namespace storepaths
}  // namespace nanoseam
