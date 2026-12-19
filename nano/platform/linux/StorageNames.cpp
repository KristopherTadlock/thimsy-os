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

// Linux's StorageNames (platform/seams/StorageNames.h; CU-W40-C1-6): the same names as the
// firmware's, because the image carries them as links (10-android-links.sh: /sdcard to
// /storage/emulated/0, /mnt/media_rw/<id> to /storage/<id> through thimsy-session; S00base:
// /storage/self/primary and /data/media/0 to the same internal storage). A path Nano lists on
// Linux is spelled with these names, so the shared respelling works there unchanged; this file
// is where a name changes if Linux's layout stops carrying it.

#include "platform/seams/StorageNames.h"

namespace nanoseam {
namespace storage {

const Names& names() {
    static const Names kNames = {
        "/data/media/0/",
        "/sdcard/",
        "/storage/emulated/0/",
        {"/data/media/0/", "/sdcard/", "/storage/emulated/0/"},
        {"/data/media/0/", "/sdcard/", "/storage/emulated/0/", "/storage/self/primary/"},
        "/storage/",
        "/mnt/media_rw/",
        {"emulated", "self"},
    };
    return kNames;
}

}  // namespace storage
}  // namespace nanoseam
