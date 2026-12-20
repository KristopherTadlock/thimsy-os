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

// The Screenshot tile's writer (parity-09): Android's file name, the folder made, a PNG libpng
// reads back with the same pixels, and a same-name file replaced.

#include "Screenshot.h"

#include <fcntl.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "compat_test_util.h"

using compat_test::ScratchDir;
namespace shot = nanolinux::screenshot;

namespace {

// A memfd of w x h RGBA8888, pixel (x,y) = {x, y, x+y, 255}, stride w*4 + pad.
int pictureFd(uint32_t w, uint32_t h, uint32_t stride) {
    const int fd = memfd_create("shot-test", MFD_CLOEXEC);
    EXPECT_GE(fd, 0);
    EXPECT_EQ(ftruncate(fd, static_cast<off_t>(stride) * h), 0);
    void* map = mmap(nullptr, static_cast<size_t>(stride) * h, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    EXPECT_NE(map, MAP_FAILED);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t* px = static_cast<uint8_t*>(map) + static_cast<size_t>(y) * stride + x * 4;
            px[0] = static_cast<uint8_t>(x);
            px[1] = static_cast<uint8_t>(y);
            px[2] = static_cast<uint8_t>(x + y);
            px[3] = 255;
        }
    munmap(map, static_cast<size_t>(stride) * h);
    return fd;
}

std::vector<uint8_t> readPng(const std::string& path, uint32_t* w, uint32_t* h) {
    FILE* fp = fopen(path.c_str(), "rb");
    EXPECT_NE(fp, nullptr) << path;
    std::vector<uint8_t> px;
    if (fp == nullptr) return px;
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png_create_info_struct(png);
    if (setjmp(png_jmpbuf(png)) == 0) {
        png_init_io(png, fp);
        png_read_info(png, info);
        *w = png_get_image_width(png, info);
        *h = png_get_image_height(png, info);
        px.resize(static_cast<size_t>(*w) * *h * 4);
        std::vector<png_bytep> rows(*h);
        for (uint32_t y = 0; y < *h; ++y) rows[y] = px.data() + static_cast<size_t>(y) * *w * 4;
        png_read_image(png, rows.data());
    }
    png_destroy_read_struct(&png, &info, nullptr);
    fclose(fp);
    return px;
}

}  // namespace

TEST(Screenshot, TheNameIsAndroids) {
    setenv("TZ", "UTC0", 1);
    tzset();
    // 2026-12-20 14:03:44 UTC.
    EXPECT_EQ(shot::fileName(1797775424), "Screenshot_20261220_140344.png");
    setenv("TZ", "PST8PDT", 1);
    tzset();
    EXPECT_EQ(shot::fileName(1797775424), "Screenshot_20261220_060344.png");
}

TEST(Screenshot, SavesAPngAndReplacesTheSameName) {
    setenv("TZ", "UTC0", 1);
    tzset();
    ScratchDir dir;
    const std::string folder = dir.path() + "/Pictures/Screenshots";
    const uint32_t w = 8, h = 4, stride = w * 4 + 8;
    int fd = pictureFd(w, h, stride);
    ASSERT_TRUE(shot::save(fd, w, h, stride, folder, 1797775424));
    close(fd);
    const std::string path = folder + "/" + shot::fileName(1797775424);
    uint32_t rw = 0, rh = 0;
    const std::vector<uint8_t> px = readPng(path, &rw, &rh);
    EXPECT_EQ(rw, w);
    EXPECT_EQ(rh, h);
    ASSERT_EQ(px.size(), static_cast<size_t>(w) * h * 4);
    EXPECT_EQ(px[(2 * w + 3) * 4 + 0], 3);
    EXPECT_EQ(px[(2 * w + 3) * 4 + 1], 2);
    EXPECT_EQ(px[(2 * w + 3) * 4 + 2], 5);
    EXPECT_EQ(px[(2 * w + 3) * 4 + 3], 255);
    // The same second again replaces the file, as screencap -p does; no temporary is left.
    fd = pictureFd(w, h, stride);
    ASSERT_TRUE(shot::save(fd, w, h, stride, folder, 1797775424));
    close(fd);
    struct stat st;
    EXPECT_EQ(stat(path.c_str(), &st), 0);
    EXPECT_NE(stat((folder + "/." + shot::fileName(1797775424) + ".tmp").c_str(), &st), 0);
    EXPECT_FALSE(shot::save(-1, w, h, stride, folder, 1797775424));
}
