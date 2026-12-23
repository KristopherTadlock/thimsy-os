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

// Folders: where Nano's own files are, for the shared code (docs/android-launcher/04-folder-roots.md).
//
//                                firmware and Linux      the Android app
//   NANO_STATE_DIR               /data/system            the app's files folder
//   NANO_STATE("nano_x.json")    a file in it            a file in it
//   NANO_CACHE("nano_cache")     /data/system/...        a file in the app's cache folder
//   NANO_SCRATCH("x.ppm")        /data/local/tmp/...     a file in the app's cache folder
//   NANO_ASSET("nano_xmb/x")     /system/etc/...         a file in <files>/assets, unpacked there
//   NANO_INTERNAL_RAW            /data/media/0           /storage/emulated/0
//   NANO_VOLUMES_RAW             /mnt/media_rw           /storage
//   NANO_VOLUMES_APART           true                    false: the raw folder of the cards and drives
//                                                        is /storage itself, not to be listed twice
//
// The two raw folders are always literals, to be joined with more of the path or measured by sizeof.
//
// The other names take a string literal and give a const char* that stays valid. A file kept for
// development over an asset is NANO_STATE of the same name on every platform.
//
// On the firmware and Linux each name is the literal it was before, put together by the compiler: no
// call, no copy, nothing at start. The app's folders are known only when it runs, so there a name is
// made once, the first time its line runs. The app sets NANO_FILES_DIR and NANO_CACHE_DIR in the
// environment before it loads the library, since some names are made while it loads.
//
// Only for files of Nano's own. A path that comes from or goes to a user's file, or that belongs to
// Android or another app (/data/system/packages.list, /data/data), keeps its own spelling.
//
// This is a header alone, so that every program and unit test that has one of the names links as
// before. Threads: any.
#ifndef NANO_SEAM_FOLDERS_H
#define NANO_SEAM_FOLDERS_H

#if !defined(NANO_FEATURES_ANDROID)

#define NANO_STATE_DIR "/data/system"
#define NANO_STATE(name) "/data/system/" name
#define NANO_CACHE(name) "/data/system/" name
#define NANO_SCRATCH(name) "/data/local/tmp/" name
#define NANO_ASSET(name) "/system/etc/" name
#define NANO_INTERNAL_RAW "/data/media/0"
#define NANO_VOLUMES_RAW "/mnt/media_rw"
#define NANO_VOLUMES_APART true

#else

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __ANDROID__
#include <android/set_abort_message.h>
#endif

#define NANO_STATE_DIR (::nanoseam::folders::stateDir())
#define NANO_STATE(name) NANO_FOLDERS_ONCE(::nanoseam::folders::stateDir(), "/" name)
#define NANO_CACHE(name) NANO_FOLDERS_ONCE(::nanoseam::folders::cacheDir(), "/" name)
#define NANO_SCRATCH(name) NANO_FOLDERS_ONCE(::nanoseam::folders::cacheDir(), "/" name)
#define NANO_ASSET(name) NANO_FOLDERS_ONCE(::nanoseam::folders::stateDir(), "/assets/" name)
#define NANO_INTERNAL_RAW "/storage/emulated/0"
#define NANO_VOLUMES_RAW "/storage"
#define NANO_VOLUMES_APART false

// The name is never freed: threads may still use it while the program ends.
#define NANO_FOLDERS_ONCE(dir, rest)                                              \
    ([]() -> const char* {                                                        \
        static const char* const kName = ::nanoseam::folders::joined(dir, rest);  \
        return kName;                                                             \
    }())

namespace nanoseam {
namespace folders {

// A folder the app may name: absolute, with no '/' at the end and only characters that mean nothing
// to a shell or to printf, as the names are used in both.
inline bool usable(const char* dir) {
    if (!dir || dir[0] != '/' || !dir[1]) return false;
    for (const char* c = dir; *c; c++) {
        const bool plain = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9')
                           || *c == '/' || *c == '.' || *c == '_' || *c == '-';
        if (!plain || (*c == '/' && (c[1] == '/' || !c[1]))) return false;
    }
    return true;
}

inline const char* joined(const char* dir, const char* rest) {
    const size_t a = strlen(dir), b = strlen(rest);
    char* out = static_cast<char*>(malloc(a + b + 1));
    if (!out) abort();
    memcpy(out, dir, a);
    memcpy(out + a, rest, b + 1);
    return out;
}

// Without its folder the library would write to the wrong place, so it ends at once and says why.
inline const char* fromEnvironment(const char* name) {
    const char* dir = getenv(name);
    if (usable(dir)) return joined(dir, "");
    static const char kWhy[] = "nano: NANO_FILES_DIR and NANO_CACHE_DIR must be set before the library is loaded";
#ifdef __ANDROID__
    android_set_abort_message(kWhy);
#endif
    fprintf(stderr, "%s\n", kWhy);
    abort();
}

inline const char* stateDir() {
    static const char* const kDir = fromEnvironment("NANO_FILES_DIR");
    return kDir;
}

inline const char* cacheDir() {
    static const char* const kDir = fromEnvironment("NANO_CACHE_DIR");
    return kDir;
}

}  // namespace folders
}  // namespace nanoseam

#endif

#endif  // NANO_SEAM_FOLDERS_H
