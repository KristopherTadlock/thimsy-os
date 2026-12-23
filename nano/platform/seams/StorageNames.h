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

// StorageNames: the names user storage goes by, for the shared code that respells a path from one
// name to another (NanoLaunch.cpp's app-visible path, storage-provider tree URI and volume prefix;
// NanoRomSeed.cpp's folder as a volume and a path below it). The respelling itself stays shared and
// pure; the names are the platform's (CU-W40-C1-6, finishing CU-W40-C1-2, which kept them in
// NanoStorageNames.h because the unit tests linked no platform file: they link the firmware's
// StorageNames.cpp now).
//
// Each platform:
//   Android (platform/firmware/StorageNames.cpp): internal shared storage as vold, the apps and
//     the storage provider name it (/data/media/0/, /sdcard/, /storage/emulated/0/,
//     /storage/self/primary/), and a card or USB drive as apps see it (/storage/<id>/) and as
//     vold mounts it (/mnt/media_rw/<id>/).
//   Linux (platform/linux/StorageNames.cpp): the same names. The image carries them as links
//     (linux/board/common/post-build.d/10-android-links.sh: /sdcard to /storage/emulated/0,
//     /mnt/media_rw/<id> to /storage/<id> through thimsy-session; S00base makes
//     /storage/self/primary and /data/media/0), so a path Nano lists on Linux is spelled with
//     them and respells exactly as on Android. The seam is where a name would change if Linux's
//     layout ever stopped carrying one.
//   The Android app (platform/android/Seams.cpp): Android's names without the raw folders
//     (androidAppNames()).
//   The host (platform/host/StorageNames.cpp): the firmware's, so the host tests and scenarios
//     see Android's spellings, as the unit tests do through the firmware's file; the app's in a
//     build with the app's features.
//
// The list itself is written once, here (androidNames(), CU-GROUP-W40-5): the firmware, Linux and the host return it.
//
// Threads: any. names() returns a process-lifetime constant and reads nothing.
#pragma once

#include <vector>

namespace nanoseam {
namespace storage {

struct Names {
    // Internal shared storage: vold's raw folder, the apps' link, and the storage provider's
    // folder for user 0, each with its trailing '/'.
    const char* internalRaw;
    const char* internalApp;
    const char* internalStorage;
    // Every name of internal shared storage that a path read back from a file can start with,
    // in the order the respelling tries them.
    std::vector<const char*> internal;
    // The same, with the name through /storage/self (a link to the current user's folder) last:
    // only some readers take it (NanoRomSeed's folders).
    std::vector<const char*> internalWithSelf;
    // A card or USB drive <id>: as apps see it and as it is mounted raw, each prefix with its
    // trailing '/' (the id and a '/' follow).
    const char* volumes;
    const char* volumesRaw;
    // Names under volumes that are no removable volume of their own: internal storage without
    // its user, and /storage/self's link to it.
    std::vector<const char*> notVolumes;
};

const Names& names();

// Android's names, the list every platform but the app returns.
inline const Names& androidNames() {
    static const Names kNames = [] {
        Names n;
        n.internalRaw = "/data/media/0/";
        n.internalApp = "/sdcard/";
        n.internalStorage = "/storage/emulated/0/";
        n.internal = {n.internalRaw, n.internalApp, n.internalStorage};
        n.internalWithSelf = n.internal;
        n.internalWithSelf.push_back("/storage/self/primary/");
        n.volumes = "/storage/";
        n.volumesRaw = "/mnt/media_rw/";
        n.notVolumes = {"emulated", "self"};
        return n;
    }();
    return kNames;
}

// The Android app's names. An app sees no raw folder: the raw names are the ones apps use, so a
// path respelled either way is the same file. The names of /data/media/0 are still recognised, as a
// path read back from a file may have one.
inline const Names& androidAppNames() {
    static const Names kNames = [] {
        Names n = androidNames();
        n.internalRaw = n.internalStorage;
        n.volumesRaw = n.volumes;
        return n;
    }();
    return kNames;
}

}  // namespace storage
}  // namespace nanoseam
