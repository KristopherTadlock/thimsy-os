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

// Android's names for user storage, in one place (CU-W40-C1): the folder names the storage provider,
// vold and the apps use for internal shared storage and for a card or USB drive. NanoLaunch.cpp's
// respelling (a path as an app sees it, the storage provider's tree URI, a volume's prefix) and
// NanoRomSeed.cpp's folders (a path as a volume and a folder below it) read these, not literals of
// their own.
//
// On Linux the same names hold for drives: thimsy-session mounts each at /storage/<id>, and
// /mnt/media_rw/<id> links there (platform/linux/Volumes.h). Linux has no internal shared storage of
// Android's kind, so the internal names never match a Linux path, and the respelling leaves it as it
// is. Header-only constants: no platform file is needed, so the unit tests link none.
#pragma once

namespace nanostorage {

// Internal shared storage as Android names it: vold's raw folder, the apps' link, and the storage
// provider's folder for user 0.
inline constexpr char kInternalRaw[] = "/data/media/0/";
inline constexpr char kInternalApp[] = "/sdcard/";
inline constexpr char kInternalStorage[] = "/storage/emulated/0/";
// The same through /storage/self (a link to the current user's folder).
inline constexpr char kInternalSelf[] = "/storage/self/primary/";
// Every name of internal shared storage that a path read back from a file can start with, apart from
// kInternalSelf (which only some readers take).
inline constexpr const char* kInternalNames[] = {kInternalRaw, kInternalApp, kInternalStorage};
// All four, for a reader that takes /storage/self's name too (NanoRomSeed's folders).
inline constexpr const char* kInternalNamesWithSelf[] = {kInternalRaw, kInternalApp, kInternalStorage, kInternalSelf};

// A card or USB drive (a public volume) <id>: as apps see it (/storage/<id>/) and vold's own mount
// (/mnt/media_rw/<id>/).
inline constexpr char kVolumes[] = "/storage/";
inline constexpr char kVolumesRaw[] = "/mnt/media_rw/";

}  // namespace nanostorage
