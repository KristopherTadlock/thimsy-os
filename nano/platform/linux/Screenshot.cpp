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

// Screenshot.h (parity-09). libpng is already linked into Nano (nano/CMakeLists.txt's nano::png).

#define LOG_TAG "ThimsyScreenshot"

#include "Screenshot.h"

#include <errno.h>
#include <fcntl.h>
#include <png.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

#include <log/log.h>

#include "NanoPlatform.h"

namespace nanolinux {
namespace screenshot {
namespace {

// Nano's owner (CU-W40-D14-4): a root overlay's folders and files are handed to it, so Nano and MTP
// can add and delete there.
constexpr uid_t kNanoUid = 1000;
constexpr gid_t kNanoGid = 1000;

// One writer at a time from saveAsync: the plane's one-shot rule ends when the hook answers, before
// the PNG is written, so a quick second tap's writer could otherwise run beside the first.
std::mutex gWriterMu;

// Each save()'s own temporary file, so two writers of the same second never share one.
std::atomic<unsigned> gTmpSeq{0};

void giveToNano(const std::string& path) {
    if (chown(path.c_str(), kNanoUid, kNanoGid) != 0 && errno != EPERM)
        ALOGW("screenshot: chown %s: %s", path.c_str(), strerror(errno));
}

bool makeDirs(const std::string& dir) {
    std::string path;
    size_t i = 0;
    if (dir.empty()) return false;
    if (dir[0] == '/') {
        path = "/";
        i = 1;
    }
    while (i <= dir.size()) {
        const size_t slash = dir.find('/', i);
        const std::string part = dir.substr(i, slash == std::string::npos ? slash : slash - i);
        if (!part.empty() && part != ".") {
            if (path.size() > 1 && path.back() != '/') path += '/';
            path += part;
            if (mkdir(path.c_str(), 0775) == 0) {
                giveToNano(path);   // a folder this made, not one that was there
            } else if (errno != EEXIST) {
                ALOGW("screenshot: mkdir %s: %s", path.c_str(), strerror(errno));
                return false;
            }
            struct stat st;
            if (stat(path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return false;
        }
        if (slash == std::string::npos) break;
        i = slash + 1;
    }
    return true;
}

}  // namespace

std::string fileName(std::time_t when) {
    struct tm tm;
    char buf[64];
    localtime_r(&when, &tm);
    if (strftime(buf, sizeof(buf), "Screenshot_%Y%m%d_%H%M%S.png", &tm) == 0) return "Screenshot.png";
    return buf;
}

bool save(int fd, uint32_t w, uint32_t h, uint32_t stride, const std::string& dir, std::time_t when) {
    if (fd < 0 || w == 0 || h == 0 || stride < w * 4u) return false;
    const size_t bytes = static_cast<size_t>(stride) * h;
    struct stat size;
    // A picture shorter than it says would end Nano with SIGBUS when read.
    if (fstat(fd, &size) != 0 || size.st_size < 0 || static_cast<uint64_t>(size.st_size) < bytes) {
        ALOGW("screenshot: %ux%u with %u bytes a row is not all there", w, h, stride);
        return false;
    }
    // Private: the hook seals the picture against writing, and a kernel before 6.7 refuses a shared
    // map of such a file, a read-only one too.
    void* map = mmap(nullptr, bytes, PROT_READ, MAP_PRIVATE, fd, 0);
    if (map == MAP_FAILED) {
        ALOGW("screenshot: mmap: %s", strerror(errno));
        return false;
    }
    bool ok = false;
    std::string tmp;
    FILE* fp = nullptr;
    png_structp png = nullptr;
    png_infop info = nullptr;
    // Made before setjmp: libpng's longjmp on an error must not skip a destructor.
    std::vector<png_bytep> rows(h);
    for (uint32_t y = 0; y < h; ++y) rows[y] = static_cast<png_bytep>(map) + static_cast<size_t>(y) * stride;
    if (makeDirs(dir)) {
        tmp = dir + "/." + fileName(when) + "." + std::to_string(getpid()) + "." +
              std::to_string(gTmpSeq.fetch_add(1)) + ".tmp";
        const int tfd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0664);
        fp = tfd >= 0 ? fdopen(tfd, "wb") : nullptr;
        if (fp == nullptr) {
            ALOGW("screenshot: %s: %s", tmp.c_str(), strerror(errno));
            if (tfd >= 0) {
                close(tfd);
                unlink(tmp.c_str());
            }
            tmp.clear();
        }
    }
    if (fp != nullptr) {
        png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
        info = png ? png_create_info_struct(png) : nullptr;
        if (png != nullptr && info != nullptr && setjmp(png_jmpbuf(png)) == 0) {
            png_init_io(png, fp);
            // Opaque, as Android's screencap of the composed display is: the 4th byte of each
            // pixel (a scanout's ignored alpha, perhaps 0) is dropped.
            png_set_IHDR(png, info, w, h, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
                         PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
            png_write_info(png, info);
            png_set_filler(png, 0, PNG_FILLER_AFTER);
            png_write_image(png, rows.data());
            png_write_end(png, info);
            ok = fflush(fp) == 0 && fsync(fileno(fp)) == 0;
            if (!ok) ALOGW("screenshot: writing %s: %s", tmp.c_str(), strerror(errno));
        } else {
            ALOGW("screenshot: libpng could not write %ux%u", w, h);
        }
    }
    if (png != nullptr) png_destroy_write_struct(&png, info ? &info : nullptr);
    if (fp != nullptr && fclose(fp) != 0) ok = false;
    munmap(map, bytes);
    if (!ok) {
        if (!tmp.empty()) unlink(tmp.c_str());
        return false;
    }
    const std::string dst = dir + "/" + fileName(when);
    if (rename(tmp.c_str(), dst.c_str()) != 0) {
        ALOGW("screenshot: rename to %s: %s", dst.c_str(), strerror(errno));
        unlink(tmp.c_str());
        return false;
    }
    giveToNano(dst);
    ALOGI("screenshot: %s (%ux%u)", dst.c_str(), w, h);
    return true;
}

std::string cardDir(const std::string& card) {
    if (card.empty()) return std::string();
    std::string dir = card;
    for (const char* name : {"/Pictures", "/Screenshots"}) {
        dir += name;
        struct stat st;
        if (lstat(dir.c_str(), &st) == 0 ? !S_ISDIR(st.st_mode) : errno != ENOENT) return std::string();
    }
    return dir;
}

bool saveInFirst(int fd, uint32_t w, uint32_t h, uint32_t stride, const std::vector<std::string>& dirs, std::time_t when) {
    for (const std::string& dir : dirs)
        if (!dir.empty() && save(fd, w, h, stride, dir, when)) return true;
    return false;
}

void saveAsync(int fd, uint32_t w, uint32_t h, uint32_t stride) {
    std::thread([fd, w, h, stride] {
        {
            std::lock_guard<std::mutex> lock(gWriterMu);
            nanoplat::Volumes* volumes = nanoplat::get().volumes.get();
            const nanoplat::Volumes::EmulatorCard card =
                volumes ? volumes->emulatorCard() : nanoplat::Volumes::EmulatorCard();
            saveInFirst(fd, w, h, stride, {card.readOnly ? std::string() : cardDir(card.path), kDefaultDir},
                        std::time(nullptr));
        }
        close(fd);
    }).detach();
}

}  // namespace screenshot
}  // namespace nanolinux
