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

// Startup work that Nano's worker does before the render thread asks for it (NanoMenuRender.cpp's
// StartupPreload): the menu icons shrunk to the panel, and files parsed by whichever thread is free. The
// results are the ones the render thread would make itself, by the same code; only the thread differs.
// And work the first picture does not need, made when it is first used or a little after each frame
// (FirstUse).
// No Android or NanoMenu dependencies, so host tests can use it.
#pragma once

#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace android {
namespace startupwork {

// Box-average downscale of an RGBA image to (dw x dh). Used to right-size icon
// textures to the panel before upload (the source art is 256/512 but is drawn
// far smaller on a 1024x768 panel).
inline void boxDownscaleRGBA(const uint8_t* src, int sw, int sh, int dw, int dh, std::vector<uint8_t>& dst) {
    dst.resize((size_t)dw * dh * 4);
    for (int y = 0; y < dh; y++) {
        int sy0 = y * sh / dh, sy1 = (y + 1) * sh / dh; if (sy1 <= sy0) sy1 = sy0 + 1;
        for (int x = 0; x < dw; x++) {
            int sx0 = x * sw / dw, sx1 = (x + 1) * sw / dw; if (sx1 <= sx0) sx1 = sx0 + 1;
            uint32_t r = 0, g = 0, b = 0, a = 0, cnt = 0;
            for (int yy = sy0; yy < sy1 && yy < sh; yy++)
                for (int xx = sx0; xx < sx1 && xx < sw; xx++) {
                    const uint8_t* p = src + ((size_t)yy * sw + xx) * 4;
                    r += p[0]; g += p[1]; b += p[2]; a += p[3]; cnt++;
                }
            uint8_t* d = dst.data() + ((size_t)y * dw + x) * 4;
            if (cnt) { d[0] = r / cnt; d[1] = g / cnt; d[2] = b / cnt; d[3] = a / cnt; }
            else     { d[0] = d[1] = d[2] = 0; d[3] = 255; }
        }
    }
}

// The image shrunk so that its longer side is maxSize, and its new size; false, and nothing made, when it
// fits already or maxSize is 0 (no limit).
inline bool shrinkIcon(const uint8_t* pixels, int width, int height, int maxSize, std::vector<uint8_t>* out,
                       int* outW, int* outH) {
    if (maxSize <= 0 || (width <= maxSize && height <= maxSize)) return false;
    int dw = width, dh = height;
    if (width >= height) { dw = maxSize; dh = (int)((long)height * maxSize / width); }
    else                 { dh = maxSize; dw = (int)((long)width * maxSize / height); }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    boxDownscaleRGBA(pixels, width, height, dw, dh, *out);
    *outW = dw;
    *outH = dh;
    return true;
}

// A number the worker needs and the render thread learns later (the icons' size, known with the screen's).
// wait() returns it, or 0 once giveUp() has said that it is not coming in time.
class Later {
public:
    void set(int v) { put(v); }
    void giveUp() { put(0); }
    int wait() {
        std::unique_lock<std::mutex> l(m_);
        cv_.wait(l, [this] { return known_; });
        return v_;
    }

private:
    void put(int v) {
        {
            std::lock_guard<std::mutex> l(m_);
            if (known_) return;   // the first word counts
            known_ = true;
            v_ = v;
        }
        cv_.notify_all();
    }
    std::mutex m_;
    std::condition_variable cv_;
    bool known_ = false;
    int v_ = 0;
};

// Files to read and parse, shared by the threads that call help(): each file is done once, by the thread
// that comes to it first. take() does what is left on its own thread, waits at most for the file another
// one is at, and gives the results in the files' order. So taking them is never slower than parsing them
// all there, whether the worker has finished, is halfway or never ran.
template <class Result>
class SharedFiles {
public:
    using List = std::function<std::vector<std::string>()>;
    using Parse = std::function<Result(const std::string& path)>;
    SharedFiles(List list, Parse parse) : list_(std::move(list)), parse_(std::move(parse)) {}

    void help() {
        {
            std::lock_guard<std::mutex> l(m_);
            if (!listed_) {
                files_ = list_();
                results_.resize(files_.size());
                listed_ = true;
            }
        }
        for (size_t i; (i = next_.fetch_add(1)) < files_.size();) {
            results_[i] = parse_(files_[i]);
            std::lock_guard<std::mutex> l(m_);
            if (++done_ == files_.size()) cv_.notify_all();
        }
    }

    std::vector<Result> take(std::vector<std::string>* files = nullptr) {
        help();
        std::unique_lock<std::mutex> l(m_);
        cv_.wait(l, [this] { return done_ == files_.size(); });
        if (files) *files = files_;
        return std::move(results_);
    }

private:
    List list_;
    Parse parse_;
    std::mutex m_;
    std::condition_variable cv_;
    bool listed_ = false;
    std::vector<std::string> files_;
    std::vector<Result> results_;
    std::atomic<size_t> next_{0};
    size_t done_ = 0;
};

// Reads the files so that they are in memory for the thread that parses them, at most `most` bytes in all;
// one that is not there is passed over. How much it read.
inline size_t readAhead(const std::vector<std::string>& files, size_t most) {
    std::vector<char> buf(64 * 1024);
    size_t total = 0;
    for (const std::string& f : files) {
        if (total >= most) break;
        const int fd = open(f.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);   // never waits for a pipe's other end
        if (fd < 0) continue;
        ssize_t n;
        while (total < most && (n = read(fd, buf.data(), std::min(buf.size(), most - total))) > 0) total += (size_t)n;
        close(fd);
    }
    return total;
}

// The gamelists of an ES-DE folder (gamelists/<system>/gamelist.xml); a system without one is in it too.
inline std::vector<std::string> gamelistFiles(const std::string& esdeDir) {
    std::vector<std::string> out;
    const std::string lists = esdeDir + "/gamelists/";
    if (DIR* d = opendir(lists.c_str())) {
        while (struct dirent* e = readdir(d))
            if (e->d_name[0] != '.') out.push_back(lists + e->d_name + "/gamelist.xml");
        closedir(d);
    }
    return out;
}

// A numbered set of things each made once: when one is first needed, or by step(), one at a time. What
// the first picture needs is then all that is made before it (BOOT-1S). One that fails is not tried
// again. For one thread (the render thread's GL objects).
class FirstUse {
public:
    void start(size_t count, std::function<void(size_t)> make) {
        make_ = std::move(make);
        made_.assign(count, false);
        left_ = count;
    }
    void need(size_t i) {
        if (left_ == 0 || i >= made_.size() || made_[i]) return;
        made_[i] = true;   // first: making it may need it
        left_--;
        make_(i);
    }
    bool pending() const { return left_ != 0; }
    void step() {
        for (size_t i = 0; left_ != 0 && i < made_.size(); i++)
            if (!made_[i]) { need(i); return; }
    }
    void all() { while (pending()) step(); }

private:
    std::function<void(size_t)> make_;
    std::vector<bool> made_;
    size_t left_ = 0;
};

// Handles read by their number like a plain array's, each made by `late` when it is first read.
template <class Handle, size_t N>
struct LateHandles {
    FirstUse late;
    Handle made[N] = {};
    Handle operator[](size_t i) {
        late.need(i);
        return made[i];
    }
};

}  // namespace startupwork
}  // namespace android
