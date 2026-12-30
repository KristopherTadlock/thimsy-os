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

// LazyLib.h's table and loading.

#define LOG_TAG "ThimsyLazy"

#include "LazyLib.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>

#include <mutex>
#include <string>

#include <log/log.h>

namespace nanolinux {
namespace lazy {

namespace {

struct Entry {
    Lib lib;
    const char* soname;
    const char* without;   // what does not work when it is missing
    std::once_flag once;
    void* handle;
};

// In the order loadAll takes them: a library after those it needs, so that the log names the one that is
// missing and not only the one that asked for it.
Entry gLibs[] = {
#ifdef NANO_LAZY_SONAME_JPEG
    {Lib::jpeg, NANO_LAZY_SONAME_JPEG, "JPEG pictures are not shown", {}, nullptr},
#endif
#ifdef NANO_LAZY_SONAME_WEBP
    {Lib::webp, NANO_LAZY_SONAME_WEBP, "WebP pictures are not shown", {}, nullptr},
#endif
#ifdef NANO_LAZY_SONAME_WEBPDEMUX
    {Lib::webpdemux, NANO_LAZY_SONAME_WEBPDEMUX, "animated WebP pictures are not shown", {}, nullptr},
#endif
#ifdef NANO_LAZY_SONAME_GIF
    {Lib::gif, NANO_LAZY_SONAME_GIF, "GIF pictures are not shown", {}, nullptr},
#endif
#ifdef NANO_LAZY_SONAME_CRYPTO
    {Lib::crypto, NANO_LAZY_SONAME_CRYPTO, "BIOS files and N64 games are not recognised, and nothing is downloaded", {}, nullptr},
#endif
#ifdef NANO_LAZY_SONAME_CURL
    {Lib::curl, NANO_LAZY_SONAME_CURL, "nothing is downloaded: scraper, themes, updates, internet radio", {}, nullptr},
#endif
#ifdef NANO_LAZY_SONAME_AVUTIL
    {Lib::avutil, NANO_LAZY_SONAME_AVUTIL, "no video, no music and no HEIF pictures", {}, nullptr},
#endif
#ifdef NANO_LAZY_SONAME_SWRESAMPLE
    {Lib::swresample, NANO_LAZY_SONAME_SWRESAMPLE, "no video and no music", {}, nullptr},
#endif
#ifdef NANO_LAZY_SONAME_SWSCALE
    {Lib::swscale, NANO_LAZY_SONAME_SWSCALE, "some videos and HEIF pictures are not shown", {}, nullptr},
#endif
#ifdef NANO_LAZY_SONAME_AVCODEC
    {Lib::avcodec, NANO_LAZY_SONAME_AVCODEC, "no video, no music and no HEIF pictures", {}, nullptr},
#endif
#ifdef NANO_LAZY_SONAME_AVFORMAT
    {Lib::avformat, NANO_LAZY_SONAME_AVFORMAT, "no video, no music and no HEIF pictures", {}, nullptr},
#endif
#ifdef NANO_LAZY_SONAME_AVIF
    {Lib::avif, NANO_LAZY_SONAME_AVIF, "AVIF pictures are not shown", {}, nullptr},
#endif
#ifdef NANO_LAZY_SONAME_ARCHIVE
    {Lib::archive, NANO_LAZY_SONAME_ARCHIVE, "manuals in .cbr files do not open", {}, nullptr},
#endif
    {Lib::curl, nullptr, nullptr, {}, nullptr},   // the end; an array may not be empty
};

// The library's handle, or null. Tried once: the system's files do not change while Nano runs.
void* open(Entry& e) {
    std::call_once(e.once, [&e] {
        // Its names stay its own (RTLD_LOCAL), and it is never closed.
        e.handle = dlopen(e.soname, RTLD_NOW | RTLD_LOCAL);
        if (e.handle == nullptr) {
            const char* why = dlerror();
            ALOGE("%s cannot be loaded (%s): %s", e.soname, why != nullptr ? why : "no reason given", e.without);
        }
    });
    return e.handle;
}

}  // namespace

void* find(Lib lib, const char* name) {
    for (Entry& e : gLibs) {
        if (e.soname == nullptr || e.lib != lib) continue;
        void* const handle = open(e);
        if (handle == nullptr) return nullptr;
        void* const f = dlsym(handle, name);
        if (f == nullptr) {
            // The image's library always has it: Nano was linked against the same one. Once is enough, as a
            // caller may ask again and again.
            static std::atomic<bool> said{false};
            if (!said.exchange(true)) ALOGE("%s has no %s: %s", e.soname, name, e.without);
        }
        return f;
    }
    return nullptr;
}

int loadAll() {
    timespec t0 = {}, t1 = {};
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int loaded = 0, missing = 0;
    for (Entry& e : gLibs) {
        if (e.soname == nullptr) break;
        if (open(e) != nullptr) loaded++;
        else missing++;
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    if (loaded + missing > 0)
        ALOGI("%d libraries left out of the start are loaded in %ld ms, %d missing", loaded,
              (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000), missing);
    return missing;
}

int readAheadAll(const char* dir) {
    int found = 0;
    for (Entry& e : gLibs) {
        if (e.soname == nullptr) break;
        const int fd = ::open((std::string(dir) + "/" + e.soname).c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        found++;
        // In pieces: the kernel cuts one call to its read-ahead size.
        constexpr off_t kPiece = 128 * 1024;
        const off_t size = lseek(fd, 0, SEEK_END);
        for (off_t at = 0; at < size; at += kPiece) posix_fadvise(fd, at, kPiece, POSIX_FADV_WILLNEED);
        close(fd);
    }
    return found;
}

}  // namespace lazy
}  // namespace nanolinux
